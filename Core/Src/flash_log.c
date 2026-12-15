/**
  * @file    flash_log.c
  * @brief   掉电不丢的报警日志（STM32F407 内部 Flash，Sector 11）
  *
  * 设计要点：
  *   1) 顺序写，不维护"写指针"——上电扫描到第一条无效记录就知道写到哪了
  *   2) 每条 16 字节（4 个 word），magic 放最后写：掉电最多丢当前这条，
  *      不会出现"magic 有效但内容是半截"
  *   3) 永不自动擦除：8192 条写满就停，避免擦扇区时 CPU 停 1~2 秒
  *   4) START / END 两条记录配对，报警中途掉电也能保住触发时刻
  */
#include "main.h"
#include "flash_log.h"
#include <string.h>

/* Sector 11：0x080E0000 ~ 0x080FFFFF，128 KB，程序只用了前 32 KB */
#define LOG_BASE_ADDR   0x080E0000u
#define LOG_SECTOR      FLASH_SECTOR_11
#define LOG_ENTRY_SIZE  16u
#define LOG_MAX         8192u

#define LOG_MAGIC_START 0xA55A0001u
#define LOG_MAGIC_END   0xA55A0002u

static uint32_t      s_next  = 0;      /* 下一条要写的位置 */
static uint32_t      s_count = 0;      /* 累计 START 次数 */
static FlashLogEntry s_last;           /* 最近一条 START */
static uint16_t      s_lastPeak = 0;
static uint16_t      s_lastDur  = 0;
static uint8_t       s_ready    = 0;

/* ---------------- 内部工具 ---------------- */

static uint8_t log_crc(const FlashLogEntry *e)
{
    const uint8_t *p = (const uint8_t *)e;
    uint8_t sum = 0;
    uint8_t i;

    for (i = 0; i < 14U; i++) {
        sum = (uint8_t)(sum + p[i]);
    }
    return (uint8_t)(~sum);
}

static uint8_t log_valid(const FlashLogEntry *e)
{
    if ((e->magic != LOG_MAGIC_START) && (e->magic != LOG_MAGIC_END)) {
        return 0;
    }
    return (log_crc(e) == e->crc) ? 1U : 0U;
}

/* 这个槽是不是完全没写过（4 个 word 全是 0xFFFFFFFF） */
static uint8_t log_is_erased(uint32_t idx)
{
    const uint32_t *p = (const uint32_t *)(LOG_BASE_ADDR + idx * LOG_ENTRY_SIZE);

    return ((p[0] == 0xFFFFFFFFu) && (p[1] == 0xFFFFFFFFu) &&
            (p[2] == 0xFFFFFFFFu) && (p[3] == 0xFFFFFFFFu)) ? 1U : 0U;
}

static const FlashLogEntry *log_slot(uint32_t idx)
{
    return (const FlashLogEntry *)(LOG_BASE_ADDR + idx * LOG_ENTRY_SIZE);
}

/* 写一条。顺序：word1~3 先写，magic（word0）最后写 */
static uint8_t log_write(const FlashLogEntry *e)
{
    uint32_t       addr;
    const uint32_t *w = (const uint32_t *)e;
    uint8_t        ok = 1U;
    uint8_t        i;

    /* 找一个真正空白的槽（上次写一半的槽会跳过） */
    while ((s_next < LOG_MAX) && (log_is_erased(s_next) == 0U)) {
        s_next++;
    }
    if (s_next >= LOG_MAX) {
        return 0;                       /* 日志区满了 */
    }

    addr = LOG_BASE_ADDR + s_next * LOG_ENTRY_SIZE;

    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR |
                           FLASH_FLAG_PGAERR | FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);

    for (i = 1U; i < 4U; i++) {
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, addr + i * 4U, w[i]) != HAL_OK) {
            ok = 0U;
            break;
        }
    }
    if (ok != 0U) {
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, addr, w[0]) != HAL_OK) {
            ok = 0U;
        }
    }

    HAL_FLASH_Lock();

    if (ok == 0U) {
        return 0;
    }

    s_next++;
    return 1;
}

/* ---------------- 对外接口 ---------------- */

void FlashLog_Init(void)
{
    uint32_t i;

    s_next     = 0;
    s_count    = 0;
    s_lastPeak = 0;
    s_lastDur  = 0;
    memset(&s_last, 0, sizeof(s_last));

    for (i = 0; i < LOG_MAX; i++) {
        const FlashLogEntry *e = log_slot(i);

        if (log_valid(e) == 0U) {
            break;                      /* 第一条无效 = 日志结尾 */
        }

        if (e->magic == LOG_MAGIC_START) {
            s_count++;
            s_last     = *e;
            s_lastPeak = e->gas;
            s_lastDur  = 0;
        } else if (s_count > 0U) {      /* END：补全上一条的峰值和时长 */
            s_lastPeak = e->peak;
            s_lastDur  = e->dur;
        }
    }

    s_next  = i;
    s_ready = 1U;
}

uint8_t FlashLog_AddStart(uint32_t unixTime, uint16_t gas)
{
    FlashLogEntry e;

    memset(&e, 0, sizeof(e));
    e.magic = LOG_MAGIC_START;
    e.time  = unixTime;
    e.gas   = gas;
    e.peak  = gas;
    e.dur   = 0;
    e.crc   = log_crc(&e);

    if (log_write(&e) == 0U) {
        return 0;
    }

    s_count++;
    s_last     = e;
    s_lastPeak = gas;
    s_lastDur  = 0;
    return 1;
}

uint8_t FlashLog_AddEnd(uint32_t unixTime, uint16_t peak, uint16_t dur)
{
    FlashLogEntry e;

    memset(&e, 0, sizeof(e));
    e.magic = LOG_MAGIC_END;
    e.time  = unixTime;
    e.gas   = peak;
    e.peak  = peak;
    e.dur   = dur;
    e.crc   = log_crc(&e);

    if (log_write(&e) == 0U) {
        return 0;
    }

    if (s_count > 0U) {
        s_lastPeak = peak;
        s_lastDur  = dur;
    }
    return 1;
}

uint32_t FlashLog_Count(void)    { return s_count; }
uint32_t FlashLog_LastTime(void) { return s_last.time; }
uint16_t FlashLog_LastGas(void)  { return s_last.gas; }
uint16_t FlashLog_LastPeak(void) { return s_lastPeak; }
uint16_t FlashLog_LastDur(void)  { return s_lastDur; }
uint8_t  FlashLog_IsFull(void)   { return ((s_ready != 0U) && (s_next >= LOG_MAX)) ? 1U : 0U; }

uint8_t FlashLog_Read(uint32_t idx, FlashLogEntry *out)
{
    if ((out == NULL) || (idx >= s_next)) {
        return 0;
    }
    *out = *log_slot(idx);
    return log_valid(out);
}

void FlashLog_Clear(void)
{
    FLASH_EraseInitTypeDef erase;
    uint32_t              sector_err = 0;

    HAL_FLASH_Unlock();
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR |
                           FLASH_FLAG_PGAERR | FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);

    erase.TypeErase    = FLASH_TYPEERASE_SECTORS;
    erase.Sector       = LOG_SECTOR;
    erase.NbSectors    = 1U;
    erase.VoltageRange = FLASH_VOLTAGE_RANGE_3;

    (void)HAL_FLASHEx_Erase(&erase, &sector_err);

    HAL_FLASH_Lock();

    s_next     = 0;
    s_count    = 0;
    s_lastPeak = 0;
    s_lastDur  = 0;
    memset(&s_last, 0, sizeof(s_last));
}
