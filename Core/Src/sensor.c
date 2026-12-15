/**
  * @file    sensor.c
  * @brief   传感器与执行器：气体采样判定 + 风扇/继电器/蜂鸣器/步进电机
  *
  * 核心是 Gas_Task() 里的危险判定：
  *   读数 > 基线 + 500  → 危险（is_danger = 1）
  *   读数 < 基线 + 350  → 解除（回差 150，防止临界抖动导致继电器反复动作）
  *
  * 执行器都是"输出跟随状态"的写法：任务只判断状态有没有变化，
  * 变了才写一次 IO，比每个周期都写要干净。
  */
#include "main.h"
#include <math.h>
#include "baseline.h"
#include "adc.h"
#include "i2c.h"
#include "tim.h"
#include "usart.h"
#include "gpio.h"
#include "app_config.h"
#include "app_state.h"
#include "bsp.h"
#include "flash_log.h"
#include <stdio.h>
#include <string.h>

/* 28BYJ-48 八拍（半步）驱动时序：IN1~IN4 依次导通，每次只改变一相，
 * 磁场转 45°，电机就走一小步。
 *   接线：PB4->IN1  PB5->IN2  PA4->IN3  PA5->IN4，电机红线接 ULN2003 的 +
 * 注意：如果出现一个方向能转、另一个方向只震，先查四根相线是否虚接，
 *       再查 ULN2003 的 5V 和共地 —— 不是这段代码的问题。
 */
static const uint8_t stepSequence[8][4] = {
    {1,0,0,0}, {1,1,0,0}, {0,1,0,0}, {0,1,1,0},
    {0,0,1,0}, {0,0,1,1}, {0,0,0,1}, {1,0,0,1}
};
/* ============================================================================
 *  气体信号处理算法（"加算法"就落在这里）
 *
 *  处理链：原始均值 -> 限幅 -> 中值 -> 一阶低通 -> 变化率
 *
 *  ① 限幅：单次跳变超过 GAS_LIMIT_STEP 就压回边界。
 *     作用：挡掉静电、电源干扰造成的离谱值（比如突然跳到 4000）。
 *  ② 中值：取最近 5 次的中位数。
 *     作用：专门对付偶发尖峰 —— 平均滤波会被尖峰"拉高"，中值不会。
 *  ③ 一阶低通：y = y + a*(x - y)，a = 1/4。
 *     作用：让曲线平滑、报警不抖；只占 1 个变量，比队列省内存。
 *  ④ 变化率：d(值)/dt，换算成"每秒涨多少"。
 *     作用：浓度还没超标但涨得很快时提前报警（泄漏早期发现）。
 * ========================================================================== */
static uint32_t s_med_buf[GAS_MED_N];
static uint8_t  s_med_idx     = 0;
static uint8_t  s_med_cnt     = 0;
static int32_t  s_filt        = 0;
static uint8_t  s_first       = 1;
static int32_t  s_prev_filt   = 0;
static uint32_t s_prev_tick   = 0;
static uint8_t  s_rise_cnt    = 0;
static uint8_t  s_rise_alarm  = 0;

/* 取最近 N 次的中位数。N 很小，直接插入排序，开销可忽略。 */
static uint32_t Gas_Median(void)
{
    uint32_t a[GAS_MED_N];
    uint8_t  i, j, n = s_med_cnt;
    uint32_t tmp;

    for (i = 0; i < n; i++) {
        a[i] = s_med_buf[i];
    }
    for (i = 1; i < n; i++) {
        tmp = a[i];
        j = i;
        while ((j > 0U) && (a[j - 1U] > tmp)) {
            a[j] = a[j - 1U];
            j--;
        }
        a[j] = tmp;
    }
    return a[n / 2U];
}

