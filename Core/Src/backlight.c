/**
 * @file    backlight.c
 * @brief   LCD 背光 PWM 调光实现
 *
 * 为什么用 TIM9：
 *   PE5 的复用功能 AF3 正好是 TIM9_CH1，不需要飞线、不用改板。
 *
 * 频率怎么算：
 *   TIM9 挂在 APB2 上。APB2 = 84MHz，且分频 ≠ 1，
 *   所以定时器时钟 = 84MHz × 2 = 168MHz（STM32 的"×2 规则"）。
 *   PSC = 167  ->  168MHz / 168 = 1MHz 计数时钟
 *   ARR = 999  ->  1MHz / 1000 = 1kHz PWM
 *   1kHz 远高于人眼闪烁感知，且不会让背光驱动电路啸叫。
 */

#include "backlight.h"
#include "main.h"
#include "app_state.h"

static TIM_HandleTypeDef htim9_bl;
static uint32_t s_last_active = 0;      /* 最后一次"有人操作"的时刻 */
static uint8_t  s_cur_percent = 0;      /* 当前亮度，避免重复写寄存器 */

/* 初始化背光 PWM。必须在 MX_GPIO_Init() 之后调用，
   因为 MX_GPIO_Init() 里会把 PE5 配成普通输出，会把这里的复用配置覆盖掉。 */
void Backlight_Init(void)
{
    GPIO_InitTypeDef gpio = {0};
    TIM_OC_InitTypeDef oc = {0};

    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_TIM9_CLK_ENABLE();

    /* PE5 -> AF3（TIM9_CH1） */
    gpio.Pin       = LCD_BL_Pin;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_NOPULL;
    gpio.Speed     = GPIO_SPEED_FREQ_LOW;
    gpio.Alternate = GPIO_AF3_TIM9;
    HAL_GPIO_Init(LCD_BL_GPIO_Port, &gpio);

    /* 1kHz PWM，初始占空比 100% */
    htim9_bl.Instance               = TIM9;
    htim9_bl.Init.Prescaler         = 168U - 1U;
    htim9_bl.Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim9_bl.Init.Period            = 1000U - 1U;
    htim9_bl.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim9_bl.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
    (void)HAL_TIM_PWM_Init(&htim9_bl);

    oc.OCMode     = TIM_OCMODE_PWM1;
    oc.Pulse      = 1000U;
    oc.OCPolarity = TIM_OCPOLARITY_HIGH;
    oc.OCFastMode = TIM_OCFAST_DISABLE;
    (void)HAL_TIM_PWM_ConfigChannel(&htim9_bl, &oc, TIM_CHANNEL_1);
    (void)HAL_TIM_PWM_Start(&htim9_bl, TIM_CHANNEL_1);

    s_last_active = HAL_GetTick();
    s_cur_percent = BL_BRIGHT_FULL;
}

/* 设置亮度：percent = 0~100。占空比 = percent/100。 */
void Backlight_Set(uint8_t percent)
{
    uint32_t pulse;

    if (percent > 100U) {
        percent = 100U;
    }
    if (percent == s_cur_percent) {
        return;                     /* 亮度没变就不写寄存器，省得频繁操作 */
    }

    pulse = (1000U * (uint32_t)percent) / 100U;
    __HAL_TIM_SET_COMPARE(&htim9_bl, TIM_CHANNEL_1, pulse);
    s_cur_percent = percent;
}

/* 有人操作：恢复全亮，并重新开始计时 */
void Backlight_NotifyTouch(void)
{
    s_last_active = HAL_GetTick();
    Backlight_Set(BL_BRIGHT_FULL);
}

/* 周期调用：危险时强制全亮；否则长时间无人操作就降亮省电。
   注意：报警期间绝不允许降亮 —— 安全信息必须始终看得见。 */
void Backlight_Task(void)
{
    if ((alarm_out != 0U) || (is_danger != 0U)) {
        s_last_active = HAL_GetTick();     /* 报警期间一直算"有人看着" */
        Backlight_Set(BL_BRIGHT_FULL);
        return;
    }

    if ((HAL_GetTick() - s_last_active) >= BL_IDLE_MS) {
        Backlight_Set(BL_BRIGHT_IDLE);
    }
}
