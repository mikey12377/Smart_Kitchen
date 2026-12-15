/**
 * @file    baseline.h
 * @brief   气体基线自适应（免手动校准）
 *
 * 设计思想：**两个时间尺度分离**
 *   · 判定用秒级：阈值 = 基线 + 500（基线在这层当常数看）
 *   · 基线用小时级：每分钟最多动 5，时间常数约一小时
 *
 * 燃气泄漏是秒~分钟级，温湿度漂移是小时级，两者差一个数量级，
 * 所以基线"跟得上环境、跟不上泄漏"。
 *
 * 实现用"分钟最小值 + 慢速靠近"：
 *   取最小值是因为泄漏只会让读数变高，只有干净空气才能把最小值拉低。
 */

#ifndef __BASELINE_H
#define __BASELINE_H

#include <stdint.h>

/* 初始化：记录开机时刻，清空统计窗口（必须在 Settings_Load() 之后调用） */
void Baseline_Init(void);

/* 周期调用（在 Gas_Task 里，每 200ms 一次即可） */
void Baseline_Task(void);

/* 手动校准（KEY2）：把基线强制锚到当前读数，并清空统计窗口 */
void Baseline_Anchor(uint32_t value);

/* 调试：返回已经自动更新过多少次（可以用来判断"到底有没有在工作"） */
uint32_t Baseline_UpdateCount(void);

#endif /* __BASELINE_H */
