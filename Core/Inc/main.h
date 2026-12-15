/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.h
  * @brief          : Header for main.c file.
  *                   This file contains the common defines of the application.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/
#include "stm32f4xx_hal.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Exported types ------------------------------------------------------------*/
/* USER CODE BEGIN ET */

/* USER CODE END ET */

/* Exported constants --------------------------------------------------------*/
/* USER CODE BEGIN EC */

/* USER CODE END EC */

/* Exported macro ------------------------------------------------------------*/
/* USER CODE BEGIN EM */

/* USER CODE END EM */

/* Exported functions prototypes ---------------------------------------------*/
void Error_Handler(void);

/* USER CODE BEGIN EFP */

/* USER CODE END EFP */

/* Private defines -----------------------------------------------------------*/
#define IN2_Pin GPIO_PIN_5
#define IN2_GPIO_Port GPIOB
#define IN1_Pin GPIO_PIN_4
#define IN1_GPIO_Port GPIOB
#define DO_Pin GPIO_PIN_13
#define DO_GPIO_Port GPIOC
#define JD_Pin GPIO_PIN_9
#define JD_GPIO_Port GPIOC
#define KEY2_Pin GPIO_PIN_8
#define KEY2_GPIO_Port GPIOC
#define FAN_Pin GPIO_PIN_6
#define FAN_GPIO_Port GPIOC
#define AO_Pin GPIO_PIN_3
#define AO_GPIO_Port GPIOC
#define IN3_Pin GPIO_PIN_4
#define IN3_GPIO_Port GPIOA
#define LED_Pin GPIO_PIN_4
#define LED_GPIO_Port GPIOC
#define IN4_Pin GPIO_PIN_5
#define IN4_GPIO_Port GPIOA
#define KEY3_Pin GPIO_PIN_5
#define KEY3_GPIO_Port GPIOC
#define WIFI_TX_Pin GPIO_PIN_10
#define WIFI_TX_GPIO_Port GPIOB
#define WIFI_RX_Pin GPIO_PIN_11
#define WIFI_RX_GPIO_Port GPIOB

/* USER CODE BEGIN Private defines */

/* ---- LCD 控制引脚（bsp_ili9341_4line.c 用这几个宏） ----
 * 注意：这块屏的模块内部 CS 已经拉低，PI0 实际是 D/C（数据/命令选择），
 * 但 bsp 里沿用了 LCD_NSS 这个名字，别被名字误导。 */
#define LCD_NSS_Pin         GPIO_PIN_0
#define LCD_NSS_GPIO_Port   GPIOI
#define LCD_RST_Pin         GPIO_PIN_2
#define LCD_RST_GPIO_Port   GPIOE
#define LCD_BL_Pin          GPIO_PIN_5
#define LCD_BL_GPIO_Port    GPIOE

/* USER CODE END Private defines */

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */
