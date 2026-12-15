/**
  * @file    flash_log.h
  * @brief   掉电不丢的报警日志（写 STM32 内部 Flash）
  *
  * 存哪：Flash Sector 11（0x080E0000，128 KB），程序区之外，互不影响。
  * 存什么：一条 16 字节；一次报警拆成 START（触发）和 END（解除）两条，
  *         这样即使报警过程中掉电，触发时刻也已经落盘了。
  * 掉电安全：每条的 magic 字段最后写，配合 CRC，写一半的记录会被当成无效丢弃。
  */
#ifndef __FLASH_LOG_H__
#define __FLASH_LOG_H__

#include <stdint.h>

typedef struct {
    uint32_t magic;     /* 0xA55A0001=START  0xA55A0002=END */
    uint32_t time;      /* Unix 时间戳（UTC 秒），0 表示未联网、时间未知 */
    uint16_t gas;       /* START: 触发时的 ADC；END: 峰值 */
    uint16_t peak;      /* 峰值 */
    uint16_t dur;       /* 持续秒数（START 恒为 0） */
    uint8_t  crc;       /* 前 14 字节的校验和 */
    uint8_t  rsv;       /* 保留，凑满 16 字节 */
} FlashLogEntry;

/* 上电调用一次：扫描已有记录，恢复累计次数和"最近一次报警"摘要 */
void FlashLog_Init(void);

/* 报警触发 / 解除时各调用一次，返回 1 表示写入成功 */
uint8_t FlashLog_AddStart(uint32_t unixTime, uint16_t gas);
uint8_t FlashLog_AddEnd(uint32_t unixTime, uint16_t peak, uint16_t dur);

/* 摘要：供属性上报使用 */
uint32_t FlashLog_Count(void);       /* 累计报警次数（掉电保留） */
uint32_t FlashLog_LastTime(void);    /* 最近一次触发时刻 */
uint16_t FlashLog_LastGas(void);     /* 最近一次触发时的读数 */
uint16_t FlashLog_LastPeak(void);    /* 最近一次的峰值 */
uint16_t FlashLog_LastDur(void);     /* 最近一次的持续秒数 */
uint8_t  FlashLog_IsFull(void);      /* 日志区写满了 */

/* 读第 idx 条原始记录（给以后做"完整列表"用） */
uint8_t  FlashLog_Read(uint32_t idx, FlashLogEntry *out);

/* 清空（擦除整个扇区，会停顿 1~2 秒，只能由用户主动触发） */
void FlashLog_Clear(void);

#endif /* __FLASH_LOG_H__ */
