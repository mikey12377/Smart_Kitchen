/**
  * @file    bsp.c
  * @brief   板级支持包：调试串口、LED、蜂鸣器、I2C 抢救、ESP8266 收发缓冲
  *
  * 这个文件里的东西都是"被很多模块共用"的底层工具，业务逻辑不要写在这里。
  * 几个常用接口：
  *   UART6_Print()       所有调试打印都走它（带互斥量，任务间安全）
  *   Beep()/Beep_Blocking()  蜂鸣器，前者非阻塞、后者给初始化阶段用
  *   ESP8266_SendCmd()   发 AT 指令并等待回应，WiFi 模块的收发都靠它
  */
#include "main.h"
#include "i2c.h"
#include "tim.h"
#include "usart.h"
#include "gpio.h"
#include "app_config.h"
#include "app_state.h"
#include "bsp.h"
#include "voice.h"
#include <stdio.h>
#include <string.h>

/* FreeRTOS：串口是多个任务共用的资源，必须串行化 */
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

/* 串口互斥量：调度器启动前为 NULL，此时直接发送（开机阶段只有一个执行流） */
static SemaphoreHandle_t uart6_mtx = NULL;   /* USART6 调试打印 */
static SemaphoreHandle_t uart1_mtx = NULL;   /* USART1 语音模块 */

/* 由 App_Start() 在 vTaskStartScheduler() 之前调用 */
void BSP_Rtos_Init(void)
{
    uart6_mtx = xSemaphoreCreateMutex();
    uart1_mtx = xSemaphoreCreateMutex();
    configASSERT(uart6_mtx != NULL);
    configASSERT(uart1_mtx != NULL);
}

/* 抢占调度器启动前不要碰 xSemaphoreTake——那会走进未初始化的内核 */
static uint8_t BSP_SchedulerRunning(void)
{
    return (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) ? 1U : 0U;
}

/* 往调试串口（USART6）打印字符串。内部带互斥量，多个任务同时调用不会串行输出。 */
void UART6_Print(const char *str)
{
    uint8_t locked = 0;

    if ((uart6_mtx != NULL) && (BSP_SchedulerRunning() != 0)) {
        locked = (xSemaphoreTake(uart6_mtx, pdMS_TO_TICKS(100)) == pdTRUE) ? 1U : 0U;
    }

    /* 兜底：如果上一次发送被打断导致句柄卡在 BUSY，强行恢复到就绪，
       否则后面所有日志都会静默丢失 */
    if (huart6.gState != HAL_UART_STATE_READY) {
        huart6.gState = HAL_UART_STATE_READY;
    }
    HAL_UART_Transmit(&huart6, (uint8_t *)str, (uint16_t)strlen(str), 100);

    if (locked != 0) {
        (void)xSemaphoreGive(uart6_mtx);
    }
}

/* 语音模块串口发送：气体任务（发 'A'/'B'）和语音任务都会用，必须串行 */
void UART1_Send(const uint8_t *buf, uint16_t len)
{
    uint8_t locked = 0;

    if ((uart1_mtx != NULL) && (BSP_SchedulerRunning() != 0)) {
        locked = (xSemaphoreTake(uart1_mtx, pdMS_TO_TICKS(50)) == pdTRUE) ? 1U : 0U;
    }
    (void)HAL_UART_Transmit(&huart1, (uint8_t *)buf, len, 100);
    if (locked != 0) {
        (void)xSemaphoreGive(uart1_mtx);
    }
}

/* 任务里的延时：让出 CPU；调度器还没起来时退回 HAL_Delay */
void BSP_Delay(uint32_t ms)
{
    if (BSP_SchedulerRunning() != 0) {
        vTaskDelay(pdMS_TO_TICKS(ms));
    } else {
        HAL_Delay(ms);
    }
}

/* 当前 UTC 秒数：用 SNTP 同步到的基准 + 上电后的秒数增量推算。
   板子没有 RTC 电池，所以每次上电都要等联网重新同步一次。 */
uint32_t BSP_UnixNow(void)
{
    uint32_t up;

    if (cloud_unix == 0U) {
        return 0;                       /* 还没同步过，时间不可信 */
    }

    up = HAL_GetTick() / 1000U;
    return cloud_unix + (up - cloud_unix_uptime);
}

/* 是否闰年 */
static uint8_t BSP_IsLeap(uint32_t y)
{
    return ((y % 4U == 0U) && (y % 100U != 0U)) || (y % 400U == 0U);
}

/* 把 UTC 秒格式化为本地时间字符串（UTC+8）。
   注意：板子没有 RTC 电池，上电后需等 SNTP 对时成功；未对时返回 0 -> 输出 "Unknown" */