/* 主处理：输入原始均值，输出滤波后的值；同时更新 gas_rate 和"快速上升"标志 */
static uint32_t Gas_Process(uint32_t raw, uint32_t now)
{
    int32_t v;
    int32_t rate;

    /* ① 限幅：以当前滤波值为参考，单次跳变不许多于 GAS_LIMIT_STEP */
    if (s_first == 0U) {
        if ((int32_t)raw > s_filt + (int32_t)GAS_LIMIT_STEP) {
            raw = (uint32_t)(s_filt + (int32_t)GAS_LIMIT_STEP);
        } else if ((int32_t)raw + (int32_t)GAS_LIMIT_STEP < s_filt) {
            raw = (s_filt > (int32_t)GAS_LIMIT_STEP)
                  ? (uint32_t)(s_filt - (int32_t)GAS_LIMIT_STEP) : 0U;
        }
    }

    /* ② 中值 */
    s_med_buf[s_med_idx] = raw;
    s_med_idx = (uint8_t)((s_med_idx + 1U) % GAS_MED_N);
    if (s_med_cnt < GAS_MED_N) {
        s_med_cnt++;
    }
    v = (int32_t)Gas_Median();

    /* ③ 一阶低通 */
    if (s_first != 0U) {
        s_filt  = v;                 /* 第一个点直接作为初值，避免从 0 缓慢爬升 */
        s_first = 0U;
    } else {
        s_filt += ((v - s_filt) * (int32_t)GAS_LP_NUM) / (int32_t)GAS_LP_DEN;
    }

    /* ④ 变化率：每秒涨/跌多少 */
    if ((s_prev_tick != 0U) && (now > s_prev_tick)) {
        rate = ((s_filt - s_prev_filt) * 1000) / (int32_t)(now - s_prev_tick);
    } else {
        rate = 0;
    }
    gas_rate    = rate;
    s_prev_filt = s_filt;
    s_prev_tick = now;

    /* ⑤ 快速上升判据：变化率超阈值 + 已高于基线一定幅度，连续 N 次确认 */
    if ((rate >= (int32_t)GAS_RATE_ALARM) &&
        (s_filt > (int32_t)(gas_safe_baseline + GAS_RATE_MIN_DELTA))) {
        if (s_rise_cnt < GAS_RATE_CONFIRM) {
            s_rise_cnt++;
        }
    } else if (rate < ((int32_t)GAS_RATE_ALARM / 2)) {
        s_rise_cnt = 0;              /* 变化率降下来才清零，避免在阈值附近反复抖 */
    }
    s_rise_alarm = (s_rise_cnt >= GAS_RATE_CONFIRM) ? 1U : 0U;

    return (uint32_t)((s_filt > 0) ? s_filt : 0);
}

/* 供判定使用：是否处于"快速上升"状态 */
static uint8_t Gas_RiseAlarm(void)
{
    return s_rise_alarm;
}

