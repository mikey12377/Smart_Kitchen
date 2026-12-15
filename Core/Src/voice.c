/**
  * @file    voice.c
  * @brief   天问 Block AI 语音模块（USART1，9600 8N1）
  *
  * 接收协议：ASCII '1'~'7'、原始字节 1~7、或字母 'E'~'K' 都接受；
  *           'Q'/'q' 表示"空气状态查询"，回一个字节 'S'(安全) / 'W'(预警) / 'D'(危险)。
  *
  * 命令表：1 开窗  2 关窗  3 风扇开  4 风扇关  5 关燃气  6 报警开  7 报警解除
  *
  * ============================================================================
  * 【接线记录 · 2026-12-02 实测通过】
  *   这个天问模块的串口在 **PA2 / PA3**，不是 PB5 / PB6（那两个脚是普通 IO）。
  *     PA2 / PA3  ──>  STM32 的 PA9(USART1_TX) 和 PA10(USART1_RX)
  *     模块 GND   ──>  主板 GND（必须共地）
  *     模块 5V    ──>  5V
  *
  *   ⚠️ 排错提示：如果出现"模块能听到、能响一声，但屏幕/功能没反应"，
  *      说明模块的识别没问题、但串口没接对 —— STM32 一个字节都收不到。
  *      先查 PA2/PA3 这两根线（接 PB5/PB6 一定没反应），
  *      再把 app_config.h 里的 VOICE_DEBUG 置 1，串口能看到收到的字节。
  * ============================================================================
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
#include "voice.h"
#include <stdio.h>
#include <string.h>
/* 挂上 USART1 的单字节接收中断。串口一旦出错必须重新挂，否则语音会永久失联。 */
void Voice_Rx_Arm(void)
{
    if (HAL_UART_Receive_IT(&huart1, (uint8_t *)&voice_rx_byte, 1) != HAL_OK) {
        (void)HAL_UART_AbortReceive(&huart1);
        __HAL_UART_CLEAR_OREFLAG(&huart1);
        (void)HAL_UART_Receive_IT(&huart1, (uint8_t *)&voice_rx_byte, 1);
    }
}

/* 把当前空气状态回发给语音模块：S=安全  W=预警  D=危险，模块据此播报。 */
void Voice_SendAirStatus(void)
{
    uint8_t r;

    if (is_danger != 0) {
        r = 'D';
        UI_Toast("AIR: DANGER");
        UART6_Print("[VOICE] air = DANGER\r\n");
    } else if ((gas_ready != 0) &&
               (gas_adc_value > gas_safe_baseline + (GAS_ALARM_DELTA / 2U))) {
        r = 'W';
        UI_Toast("AIR: WARNING");
        UART6_Print("[VOICE] air = WARNING\r\n");
    } else {
        r = 'S';
        UI_Toast("AIR: SAFE");
        UART6_Print("[VOICE] air = SAFE\r\n");
    }

    UART1_Send(&r, 1);   /* 带互斥量：气体任务也会往这个串口发 'A'/'B' */
}