void BSP_FormatTime(uint32_t utc_sec, char *buf, uint16_t len)
{
    static const uint8_t mdays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    uint32_t secs, days, y, m, dim;
    uint16_t hh, mm, ss;

    if (buf == NULL || len == 0U) return;
    if (utc_sec == 0U) {
        (void)snprintf(buf, len, "Unknown");
        return;
    }

    secs = utc_sec + 8U * 3600U;          /* 东八区 */
    days = secs / 86400U;
    secs = secs % 86400U;
    hh = (uint16_t)(secs / 3600U);
    mm = (uint16_t)((secs % 3600U) / 60U);
    ss = (uint16_t)(secs % 60U);

    y = 1970U;
    for (;;) {
        uint32_t diy = BSP_IsLeap(y) ? 366U : 365U;
        if (days < diy) break;
        days -= diy;
        y++;
    }
    m = 1U;
    for (;;) {
        dim = (uint32_t)mdays[m - 1U];
        if ((m == 2U) && (BSP_IsLeap(y) != 0U)) dim = 29U;
        if (days < dim) break;
        days -= dim;
        m++;
    }
    (void)snprintf(buf, len, "%04lu-%02lu-%02lu %02u:%02u:%02u",
                   (unsigned long)y, (unsigned long)m, (unsigned long)(days + 1U),
                   (unsigned)hh, (unsigned)mm, (unsigned)ss);
}

/* 开机闪灯：亮灭交替 n 次。用来肉眼确认"程序真的在跑"，不依赖屏幕。 */
void Boot_Blink(uint8_t times, uint16_t on_ms, uint16_t off_ms)
{
    while (times != 0) {
        times--;
        HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, GPIO_PIN_SET);
        HAL_Delay(on_ms);
        HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, GPIO_PIN_RESET);
        HAL_Delay(off_ms);
    }
}

/* 以十六进制形式打印一段字节，调试 ESP8266 的 AT 回包时用。 */
void UART6_PrintHex(uint8_t v)
{
    static const char hx[] = "0123456789ABCDEF";
    char s[3];

    s[0] = hx[(v >> 4) & 0x0F];
    s[1] = hx[v & 0x0F];
    s[2] = '\0';
    UART6_Print(s);
}

/* I2C 总线被从机拉死时的抢救：手动打 9 个时钟脉冲，让从机把数据线放开。
   （OLED 已从工程移除，本函数保留备用，目前没有被调用） */
void I2C1_BusRecovery(void)
{
    GPIO_InitTypeDef g = {0};
    uint8_t i;

    __HAL_RCC_GPIOB_CLK_ENABLE();

    g.Pin = GPIO_PIN_6 | GPIO_PIN_7;   /* PB6=SCL, PB7=SDA */
    g.Mode = GPIO_MODE_OUTPUT_OD;
    g.Pull = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOB, &g);

    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_7, GPIO_PIN_SET);   /* 先释放 SDA */
    for (i = 0; i < 9; i++) {
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_RESET);
        HAL_Delay(1);
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_SET);
        HAL_Delay(1);
    }
    /* 补一个 STOP：SCL 为低时把 SDA 由低拉高 */
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_RESET);
    HAL_Delay(1);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_7, GPIO_PIN_RESET);
    HAL_Delay(1);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_SET);
    HAL_Delay(1);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_7, GPIO_PIN_SET);
    HAL_Delay(1);
}

/* 扫描 I2C1 上 0x08~0x77 的所有地址，返回有应答的从机数量（调试用，目前没被调用）。 */
uint8_t I2C1_FindDevices(void)
{
    uint8_t addr;
    uint8_t n = 0;

    for (addr = 0x08; addr < 0x78; addr++) {
        if (HAL_I2C_IsDeviceReady(&hi2c1, (uint16_t)(addr << 1), 1, 5) == HAL_OK) {
            n++;
            UART6_Print("  found 7bit addr 0x");
            UART6_PrintHex(addr);
            UART6_Print("\r\n");
        }
    }
    return n;
}

/* 请求"响一声"提示音。只记录结束时刻，真正的输出由 Buzzer_Task 完成，所以不会阻塞调用者。 */
void Beep(uint16_t ms)
{
    if (alarm_out != 0) return;   /* 报警期间蜂鸣器归报警节奏 */

    __HAL_TIM_SET_AUTORELOAD(&htim2, 500 - 1);   /* 1 MHz / 500 = 2 kHz */
    htim2.Instance->EGR = TIM_EGR_UG;
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, BUZZ_CCR(499));
    /* beep_until 是 4 字节对齐的单一字写入，Cortex-M4 上单条 STR 就是原子的，
       不会出现"改了一半"的值；Buzzer_Task 那边最多把这次提示音提前结束，
       属于可接受的时序抖动，因此这里不需要临界区。 */
    beep_until = HAL_GetTick() + ms;
    if (beep_until == 0) beep_until = 1;
}

