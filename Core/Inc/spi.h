/**
 * @file    spi.h
 * @brief   LCD 用的 SPI2（给 bsp_ili9341_4line.c 提供 hspi2 句柄）
 *
 * 引脚：PI1=SCK  PI2=MISO  PI3=MOSI（AF5）
 *       PI0=D/C（bsp 里叫 LCD_NSS）、PE2=RST、PE5=BL 在 MspInit 里一起配好
 */
#ifndef __SPI_H
#define __SPI_H

#ifdef __cplusplus
extern "C" {
#endif

#include "main.h"

extern SPI_HandleTypeDef hspi2;

void MX_SPI2_Init(void);
void LCD_GPIO_Init(void);

#ifdef __cplusplus
}
#endif

#endif /* __SPI_H */
