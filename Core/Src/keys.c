/**
  * @file    keys.c
  * @brief   按键：KEY2 短按校准气体基线、KEY3 长按 1.5 秒恢复出厂
  *
  * 两个按键都在任务里做 20ms 轮询消抖，不占中断。    周期性采样（用来消抖）+边沿检测  pressed = 0表示没有按下，可以按   1表示正在按  ，2表示一直在按没有松开
  * 校准结果会写进 Flash（见 settings.c），所以断电、重新烧录都不用再校准。
  */
#include "main.h"
#include "baseline.h"
#include "adc.h"
#include "i2c.h"
#include "tim.h"
#include "usart.h"
#include "gpio.h"
#include "app_config.h"
#include "app_state.h"
#include "bsp.h"
#include "lvgl_app.h"
#include "settings.h"
#include <stdio.h>
#include <string.h>
/* KEY2 短按：把当前气体读数存成新基线，并写入 Flash，下次开机自动恢复。 */
void Key_Calibrate_Task(void)
{
    static uint32_t last_time = 0;//上一次执行本函数的时间
    static uint8_t  key_pressed = 0;//按键状态0表示没按，1表示正在按

    if (HAL_GetTick() - last_time < 20U) return;//距离上次执行不足20ms，直接返回
    last_time = HAL_GetTick();                  //记录本次执行时间

    if (HAL_GPIO_ReadPin(KEY2_GPIO_Port, KEY2_Pin) == GPIO_PIN_RESET) {//读到低电平表示按下
        if (key_pressed == 0) {
            key_pressed = 1;
            Beep(60);                 /* 按下就先响一声，确认按键有效 */
            if ((gas_ready != 0) && (gas_adc_value >= GAS_CALIB_MIN_VALUE)) {
                gas_safe_baseline = gas_adc_value;//把当前读数作为安全基线
                Settings_SaveBaseline(gas_safe_baseline);//写进Flash
                Baseline_Anchor(gas_safe_baseline);   /* 同时清空自适应统计窗口，否则旧的分钟最小值会把基线又拉回去 */
                UI_Toast("CALIB OK");
                UART6_Print("--- Calibration Success ---\r\n");
            } else {
                UI_Toast("CALIB FAILED");
                UART6_Print("--- Calibration Ignored ---\r\n");
            }
        }
    } else {//按键松开  要清零方便下一次按下
        key_pressed = 0;//按键松开回到复位状态，下次按还能触发
    }
}

/* KEY3 长按 1.5 秒：恢复出厂设置（清报警、复位基线、关窗回位）。 */
void Key_Test_Reset_Task(void)
{
    static uint32_t last_time = 0;//按下那一刻的时间戳  static局部变量，为了记住上次的状态
    static uint32_t press_start_time = 0;
    static uint8_t  key_pressed = 0;

    if (HAL_GetTick() - last_time < 20U) return;
    last_time = HAL_GetTick();

    if (HAL_GPIO_ReadPin(KEY3_GPIO_Port, KEY3_Pin) == GPIO_PIN_RESET) {
        if (key_pressed == 0) {       //刚按下
            key_pressed = 1;
            press_start_time = HAL_GetTick();   //记下按的时刻
            Beep(60);                 /* 按下短响：告诉你按键被识别到了 */
        } else if ((key_pressed == 1) && (HAL_GetTick() - press_start_time >= 1500U)) {
            gas_safe_baseline = 300;
            Settings_ResetBaseline();//写进Flash
            is_danger = 0;            //清除危险标志
            voice_alarm = 0;          /* 恢复出厂：语音强制也一起撤销 */
            voice_fan = 0;
            voice_valve_off = 0;      //撤销语音/手动关的燃气
            window_target = 0;        /* 把窗户关回去 */
            motor_running = 1;        //启动电机去执行
            Beep(300);                /* 长按确认：长响一声 */
            UI_Toast("FACTORY RESET");
            UART6_Print("--- Factory Reset ---\r\n");
            key_pressed = 2;          /* 防止按住不放重复触发 */
        }
    } else {
        key_pressed = 0;
    }
}