/* 气体采样与危险判定。每次取 8 个点求平均，超过"基线+500"判危险，低于"基线+350"才解除（带回差，防止临界抖动）。 */
void Gas_Task(void)
{
    static uint32_t last_time = 0;
    uint32_t sum = 0;
    uint8_t  i, n = 0;
    HAL_StatusTypeDef st;

    if (HAL_GetTick() - last_time < GAS_SAMPLE_MS) return;
    last_time = HAL_GetTick();

    /* 单次转换模式：每次采样都 Start 一次，转换完再 Stop。
       这是 STM32F4 上最稳的轮询用法（连续模式只 Start 一次容易出现只采到一次的情况） */
    for (i = 0; i < GAS_AVG_SAMPLES; i++) {
        (void)HAL_ADC_Start(&hadc1);
        st = HAL_ADC_PollForConversion(&hadc1, 10);
        if (st == HAL_OK) {
            sum += HAL_ADC_GetValue(&hadc1);
            n++;
        } else {
            gas_err = (uint8_t)st;    /* 记下失败原因，显示在屏幕上 */
        }
        (void)HAL_ADC_Stop(&hadc1);
    }
    if (n == 0) return;               /* 一次都没取到就不更新，保持上一次的值 */
    if (n == GAS_AVG_SAMPLES) gas_err = 0;

    gas_raw_value = sum / n;                                  /* 原始均值，留作对比 */
    gas_adc_value = Gas_Process(gas_raw_value, HAL_GetTick()); /* 滤波后的值，下游全用它 */
    Baseline_Task();   /* 基线自适应：每分钟最多动 5，报警/快升/预热期冻结 */
    gas_ready = 1;
    gas_samples += n;
    if (gas_adc_value > gas_max) gas_max = gas_adc_value;
#if GAS_ALGO_DEBUG
    /* 把"原始值"和"滤波值"一起打出来，粘到 Excel 里就能画优化前后的对比曲线 */
    {
        char alg[56];
        (void)snprintf(alg, sizeof(alg), "ALG,%lu,%lu,%ld\r\n",
                       (unsigned long)gas_raw_value, (unsigned long)gas_adc_value,
                       (long)gas_rate);
        UART6_Print(alg);
    }
#endif

    /* 回差判定：超过 基线+500 报警，低于 基线+350 才解除 */
    static uint8_t  last_danger_state = 0;   // 记录上一次的状态，防止重复播报
    static uint32_t danger_start_up   = 0;   // 本次报警开始时的上电秒数
    static uint16_t danger_peak       = 0;   // 本次报警期间的峰值

#if GAS_DEBUG
    /* 每秒打印一次实时读数，标定时用：对着传感器放气时看这个数有没有变 */
    {
        static uint32_t last_dbg = 0;
        if ((HAL_GetTick() - last_dbg) >= 1000U) {
            char dbg[64];
            last_dbg = HAL_GetTick();
            (void)snprintf(dbg, sizeof(dbg), "[GAS] v=%lu base=%lu th=%lu danger=%u\r\n",
                           (unsigned long)gas_adc_value,
                           (unsigned long)gas_safe_baseline,
                           (unsigned long)(gas_safe_baseline + GAS_ALARM_DELTA),
                           (unsigned)is_danger);
            UART6_Print(dbg);
        }
    }
#endif

    if ((gas_adc_value > gas_safe_baseline + GAS_ALARM_DELTA) ||
        (Gas_RiseAlarm() != 0U)) {
        is_danger = 1;

        if (last_danger_state == 0) {
            /* 上升沿：通知语音模块，同时写一条 Flash 日志。
               先落盘再干活 —— 哪怕报警中途掉电，触发时刻也保住了。 */
            UART1_Send((const uint8_t *)"A", 1);   /* 带互斥量：语音任务也在用这个串口 */
            danger_start_up = HAL_GetTick() / 1000U;
            danger_peak     = (uint16_t)gas_adc_value;
            (void)FlashLog_AddStart(BSP_UnixNow(), (uint16_t)gas_adc_value);
        } else if (gas_adc_value > danger_peak) {
            danger_peak = (uint16_t)gas_adc_value;
        }
    } else if ((gas_adc_value < gas_safe_baseline + GAS_CLEAR_DELTA) &&
               (gas_rate < (int32_t)GAS_RATE_ALARM)) {
        is_danger = 0;

        // 【新增】危险解除了，发暗号 'B' 让语音播报“警报解除”
        if (last_danger_state == 1) {
            UART1_Send((const uint8_t *)"B", 1);
            /* 下降沿：补一条结束记录，带上峰值和持续时长 */
            (void)FlashLog_AddEnd(BSP_UnixNow(), danger_peak,
                                  (uint16_t)(HAL_GetTick() / 1000U - danger_start_up));
        }
    }
    last_danger_state = is_danger; // 更新状态
}

/* 报警指示灯。报警时 200ms 快闪；不报警时熄灭。 */
void LED_Task(void)
{
    static uint32_t blink_time = 0;
    static uint8_t  active = 0;

    if (alarm_out == 0) {
        if (active) {                 /* 退出报警时确保灯是灭的 */
            active = 0;
            HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, GPIO_PIN_RESET);
        }
        return;
    }

    if (active == 0) {                /* 刚进入报警，重新开始闪烁节奏 */
        active = 1;
        blink_time = HAL_GetTick();
    }
    if (HAL_GetTick() - blink_time >= 200U) {
        blink_time = HAL_GetTick();
        HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
    }
}

