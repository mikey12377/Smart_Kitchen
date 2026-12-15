/**
 * @file    backlight.h
 * @brief   LCD 背光控制（PWM 调光 + 空闲自动降亮）
 *
 * 硬件连接：PE5  ->  TIM9_CH1（复用 AF3）
 *           原来的代码把 PE5 当普通 GPIO 用，只能开/关；
 *           改成 PWM 后可以做多级亮度，是整机最省电的一刀
 *           （背光 100~200mA，是全系统最大的可压缩负载）。
 */

#ifndef __BACKLIGHT_H
#define __BACKLIGHT_H

#include <stdint.h>

/* 亮度档位（百分比） */
#define BL_BRIGHT_FULL      100U    /* 有人操作 / 报警时 */
#define BL_BRIGHT_IDLE      25U     /* 无操作超时后 */

/* 空闲多少毫秒后降亮 */
#define BL_IDLE_MS          30000U

/* 初始化：把 PE5 从普通 GPIO 改成 TIM9_CH1 PWM，并点亮到 100% */
void Backlight_Init(void);

/* 设置亮度，0~100 */
void Backlight_Set(uint8_t percent);

/* 报告"有人操作"：立刻恢复全亮并重置空闲计时（触摸、按键、云端命令都可以调） */
void Backlight_NotifyTouch(void);

/* 周期调用（建议 300ms 一次）：超时降亮；报警时强制全亮 */
void Backlight_Task(void);

#endif /* __BACKLIGHT_H */
