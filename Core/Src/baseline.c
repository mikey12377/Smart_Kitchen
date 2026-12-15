/**
 * @file    baseline.c
 * @brief   气体基线自适应实现（分钟最小值 + 慢速 EWMA + 冻结护栏）
 *
 * 算法：
 *   ① 每 200ms 更新"本分钟最小值"（最小值 = 干净空气的证据）
 *   ② 每满 60 秒结算一次：
 *        step   = (分钟最小值 - 基线) / 64
 *        step   = 限制在 [-5, +5] 之间          ← 防止被缓慢泄漏带跑
 *        基线  += step
 *        基线  = 限制在 [100, 2000]
 *   ③ 五条冻结条件（任意一条不满足就不更新）
 *
 * 为什么不用"当前值"更新基线：
 *   那样泄漏时基线和阈值会一起涨，永远差一点点不报警 —— 自我毁灭。
 */

#include "baseline.h"
#include "main.h"
#include "app_state.h"
#include "app_config.h"

#define BL_PERIOD_MS        60000U      /* 结算周期：1 分钟 */
#define BL_DIVISOR          64          /* 靠近速度：每次走 1/64 的差距 */
#define BL_STEP_MAX         5           /* 每分钟最多动 5，时间常数约 1 小时 */
#define BL_WARMUP_MS        300000U     /* 开机预热 5 分钟内不更新 */
#define BL_COOLDOWN_MS      600000U     /* 报警结束后 10 分钟内不更新 */
#define BL_MIN_LIMIT        100U        /* 基线下限 */
#define BL_MAX_LIMIT        2000U       /* 基线上限 */

static uint32_t s_minute_min  = 0xFFFFFFFFU;   /* 本分钟内的最小值 */
static uint32_t s_minute_tick = 0;             /* 上一次结算的时刻 */
static uint32_t s_boot_tick   = 0;             /* 开机时刻 */
static uint32_t s_alarm_tick  = 0;             /* 最近一次处于危险状态的时刻 */
static uint8_t  s_inited      = 0;
static uint32_t s_updates     = 0;             /* 自动更新次数（调试用） */

void Baseline_Init(void)
{
    s_minute_min  = 0xFFFFFFFFU;
    s_minute_tick = HAL_GetTick();
    s_boot_tick   = HAL_GetTick();
    s_alarm_tick  = 0;
    s_inited      = 1;
    s_updates     = 0;
}

/* 手动校准：锚到当前值，并清空统计，避免旧的分钟最小值把基线又拉回去 */
void Baseline_Anchor(uint32_t value)
{
    gas_safe_baseline = value;
    s_minute_min      = 0xFFFFFFFFU;
    s_minute_tick     = HAL_GetTick();
    s_alarm_tick      = 0;          /* 手动校准视为"已确认安全"，清掉冷却 */
}

uint32_t Baseline_UpdateCount(void)
{
    return s_updates;
}

void Baseline_Task(void)
{
    uint32_t now = HAL_GetTick();
    uint8_t  allow;
    int32_t  step;
    int32_t  min_v;

    if (s_inited == 0U) {
        Baseline_Init();
        return;
    }

    /* 记录最近一次危险时刻：用于报警后的冷却期 */
    if (is_danger != 0U) {
        s_alarm_tick = now;
    }

    /* ① 更新本分钟最小值（只统计有效读数） */
    if (gas_ready != 0U) {
        if (gas_adc_value < s_minute_min) {
            s_minute_min = gas_adc_value;
        }
    }

    /* ② 还没到一个周期就返回 */
    if ((now - s_minute_tick) < BL_PERIOD_MS) {
        return;
    }
    s_minute_tick = now;

    /* 本分钟一个有效值都没采到：跳过这次 */
    if (s_minute_min == 0xFFFFFFFFU) {
        return;
    }

    /* ③ 五条冻结条件 */
    allow = 1U;
    if (is_danger != 0U) {                                  /* 危险中，绝不更新 */
        allow = 0U;
    }
    if (gas_rate >= (int32_t)GAS_RATE_ALARM) {              /* 正在快速上升 */
        allow = 0U;
    }
    if ((s_alarm_tick != 0U) && ((now - s_alarm_tick) < BL_COOLDOWN_MS)) {
        allow = 0U;                                        /* 报警刚结束，环境还没恢复 */
    }
    if ((now - s_boot_tick) < BL_WARMUP_MS) {
        allow = 0U;                                        /* 开机预热期，MQ-2 读数不稳 */
    }
    if ((s_minute_min < BL_MIN_LIMIT) || (s_minute_min > 4000U)) {
        allow = 0U;                                        /* 数据不合理，丢弃这一分钟 */
    }

    if (allow != 0U) {
        min_v = (int32_t)s_minute_min;
        step  = (min_v - (int32_t)gas_safe_baseline) / BL_DIVISOR;

        if (step > BL_STEP_MAX) {
            step = BL_STEP_MAX;
        } else if (step < -BL_STEP_MAX) {
            step = -BL_STEP_MAX;
        }

        if (step != 0) {
            int32_t nb = (int32_t)gas_safe_baseline + step;

            if (nb < (int32_t)BL_MIN_LIMIT) {
                nb = (int32_t)BL_MIN_LIMIT;
            } else if (nb > (int32_t)BL_MAX_LIMIT) {
                nb = (int32_t)BL_MAX_LIMIT;
            }
            if ((uint32_t)nb != gas_safe_baseline) {
                gas_safe_baseline = (uint32_t)nb;
                s_updates++;
            }
        }
    }

#if BASELINE_DEBUG
    {
        char b[72];
        (void)snprintf(b, sizeof(b), "[BL] min=%lu base=%lu upd=%s n=%lu\r\n",
                       (unsigned long)s_minute_min,
                       (unsigned long)gas_safe_baseline,
                       (allow != 0U) ? "yes" : "no",
                       (unsigned long)s_updates);
        UART6_Print(b);
    }
#endif

    /* 为下一分钟重新开始 */
    s_minute_min = 0xFFFFFFFFU;
}
