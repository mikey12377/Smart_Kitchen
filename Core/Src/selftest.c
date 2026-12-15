/**
  * @file    selftest.c
  * @brief   上电硬件自检（风扇/继电器/蜂鸣器/电机）
  */
#include "main.h"
#include "adc.h"
#include "i2c.h"
#include "tim.h"
#include "usart.h"
#include "gpio.h"
#include "app_config.h"
#include "app_state.h"
#include "bsp.h"
#include "lvgl_app.h"
#include "sensor.h"
#include <stdio.h>
#include <string.h>
void Hardware_Self_Test(void)
{
    uint8_t i;

    UART6_Print("=== HARDWARE SELF TEST ===\r\n");
    UI_Toast("SELF TEST");//屏幕上显示1.5s
    Beep_Blocking(150);                 /* 自检提示 */
    HAL_Delay(400);

    /* 1. 风扇转 1 秒 */
    UART6_Print("1/4 FAN on (1s)\r\n");
    UI_Toast("1 FAN");
    HAL_GPIO_WritePin(FAN_GPIO_Port, FAN_Pin, GPIO_PIN_SET); //风扇开
    HAL_Delay(1200);                                         //风扇转1.2s
    HAL_GPIO_WritePin(FAN_GPIO_Port, FAN_Pin, GPIO_PIN_RESET);//风扇关
    Beep_Blocking(80);                  /* 该步骤结束提示 */

    /* 2. 继电器吸合 3 次：每次吸合后跟一声提示音，方便数清楚 */
    UART6_Print("2/4 RELAY x3 (click + beep)\r\n");
    UI_Toast("2 RELAY x3");
    for (i = 0; i < 3; i++) {
        HAL_GPIO_WritePin(JD_GPIO_Port, JD_Pin, GPIO_PIN_RESET);   /* 低电平吸合 */
        HAL_Delay(450);
        HAL_GPIO_WritePin(JD_GPIO_Port, JD_Pin, GPIO_PIN_SET);     /* 释放 */
        HAL_Delay(250);
        Beep_Blocking(70);                                         /* “滴”一声 = 完成第 i+1 次 */
        HAL_Delay(250);
    }

    /* 3. 蜂鸣器长响 0.6 秒 */
    UART6_Print("3/4 BUZZER (0.6s)\r\n");
    UI_Toast("3 BUZZER");
    Beep_Blocking(600);

    /* 4. 电机正转 200 步再反转 200 步，净位移为 0 */
    UART6_Print("4/4 MOTOR +200 / -200\r\n");
    UI_Toast("4 MOTOR");
    window_target = window_pos + 200;
    motor_running = 1;
    while (motor_running != 0) Stepper_Task();

    window_target = window_pos - 200;
    motor_running = 1;
    while (motor_running != 0) Stepper_Task();

    UART6_Print("=== SELF TEST DONE ===\r\n");
    UI_Toast("SELF TEST OK");
    Beep_Blocking(120);
    Boot_Blink(5, 80, 80);
}