/* 风扇输出。只在状态变化时写一次 IO，避免每个周期都重复操作。 */
void Fan_Task(void)
{
    static uint8_t last_state = 0xFF; /* 0xFF = 还没输出过 */

    if (fan_out == last_state) return;
    last_state = fan_out;
    HAL_GPIO_WritePin(FAN_GPIO_Port, FAN_Pin,
                      (fan_out != 0) ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/* 燃气电磁阀。继电器低电平吸合 = 切断燃气（fail-safe 设计）。 */
void Relay_Task(void)
{
    static uint8_t last_state = 0xFF;

    if (valve_shut == last_state) return;
    last_state = valve_shut;
    /* 继电器低电平有效：valve_shut=1 时吸合 = 切断燃气 */
    HAL_GPIO_WritePin(JD_GPIO_Port, JD_Pin,
                      (valve_shut != 0) ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

/* 蜂鸣器节奏控制。用 TIM2 的 PWM 出音调，按状态机输出"报警音"或"按键提示音"。 */
void Buzzer_Task(void)
{
    static uint32_t next_time = 0;
    static uint8_t  step = 0;
    static uint8_t  loop_cnt = 0;
    static uint8_t  active = 0;

    if (alarm_out == 0) {
        if (active) {                 /* 只在退出报警时关一次 PWM */
            __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, 0);
            step = 0;
            loop_cnt = 0;
            active = 0;
            beep_until = 0;           /* 报警优先，清掉没响完的提示音 */
        }
        /* 按键提示音：到点自动关 */
        if (beep_until != 0) {
            if ((int32_t)(HAL_GetTick() - beep_until) >= 0) {
                __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, 0);
                beep_until = 0;
            }
        }
        return;
    }
    active = 1;

    if ((int32_t)(HAL_GetTick() - next_time) < 0) return;

    /* ---------- 报警音型：低-高-停-三连短促（一轮约 2.2 秒） ----------
     * 先算 TIM2 的计数时钟（注意定时器的"×2 规则"）：
     *     APB1  = 168MHz / 4 = 42MHz
     *     APB1 分频 ≠ 1，所以 TIM2 的时钟 = 42MHz x 2 = 84MHz
     *     PSC = 83  →  84MHz / (83+1) = 1MHz，即每 1us 计一次数
     * 于是：
     *     ARR = 370  →  1MHz / 370 = 约 2700Hz（高音）
     *     ARR = 740  →  1MHz / 740 = 约 1350Hz（低音）
     *     CCR 取 ARR 的一半 = 50% 占空比（方波，能量最大、谐波最少）
     *     CCR = 0    →  占空比 0% → 静音
     * 改完 ARR 紧跟的 EGR = TIM_EGR_UG 是"立即装载"：
     * 不写这句，新的 ARR 要等当前周期数完才生效，音调切换会延迟。 */
    switch (step) {
        /* 0：低音长鸣 150ms —— 报警"咚"的第一声 */
        case 0: __HAL_TIM_SET_AUTORELOAD(&htim2, 370); htim2.Instance->EGR = TIM_EGR_UG; __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, BUZZ_CCR(370)); next_time = HAL_GetTick() + 150; step = 1; break;
        /* 1：静音 60ms —— 制造两段之间的断点 */
        case 1: __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, 0); next_time = HAL_GetTick() + 60; step = 2; break;
        /* 2：高音长鸣 250ms —— 第二声更尖，听觉上更警觉 */
        case 2: __HAL_TIM_SET_AUTORELOAD(&htim2, 740); htim2.Instance->EGR = TIM_EGR_UG; __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, BUZZ_CCR(740)); next_time = HAL_GetTick() + 250; step = 3; break;
        /* 3：静音 300ms，并复位计数器，准备后面的三连短促 */
        case 3: __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, 0); next_time = HAL_GetTick() + 300; loop_cnt = 0; step = 4; break;
        /* 4：高音短鸣 90ms —— 三连短促的第 1/2/3 次 */
        case 4: __HAL_TIM_SET_AUTORELOAD(&htim2, 370); htim2.Instance->EGR = TIM_EGR_UG; __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, BUZZ_CCR(370)); next_time = HAL_GetTick() + 90; step = 5; break;
        /* 5：静音 70ms；数满 3 次就进 6，否则回到 4 再来一次 */
        case 5: __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, 0); next_time = HAL_GetTick() + 70; loop_cnt++; step = (loop_cnt >= 3) ? 6 : 4; break;
        /* 6：收尾静音 1 秒，然后回到起点开始下一轮 */
        case 6: __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, 0); next_time = HAL_GetTick() + 1000; step = 0; break;
        default: step = 0; break;
    }
}