/* 阻塞式响一声。给"调度器还没启动"的初始化阶段用（那时任务还没跑起来）。 */
void Beep_Blocking(uint16_t ms)
{
    __HAL_TIM_SET_AUTORELOAD(&htim2, 500 - 1);
    htim2.Instance->EGR = TIM_EGR_UG;
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, BUZZ_CCR(499));
    HAL_Delay(ms);
    __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, 0);
    HAL_Delay(60);
}

/* 清空 ESP8266 的接收缓冲区（发送新指令前先清，避免读到上一条的残留）。 */
void ESP8266_Clear(void)
{
    memset(esp8266_buf, 0, sizeof(esp8266_buf));
    esp8266_cnt = 0;
}

/* 发一条 AT 指令并等待模块回应，超时自动重发。返回 1 表示已发出、还在等回应。 */
uint8_t ESP8266_SendCmd(const char *cmd, const char *res)
{
    if (strstr((const char *)esp8266_buf, res) != NULL) {
        ESP8266_Clear();
        wifi_retry = 0;
        return 0;
    }

    if ((wifi_send_time == 0) || (HAL_GetTick() - wifi_send_time > WIFI_RETRY_MS)) {
        ESP8266_Clear();
        HAL_UART_Transmit(&huart3, (uint8_t *)cmd, (uint16_t)strlen(cmd), 100);
        wifi_send_time = HAL_GetTick();
        wifi_retry++;
        if ((wifi_retry % WIFI_RETRY_LOG) == 0) {
            UART6_Print("WiFi: no response, retrying...\r\n");
        }
    }
    return 1;
}

/* 串口接收完成回调。USART3 收 WiFi 数据，USART1 收语音命令（中断里只存字节，解析交给任务）。 */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART3) {
        if (esp8266_cnt < (sizeof(esp8266_buf) - 1)) {
            esp8266_buf[esp8266_cnt++] = wifi_rx_byte;
            esp8266_buf[esp8266_cnt] = '\0';
        } else {
            ESP8266_Clear();
        }
        wifi_rx_tick = HAL_GetTick();
        HAL_UART_Receive_IT(&huart3, (uint8_t *)&wifi_rx_byte, 1);
    }
    /* 语音模块串口接收回调 (USART1)：中断里只保存命令，解析交给 Voice_Task */
    if (huart->Instance == USART1) {
        uint8_t c = voice_rx_byte;
        uint8_t cmd = 0;

        voice_rx_total++;
        if ((c != '\r') && (c != '\n')) {
            voice_last_rx = c;      /* 只记非换行字节，屏幕上才看得到真正的命令 */
            voice_hist[2] = voice_hist[1];
            voice_hist[1] = voice_hist[0];
            voice_hist[0] = c;
        }

        /* 兼容三种写法：
           ASCII '1'~'7'  |  原始数值 1~7  |  备用字母 'E'~'K'
           E=开窗 F=关窗 G=风扇开 H=风扇关 I=关燃气 J=警报开 K=警报解除
           注意：'8'/'9' 不映射（ID=8 是"查询空气"，走 'Q'） */
        if ((c >= '1') && (c <= '7')) {
            cmd = (uint8_t)(c - '0');
        } else if ((c >= 1) && (c <= 7)) {
            cmd = c;
        } else if ((c >= 'E') && (c <= 'K')) {
            cmd = (uint8_t)(c - 'E' + 1U);
        } else if ((c >= 'e') && (c <= 'k')) {   /* 兼容小写 */
            cmd = (uint8_t)(c - 'e' + 1U);
        } else if ((c == 'Q') || (c == 'q')) {
            voice_query = 1;        /* 查询当前空气状态 */
        }

        if (cmd != 0) {
            voice_cmd = cmd;
        }
        Voice_Rx_Arm();
    }
}

/* 串口出错回调（溢出/噪声/帧错误）。必须重新挂一次接收，否则这个串口从此收不到数据。 */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART3) {
        __HAL_UART_CLEAR_OREFLAG(huart);
        ESP8266_Clear();
        HAL_UART_Receive_IT(&huart3, (uint8_t *)&wifi_rx_byte, 1);
    }
    if (huart->Instance == USART1) {   /* 语音口溢出也要重新挂中断，否则语音会失联 */
        __HAL_UART_CLEAR_OREFLAG(huart);
        Voice_Rx_Arm();
    }
}
