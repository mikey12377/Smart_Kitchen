/**
 * @file    settings.c
 * @brief   掉电不丢的用户设置（气体基线）
 *
 * 为什么要存：gas_safe_baseline 默认 300，而 MQ 系列传感器在干净空气中
 * 静态读数就在 1000 以上。基线不校准的话，开机立刻 is_danger=1：
 *   - 蜂鸣器一直响
 *   - 语音的"开窗/关窗/关风扇/解除警报"全被安全逻辑拒绝（表现为语音失灵）
 * 以前每次烧录都要按一次 KEY2 校准，很容易被误判成"语音坏了"。
 * 存进 Flash 后，校准一次就永久有效。
 *
 * 存储布局（Sector 10，0x080C0000，128 KB）：
 *   偏移 0 : magic
 *   偏移 4 : baseline
 *   偏移 8 : check  = magic ^ baseline ^ 0xA5A5A5A5
 */

#include "main.h"
#include "app_config.h"
#include "app_state.h"
#include "bsp.h"
#include "settings.h"

#include <stdio.h>
//存储布局
#define SET_BASE_ADDR   0x080C0000u           //数据存储在Flash的哪个地址
#define SET_SECTOR      FLASH_SECTOR_10       //对应的扇区
#define SET_MAGIC       0x534B534Cu          //标记值，用来判断这里有没有数据
#define SET_DEFAULT_BASELINE  300u           //出厂默认基线

typedef struct {
    uint32_t magic;    //标记：0x534B534C
    uint32_t baseline; //真正要存的气体基线
    uint32_t check;    //校验值防止数据被破坏
} SettingsBlob;

static uint32_t settings_check(uint32_t baseline)
{
    return (uint32_t)(SET_MAGIC ^ baseline ^ 0xA5A5A5A5u);
}

/* --------------------------------- */
void Settings_Load(void)
{
    const SettingsBlob *p = (const SettingsBlob *)SET_BASE_ADDR;     //读取上次存的基线
    char msg[64];

    if ((p->magic == SET_MAGIC) &&
        (p->check == settings_check(p->baseline)) &&
        (p->baseline >= GAS_CALIB_MIN_VALUE) &&
        (p->baseline <= 4095u)) {

        gas_safe_baseline = p->baseline;
        (void)snprintf(msg, sizeof(msg), "[CFG] baseline restored = %lu\r\n",
                       (unsigned long)gas_safe_baseline);
        UART6_Print(msg);
    } else {
        UART6_Print("[CFG] no saved baseline, using 300 (press KEY2 to calibrate)\r\n");
    }
}

/* -------------------------------------------------------------------------- */
static uint8_t settings_write(const SettingsBlob *blob)
{
    FLASH_EraseInitTypeDef erase;
    uint32_t sector_err = 0;
    uint32_t i;
    uint8_t  ok = 1;
     //Flash 默认是“写保护”状态，防止程序跑飞时误写。要写必须先解锁
    if (HAL_FLASH_Unlock() != HAL_OK) {
        return 0;
    }

    /* 擦除期间 Flash 不可读，任何中断取指都会硬件错误，必须关中断。
       这段时间约 1~2 秒，系统会停一下，属于正常现象。 */
    __disable_irq();

    erase.TypeErase    = FLASH_TYPEERASE_SECTORS;  //擦除方式：按扇区
    erase.Sector       = SET_SECTOR;               //擦除哪一个
    erase.NbSectors    = 1;                        //擦几个
    erase.VoltageRange = FLASH_VOLTAGE_RANGE_3;    //电压范围2.7~3.6

    if (HAL_FLASHEx_Erase(&erase, &sector_err) != HAL_OK) {
        ok = 0;
    } else {
        //逐字写入
        const uint32_t *w = (const uint32_t *)blob; // 把结构体当成 4 字节整数数组

        for (i = 0; i < (sizeof(SettingsBlob) / 4u); i++) {
            if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD,
                                  SET_BASE_ADDR + i * 4u, w[i]) != HAL_OK) {
                ok = 0;
                break;
            }
        }
    }

    __enable_irq();
    (void)HAL_FLASH_Lock();
    return ok;
}

/* -------------------------------------------------------------------------- */
void Settings_SaveBaseline(uint32_t baseline)
{
    SettingsBlob blob;

    if (baseline < GAS_CALIB_MIN_VALUE) {
        return;
    }

    blob.magic    = SET_MAGIC;
    blob.baseline = baseline;
    blob.check    = settings_check(baseline);

    if (settings_write(&blob) != 0U) {
        UART6_Print("[CFG] baseline saved to flash\r\n");
    } else {
        UART6_Print("[CFG] flash write FAILED\r\n");
    }
}

void Settings_ResetBaseline(void)
{
    Settings_SaveBaseline(SET_DEFAULT_BASELINE);
}