/* 28BYJ-48 步进电机驱动。按 8 拍时序输出四相，带加速曲线（从慢到快）和到位自动断电。 */
void Stepper_Task(void)
{
    static uint32_t last_step_time = 0;
    static uint8_t  step_idx = 0;
    static uint32_t steps_done = 0;      /* 本次动作已经走了多少步，用来算加速曲线 */
    static int8_t   dir = 0;             /* 1=开 -1=关 0=没在动 */
    uint32_t interval;

    if (motor_running == 0) {
        dir = 0;                         /* 停下来就清掉方向，下次重新起步 */
        return;
    }

    /* 方向变了（新的一次动作，或者中途换向）就重新从慢速起步 */
    {
        int8_t d = 0;
        if (window_pos < window_target)      d = 1;
        else if (window_pos > window_target) d = -1;

        if ((d != 0) && (d != dir)) {
            dir = d;
            steps_done = 0;
        }
    }

    /* 加速曲线：前 MOTOR_ACCEL_STEPS 步从起步节拍线性降到最高速，
       之后再按最高速走。没有这一段时，从静止直接全速启动很容易丢步（表现为只震动不转）。 */
    if (steps_done < MOTOR_ACCEL_STEPS) {
        uint32_t span = (uint32_t)MOTOR_START_STEP_MS - (uint32_t)MOTOR_STEP_MS;
        interval = (uint32_t)MOTOR_START_STEP_MS - (span * steps_done) / MOTOR_ACCEL_STEPS;
    } else {
        interval = MOTOR_STEP_MS;
    }

    if (HAL_GetTick() - last_step_time < interval) return;
    last_step_time = HAL_GetTick();

    if (window_pos == window_target) {          /* 到位，四相全部断电 */
        motor_running = 0;
        HAL_GPIO_WritePin(IN1_GPIO_Port, IN1_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(IN2_GPIO_Port, IN2_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(IN3_GPIO_Port, IN3_Pin, GPIO_PIN_RESET);
        HAL_GPIO_WritePin(IN4_GPIO_Port, IN4_Pin, GPIO_PIN_RESET);
        return;
    }

    HAL_GPIO_WritePin(IN1_GPIO_Port, IN1_Pin, stepSequence[step_idx][0] ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(IN2_GPIO_Port, IN2_Pin, stepSequence[step_idx][1] ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(IN3_GPIO_Port, IN3_Pin, stepSequence[step_idx][2] ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(IN4_GPIO_Port, IN4_Pin, stepSequence[step_idx][3] ? GPIO_PIN_SET : GPIO_PIN_RESET);

    if (window_pos < window_target) {           /* 往开的方向走 */
        step_idx = (uint8_t)((step_idx + 1) % 8);
        window_pos++;
    } else {                                    /* 往关的方向走 */
        step_idx = (step_idx == 0) ? 7 : (uint8_t)(step_idx - 1);
        window_pos--;
    }
    steps_done++;
}

/* 由 ADC 码值估算可燃气体浓度（ppm）。
 * 基线(base)当作洁净空气电阻 R0；Rs/R0 的比值里负载电阻 RL 会约掉，
 * 所以只需要模块供电 Vc 与两次分压电压。
 * 曲线取数据手册 LPG（丙烷/丁烷）典型拟合：Rs/R0 = 11.65 * ppm^(-0.464)
 * 注意：曲线是典型值，误差约 ±30%，只能作为参考量。 */
uint32_t Gas_AdcToPpm(uint32_t adc, uint32_t base)
{
    float v, v0, ratio, ppm;

    if ((adc == 0U) || (base == 0U)) {
        return 0U;
    }
    v  = (float)adc  * MQ2_VREF / MQ2_FULL;
    v0 = (float)base * MQ2_VREF / MQ2_FULL;
    if ((v <= 0.0f) || (v0 <= 0.0f) || (v >= MQ2_VC) || (v0 >= MQ2_VC)) {
        return 0U;
    }

    ratio = ((MQ2_VC - v) / v) / ((MQ2_VC - v0) / v0);
    if (ratio <= 0.0f) {
        return 0U;
    }

    ppm = powf(10.0f, (log10f(ratio) - MQ2_PPM_B) / MQ2_PPM_M);
    if (ppm < 0.0f)      ppm = 0.0f;
    if (ppm > 99999.0f)  ppm = 99999.0f;
    return (uint32_t)ppm;
}

