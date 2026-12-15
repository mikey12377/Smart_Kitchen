/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "adc.h"
#include "i2c.h"
#include "tim.h"
#include "usart.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stdio.h>
#include <string.h>
#include "app_config.h"
#include "app_state.h"
#include "bsp.h"
#include "sensor.h"
#include "keys.h"
#include "selftest.h"
#include "voice.h"
#include "cloud.h"
#include "flash_log.h"
#include "settings.h"
#include "freertos_demo.h"
#include "spi.h"
#include "bsp_ili9341_4line.h"
#include "ft6336.h"
#include "lvgl_app.h"
#include "backlight.h"
#include "baseline.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

/* USER CODE BEGIN PV */
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
/* USER CODE BEGIN PFP */
void Beep(uint16_t ms);
void Beep_Blocking(uint16_t ms);
/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* ==================== 启动流程（顺序不能乱） ====================
   *  1. HAL_Init()            时基、中断优先级分组、Flash 接口
   *  2. SystemClock_Config()  8MHz 外部晶振 x PLL = 168MHz
   *  3. I2C1_BusRecovery()    把可能被从机拉住的 I2C1 总线释放掉（防御性操作）
   *  4. FlashLog_Init()       读回历史报警记录与统计
   *  5. MX_xxx_Init()         GPIO / TIM2 / ADC1 / USART1-3-6 / I2C1
   *  6. NVIC 优先级修正        USART1/3 改成 5，满足 FreeRTOS 的 ISR 约束
   *  7. 启动外设              蜂鸣器 PWM、WiFi 与语音的接收中断
   *  8. 上电按住 KEY2 则做硬件自检（风扇/继电器/蜂鸣器/电机）
   *  9. LCD + 触摸 + LVGL     放在调度器启动前，避免和任务抢 SPI/I2C
   * 10. Settings_Load()       读回校准过的气体基线（掉电保存）
   * 11. App_Start()           创建全部任务并启动调度器 —— 之后不再返回
   * ============================================================== */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */
  I2C1_BusRecovery();   /* 先把可能被从机拉住的总线释放掉，再做外设初始化 */

  /* 扫描 Flash 日志区：恢复累计报警次数和“最近一次报警”摘要。
     必须在任何任务/上报之前做，越早越好。 */
  FlashLog_Init();
  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_TIM2_Init();
  MX_ADC1_Init();
  MX_USART6_UART_Init();
  MX_USART3_UART_Init();
  MX_I2C1_Init();
  MX_USART1_UART_Init();
  /* USER CODE BEGIN 2 */
  /* FreeRTOS：任何调用 xxxFromISR() 的中断，其优先级必须 ≥
     configMAX_SYSCALL_INTERRUPT_PRIORITY（本工程 = 5）。
     CubeMX 在 USART1/3 的 MspInit 里生成的是 0，且重新生成会覆盖，
     所以放在 USER CODE 区里补一次（开机只执行一遍，代价可忽略）。 */
  HAL_NVIC_SetPriority(USART1_IRQn, 5, 0);
  HAL_NVIC_SetPriority(USART3_IRQn, 5, 0);

  HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_1);   /* 蜂鸣器 PWM */
  HAL_UART_Receive_IT(&huart3, (uint8_t *)&wifi_rx_byte, 1);
  /* 开启语音模块 (USART1) 的接收中断 */
  Voice_Rx_Arm();

  /* ---------- 启动自检：让板子“可见” ---------- */
  UART6_Print("\r\n=== Smart Kitchen boot ===\r\n");
  Boot_Blink(3, 120, 120);                    /* 3 次慢闪 = CPU 在跑、GPIO 已初始化 */


  /* 上电时按住 KEY2 -> 硬件自检：风扇 / 继电器 / 蜂鸣器 / 电机各动一次 */
  if (HAL_GPIO_ReadPin(KEY2_GPIO_Port, KEY2_Pin) == GPIO_PIN_RESET) {
      uint32_t t0;

      Hardware_Self_Test();

      /* 等手松开，避免松手那一瞬间被当成一次“校准”按键 */
      t0 = HAL_GetTick();
      while ((HAL_GPIO_ReadPin(KEY2_GPIO_Port, KEY2_Pin) == GPIO_PIN_RESET) &&
             (HAL_GetTick() - t0 < 5000U)) {
          HAL_Delay(10);
      }
      HAL_Delay(50);
  }
  /* USER CODE END 2 */

  /* ---------- LCD（ILI9341）+ 触摸（FT6336）+ LVGL ----------
     顺序不能乱：
       1) MX_SPI2_Init()      配好 SPI2 和 PI0(D/C)/PE2(RST)/PE5(BL)
       2) I2C2_GPIO_Init()    触摸的软件 I2C（PH4/PH5）
       3) FT6336_PE3_INTER()  触摸中断脚（PE3）
       4) LVGL_App_Init()     里面会 ILI9341_Init() + 建界面
     这段放在调度器启动前做，避免和任务抢 SPI/IO。 */
  MX_SPI2_Init();
  I2C2_GPIO_Init();
  FT6336_PE3_INTER();
  Settings_Load();      /* è¯»åä¸æ¬¡æ ¡åçæ°ä½åºçº¿ */
  /* 背光：必须在 MX_GPIO_Init() 之后调用，否则 PE5 会被改回普通输出。
     这里把 PE5 切成 TIM9_CH1 PWM，后续用 Backlight_Set 调亮度。 */
  Backlight_Init();
  /* 自适应基线：必须在 Settings_Load() 之后初始化，否则会把刚读回来的基线覆盖 */
  Baseline_Init();
  (void)LVGL_App_Init();

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  /* 从这里交给 FreeRTOS：
     freertos_demo.c 里创建 6 个任务（执行器/传感/按键/语音/云端/显示）并启动调度器。
     原来 while(1) 里的业务代码已经原样搬到各任务里，一行逻辑都没改。 */
  App_Start();

  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
    /* 正常不会执行到这里：只有堆不足导致调度器启动失败才会返回。
       慢闪 LED 提示，避免看起来像死机。 */
    HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
    HAL_Delay(200);
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 4;
  RCC_OscInitStruct.PLL.PLLN = 168;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 4;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
  {
    Error_Handler();
  }
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  Period elapsed callback in non blocking mode
  * @note   This function is called  when TIM7 interrupt took place, inside
  * HAL_TIM_IRQHandler(). It makes a direct call to HAL_IncTick() to increment
  * a global variable "uwTick" used as application time base.
  * @param  htim : TIM handle
  * @retval None
  */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
  /* USER CODE BEGIN Callback 0 */

  /* USER CODE END Callback 0 */
  if (htim->Instance == TIM7) {
    HAL_IncTick();
  }
  /* USER CODE BEGIN Callback 1 */

  /* USER CODE END Callback 1 */
}

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* 死机指示：闪三下、停一秒（区别于 HardFault 的常亮）。
      不依赖 SysTick，所以就算时钟没配好也能看见 */
  GPIO_InitTypeDef gpio = {0};
  volatile uint32_t i;
  uint8_t k;

  __HAL_RCC_GPIOC_CLK_ENABLE();
  gpio.Pin = LED_Pin;
  gpio.Mode = GPIO_MODE_OUTPUT_PP;
  gpio.Pull = GPIO_NOPULL;
  gpio.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LED_GPIO_Port, &gpio);

  for (;;)
  {
    for (k = 0; k < 3U; k++)
    {
      HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, GPIO_PIN_SET);
      for (i = 0; i < 300000U; i++) { }
      HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, GPIO_PIN_RESET);
      for (i = 0; i < 300000U; i++) { }
    }
    for (i = 0; i < 3000000U; i++) { }   /* 停一秒多 */
  }
  /* USER CODE END Error_Handler_Debug */
}

#ifdef  USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
