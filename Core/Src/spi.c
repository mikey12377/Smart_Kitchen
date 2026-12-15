/**
 * @file    spi.c
 * @brief   LCD 用的 SPI2 初始化 + LCD 控制引脚（D/C、RST、BL）初始化
 *
 * 为什么自己写而不是 CubeMX 生成：这块屏的 D/C（PI0）、RST（PE2）、BL（PE5）
 * 在 .ioc 里没有配置，交给 CubeMX 反而要改 .ioc 重新生成。这里独立出来，
 * 不影响 CubeMX 管的其它外设。
 */

#include "spi.h"

SPI_HandleTypeDef hspi2;

/**
  * @brief  LCD 的三个控制脚（必须在 SPI 之前配好）
  *         PI0 = D/C 区分“发的是命令还是数据”：低=命令，高=数据    PE2 = RST  复位屏幕   PE5 = BL  背光
  */
void LCD_GPIO_Init(void)
{
    GPIO_InitTypeDef gpio = {0};     //配置一个空的结构体   初始化

    // __HAL_RCC_GPIOC_CLK_ENABLE();   
    __HAL_RCC_GPIOI_CLK_ENABLE();   /* 打开GPIO的时钟  任何外设使用之前必须先打开时钟 */
    __HAL_RCC_GPIOE_CLK_ENABLE();

    /* PI0 : D/C ，默认拉低 = 命令 */
    HAL_GPIO_WritePin(GPIOI, GPIO_PIN_0, GPIO_PIN_RESET);
    gpio.Pin   = GPIO_PIN_0;           //配置引脚PI0
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;  //推挽输出
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;  //反转速度最快
    HAL_GPIO_Init(GPIOI, &gpio);

    /* PE2 : RST ，PE5 : BL ，默认都低（背光先关） */
    HAL_GPIO_WritePin(GPIOE, GPIO_PIN_2 | GPIO_PIN_5, GPIO_PIN_RESET);
    gpio.Pin   = GPIO_PIN_2 | GPIO_PIN_5;
    gpio.Mode  = GPIO_MODE_OUTPUT_PP;
    gpio.Pull  = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOE, &gpio);
}

/**
  * @brief  SPI2 初始化：主机、8bit、模式0、21MHz
  */
void MX_SPI2_Init(void)
{
    hspi2.Instance               = SPI2;                                             //配置用的哪一个外设有123，这个项目用2
    hspi2.Init.Mode              = SPI_MODE_MASTER;                                  //主机模式：由 STM32 产生时钟、主动发起通信。屏幕是从机，只会被动应答。
    hspi2.Init.Direction         = SPI_DIRECTION_2LINES;                             //双线模式：MOSI 和 MISO 都启用（发送和接收分开）。
    hspi2.Init.DataSize          = SPI_DATASIZE_8BIT;                                //每次只输出一个字节  本来是16位传输，用8位是为了避免大小端问题
    hspi2.Init.CLKPolarity       = SPI_POLARITY_LOW;                                 //空闲时为低电平       模式0  CPOL=0;CPHA=0 ILI9341 数据手册里明确写了它支持 SPI 模式 0 和模式 3
    hspi2.Init.CLKPhase          = SPI_PHASE_1EDGE;                                  //第一个边沿为上升沿采样
    hspi2.Init.NSS               = SPI_NSS_SOFT;
    hspi2.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_2;   /* 42MHz/2 = 21MHz */  //分频系数为2，时钟频率是spi2总线的一半
    hspi2.Init.FirstBit          = SPI_FIRSTBIT_MSB;                                 //高位先行
    hspi2.Init.TIMode            = SPI_TIMODE_DISABLE;                               //不用 TI 那种特殊时序（那是给某些特定芯片的，我们不用）。
    hspi2.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;
    hspi2.Init.CRCPolynomial     = 10;                                               //不用硬件 CRC 校验
    if (HAL_SPI_Init(&hspi2) != HAL_OK) {                                            //写进寄存器 检查返回值
        Error_Handler();
    }
}

/**
  * @brief  SPI2 的引脚复用配置（HAL_SPI_Init 会自动回调这里）  //把HAL拆成两个函数目的是让代码可移植
  */
void HAL_SPI_MspInit(SPI_HandleTypeDef *hspi)
{
    GPIO_InitTypeDef gpio = {0};

    if (hspi->Instance == SPI2) {     //判断是哪个 SPI。因为整个工程可能有好几个 SPI，这个函数是给所有 SPI 共用的。
        __HAL_RCC_GPIOI_CLK_ENABLE();  //开启GPIO时钟
        __HAL_RCC_SPI2_CLK_ENABLE();   //开启SPI2外设时钟

        /* PI1/PI2/PI3 : SCK/MISO/MOSI，AF5 */
        gpio.Pin       = GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3;
        gpio.Mode      = GPIO_MODE_AF_PP;    //复用功能
        gpio.Pull      = GPIO_NOPULL;
        gpio.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
        gpio.Alternate = GPIO_AF5_SPI2;      //复用给SPI2
        HAL_GPIO_Init(GPIOI, &gpio);

        /* 控制脚一起配好，省得调用方忘了 */
        LCD_GPIO_Init();
    }
}

void HAL_SPI_MspDeInit(SPI_HandleTypeDef *hspi)
{
    if (hspi->Instance == SPI2) {
        __HAL_RCC_SPI2_CLK_DISABLE();                                       //关时钟
        HAL_GPIO_DeInit(GPIOI, GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3);       //恢复默认引脚
    }
}