/* 执行一条语音命令。命令号 1~8 对应开窗/关窗/风扇开/风扇关/关燃气/报警开/报警解除/全部停止。 */
void Voice_Task(void)
{
    uint8_t c;

#if VOICE_DEBUG
    /* 调试：只要 USART1 收到任何字节就打出来，用来判断是"模块没发"
       还是"发了但没解析成命令" */
    {
        static uint32_t last_total = 0;
        if (voice_rx_total != last_total) {
            char b[48];
            last_total = voice_rx_total;
            (void)snprintf(b, sizeof(b),
                           "[VOICE] rx_total=%lu last=0x%02X '%c'\r\n",
                           (unsigned long)voice_rx_total,
                           (unsigned)voice_last_rx,
                           (voice_last_rx >= 0x20U && voice_last_rx < 0x7FU) ? (char)voice_last_rx : '.');
            UART6_Print(b);
        }
    }
#endif

    /* 状态查询：单独处理，不占用命令编号 */
    if (voice_query != 0) {
        voice_query = 0;
        Voice_SendAirStatus();
        return;
    }

    c = voice_cmd;
    if (c == 0) return;
    voice_cmd = 0;
    voice_last_cmd = c;              /* 屏幕显示：最近执行过哪条命令 */
    Beep(50);                        /* 收到指令先“滴”一声，确认命令已到达 */

    switch (c) {
        case 1:  /* 打开窗户 */
            if (is_danger == 0) {
                window_target = WINDOW_TRAVEL_STEPS;
                motor_running = 1;
                UI_Toast("VOICE: OPEN WIN");
                UART6_Print("[VOICE] window OPEN\r\n");
            } else {
                UI_Toast("DENIED: GAS!");
                Beep(250);           /* 长响 = 该指令被安全逻辑拒绝 */
                UART6_Print("[VOICE] open window DENIED (gas)\r\n");
            }
            break;

        case 2:  /* 关闭窗户 —— 气体超标时拒绝 */
            if (is_danger == 0) {
                window_target = 0;
                motor_running = 1;
                UI_Toast("VOICE: CLOSE WIN");
                UART6_Print("[VOICE] window CLOSE\r\n");
            } else {
                UI_Toast("DENIED: GAS!");
                Beep(250);           /* 长响 = 该指令被安全逻辑拒绝 */
                UART6_Print("[VOICE] close window DENIED (gas)\r\n");
            }
            break;

        case 3:  /* 打开风扇 */
            voice_fan = 1;
            HAL_GPIO_WritePin(FAN_GPIO_Port, FAN_Pin, GPIO_PIN_SET);   /* 直接驱动，立即动作 */
            UI_Toast("VOICE: FAN ON");
            UART6_Print("[VOICE] fan ON\r\n");
            break;

        case 4:  /* 关闭风扇 —— 气体超标时拒绝 */
            if (is_danger == 0) {
                voice_fan = 0;
                HAL_GPIO_WritePin(FAN_GPIO_Port, FAN_Pin, GPIO_PIN_RESET);
                UI_Toast("VOICE: FAN OFF");
                UART6_Print("[VOICE] fan OFF\r\n");
            } else {
                UI_Toast("DENIED: GAS!");
                Beep(250);           /* 长响 = 该指令被安全逻辑拒绝 */
                UART6_Print("[VOICE] fan OFF DENIED (gas)\r\n");
            }
            break;

        case 5:  /* 关闭燃气阀：安全动作，任何状态下都执行 */
            voice_valve_off = 1;
            HAL_GPIO_WritePin(JD_GPIO_Port, JD_Pin, GPIO_PIN_RESET);   /* 直接吸合 = 切断 */
            UI_Toast("VOICE: GAS OFF");
            UART6_Print("[VOICE] gas valve CUT OFF\r\n");
            break;

        case 6:  /* 打开警报 */
            voice_alarm = 1;
            UI_Toast("VOICE: ALARM ON");
            UART6_Print("[VOICE] alarm ON\r\n");
            break;

        case 7:  /* 解除警报 —— 气体超标时拒绝，危险必须由传感器解除 */
            if (is_danger == 0) {
                voice_alarm = 0;
                UI_Toast("VOICE: ALARM OFF");
                UART6_Print("[VOICE] alarm OFF\r\n");
            } else {
                UI_Toast("DENIED: GAS!");
                Beep(250);           /* 长响 = 该指令被安全逻辑拒绝 */
                UART6_Print("[VOICE] alarm OFF DENIED (gas)\r\n");
            }
            break;

        case 8:  /* 停止：撤销所有语音强制，回到自动 */
            voice_alarm = 0;
            voice_fan = 0;
            voice_valve_off = 0;
            if (is_danger == 0) {
                window_target = 0;
                motor_running = 1;
            }
            UI_Toast("VOICE: STOP");
            UART6_Print("[VOICE] stop / release all\r\n");
            break;

        default:
            break;
    }
}
