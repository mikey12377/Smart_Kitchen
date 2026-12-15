/**
  * @file    bsp.h
  * @brief   板级支持接口
  */
#ifndef __BSP_H__
#define __BSP_H__

#include <stdint.h>

/* 调试串口（USART6，PG14，115200） */
void UART6_Print(const char *str);
void UART6_PrintHex(uint8_t v);

/* 语音模块串口（USART1）发送：内部带互斥量，任意任务可调用 */
void UART1_Send(const uint8_t *buf, uint16_t len);

/* 任务里的延时：调度器运行中走 vTaskDelay（会让出 CPU），否则走 HAL_Delay */
void BSP_Delay(uint32_t ms);

/* 创建串口互斥量，必须在 vTaskStartScheduler() 之前调用一次 */
void BSP_Rtos_Init(void);

/* 开机闪灯 */
void Boot_Blink(uint8_t times, uint16_t on_ms, uint16_t off_ms);

/* I2C 总线自救（SSD1306 把 SDA 拉低时用来解锁） */
void I2C1_BusRecovery(void);
uint8_t I2C1_FindDevices(void);

/* 蜂鸣器 */
void Beep(uint16_t ms);          /* 非阻塞：到点由 Buzzer_Task 关闭 */
void Beep_Blocking(uint16_t ms); /* 阻塞版，自检/复位时用 */

/* ESP8266 接收缓冲 */
void ESP8266_Clear(void);
uint8_t ESP8266_SendCmd(const char *cmd, const char *res);

/* 当前 UTC 秒数（SNTP 基准 + 上电秒数推算），返回 0 表示还没同步过时间 */
uint32_t BSP_UnixNow(void);

/* 把 UTC 秒格式化为本地时间字符串 "YYYY-MM-DD HH:MM:SS"（UTC+8）；0 输出 "Unknown" */
void BSP_FormatTime(uint32_t utc_sec, char *buf, uint16_t len);

#endif /* __BSP_H__ */
