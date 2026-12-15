

#include "main.h"
#include "ft6336.h"

/* ---- delay in microseconds: DWT cycle counter (more accurate than a busy loop) ---- */
static void delay_us(uint32_t us)
{
    static uint8_t inited = 0;
    uint32_t start, ticks;

    if (inited == 0U) {
        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
        DWT->CYCCNT = 0;
        DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
        inited = 1U;
    }
    start = DWT->CYCCNT;
    ticks = us * (SystemCoreClock / 1000000U);
    while ((DWT->CYCCNT - start) < ticks) { }
}

//引脚设计
/*
PI0 : 片选 - 没使用 ； //寄存器 THIS; 
PI3 : 输出 
PI2 : 输入  
PI1 : 时钟

LCD_RST : PE2 ; //复位  
INT-TP : PE3 ;  //触摸屏控制芯片的 中断引脚  - 做成外部中断？
//E组3号引脚做成外部中断 ; 

I2C_SCL: PH4 ;  //触摸 i2c 
I2C_SDA: PH5 ;  //触摸 i2c 
LCD_BL:	 PE5 ;    //背光   
LCD_TE:	 PE1 ;    //用于防止屏幕撕裂的信号线
*/ 
volatile uint32_t ft6336_on_touch_count = 0;
/**
  * @brief  I2C2 底层硬件初始化（替代 HAL 库的 MspInit）
  * @note   标准库没有 Msp 回调，需在主初始化中主动调用此函数
  */
void I2C2_GPIO_Init(void)
{
	//PH4 SCL   
	//PH5 SDA   
	__HAL_RCC_GPIOH_CLK_ENABLE();
	//GPIO接口
	GPIO_InitTypeDef iicstruct;
	iicstruct.Pin = GPIO_PIN_4 |GPIO_PIN_5; 
	iicstruct.Mode = GPIO_MODE_OUTPUT_OD;
	iicstruct.Speed = GPIO_SPEED_FREQ_HIGH;
	iicstruct.Pull = GPIO_NOPULL;
	HAL_GPIO_Init(GPIOH,&iicstruct);
	
}  

//2 起始信号
//模拟电平 ； 
//6 - 4 
//7 - 5 
void iic2_start(void) 
{
	//双高 - 空闲电平 ； 
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4 | GPIO_PIN_5, GPIO_PIN_SET);
	delay_us(2);
	//数据线 跳变  向下 
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_5, GPIO_PIN_RESET); 
	delay_us(2);
	//时钟线为低电平 - 数据线无效信号 防止被误读
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_RESET); 
}

//3 终止信号
void iic2_stop()
{
	//双低电平
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_5, GPIO_PIN_RESET);
	delay_us(2);
	
	//时钟线高电平
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_SET);
	delay_us(2);
	//数据线拉高
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_5, GPIO_PIN_SET);
	delay_us(2);
	//离开的时候  双高 
}

//4发送字节函数
//设备地址 是 8位 一个字节 
//设备指令 是 8位 一个字节  
//靠时序阶段区分
void iic2_send_byte_data(unsigned char data)
{
	char i = 0 ; 
	for(i = 0 ; i < 8 ; i++)
	{
		//时钟线配合 
		//时钟线电平
		HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_RESET);
		delay_us(1);
		//循环发送
		//先传送高位 
		if((data >> (7 - i ))& 0x01)
			HAL_GPIO_WritePin(GPIOH, GPIO_PIN_5, GPIO_PIN_SET);
		else
			HAL_GPIO_WritePin(GPIOH, GPIO_PIN_5, GPIO_PIN_RESET);
		HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_SET);
		delay_us(4);  //
	}	
	//函数结束的时候 - 时钟线低电平
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_RESET);
	delay_us(1);
}
//5获取ACK信号
//获取到了 ACK返回 0 
//没获取到 返回 1 
unsigned char iic2_get_ack()
{
	//前提条件
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_RESET);
	delay_us(2);
	
	//输入模式 没更改 直接读数据 
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_5, GPIO_PIN_SET);
	delay_us(1);
	
	//时钟线稳定在高电平的时候读数据
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_SET);
	delay_us(2);
	if(HAL_GPIO_ReadPin(GPIOH, GPIO_PIN_5))
		return NACK;
	else
	{
	    delay_us(1);
		HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_RESET);
		return ACK;
	}
}
//6 读一个字节数据
//在高电平期间读数据
//时钟线是主控 控制 
unsigned char iic2_get_byte_data(void)
{
	unsigned char dat = 0 ; 
	char i = 0 ; 
	
	//1时钟线为低电平，数据线可以变化
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_RESET);
	delay_us(1);
	
	//2.数据线拉高，这个，再把时钟线拉低，然后读数据
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_5, GPIO_PIN_SET);
	delay_us(1);
	for(i = 0; i < 8 ;i++)
	{
		dat = dat<<1;
		//高位数据 
		HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_SET);
		delay_us(1);
		if(HAL_GPIO_ReadPin(GPIOH, GPIO_PIN_5))
			dat |= 0x01; //添加关键位置 
		else
			dat &= 0xfe;  //1111 1110 
		
		delay_us(1);
		HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_RESET);
		delay_us(4);
		//读到第八位的时候 读完了 还要左移
	}
	return dat;
}
//7 发送应答信号
void iic2_send_ack(unsigned char ack)
{
	//时钟的控制 
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_RESET);
	delay_us(1);
	//低电平 
	if (ack == NACK)
		HAL_GPIO_WritePin(GPIOH, GPIO_PIN_5, GPIO_PIN_SET);
	else
		HAL_GPIO_WritePin(GPIOH, GPIO_PIN_5, GPIO_PIN_RESET);
	
	//拉高 
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_SET);
	delay_us(2);
	//离开函数的时候
	//时钟的控制 
	HAL_GPIO_WritePin(GPIOH, GPIO_PIN_4, GPIO_PIN_RESET);
	delay_us(1);
}



//PE3 : 外部中断
void FT6336_PE3_INTER(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_GPIOE_CLK_ENABLE();

    g.Pin   = GPIO_PIN_3;
    g.Mode  = GPIO_MODE_IT_FALLING;     /* HAL 里配成中断模式会自动处理 SYSCFG */
    g.Pull  = GPIO_PULLUP;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOE, &g);

    /* 优先级必须 >= 5（configMAX_SYSCALL_INTERRUPT_PRIORITY），否则中断里调
       FreeRTOS API 会触发断言 */
    HAL_NVIC_SetPriority(EXTI3_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(EXTI3_IRQn);
}
//中断响应函数 
void EXTI3_IRQHandler(void)
{
    if (HAL_GPIO_ReadPin(GPIOE, GPIO_PIN_3) == GPIO_PIN_RESET) {
        FT6336_irq_fuc();
    }
    __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_3);
}
//iic 底层代码 替换 7个函数
//IIC底层代码驱动 7个函数 ； 


//设备层 
/*
**********************************************************************
* @fun     :FT6336_readByte 
* @brief   :读取从机数据
* @param   :addr:寄存器地址
* @return  :data:返回的数据 1 
**********************************************************************
*/
/** 1 
  * @brief  从 FT6336 的指定寄存器读取 1 个字节
  * @param  addr: 寄存器地址（8位）
  * @retval 读取到的数据
  */
uint8_t FT6336_readByte(uint8_t addr)
{
	uint8_t readbuf;
	//1 起始信号
	iic2_start();
	//2 设备地址 写
	iic2_send_byte_data(FT6336_ADDR_WRITE);
	//3 ack
	if(iic2_get_ack()) 			//如果没有应答，直接退出，没有应答返回1，有应答返回0.
	{
		iic2_stop();
		return 1 ;
	}
	//4 寄存器地址
	iic2_send_byte_data(addr);
	//5 ack
	if(iic2_get_ack()) 			//如果没有应答，直接退出，没有应答返回1，有应答返回0.
	{
		iic2_stop();
		return 1 ;
	}
	//6 重新开始
	iic2_start();
	//7 设备地址 读
	iic2_send_byte_data(FT6336_ADDR_READ);
	//8 ACK
	if(iic2_get_ack()) 			//如果没有应答，直接退出，没有应答返回1，有应答返回0.
	{
		iic2_stop();
		return 1 ;
	}
	//9 读数据 
	readbuf = iic2_get_byte_data();
	//10 发送NACK
	iic2_send_ack(NACK);
	//11 STOP 
	iic2_stop();
	return readbuf;
}
/** 2 
  * @brief  向FT6336的指定寄存器写入1字节数据（正确实现）
  * @param  addr: 寄存器地址
  * @param  data: 要写入的数据
  */
void FT6336_writeByte(uint8_t addr, uint8_t data)
{
    iic2_start();
	iic2_send_byte_data(FT6336_ADDR_WRITE);
	if(iic2_get_ack()) 			//如果没有应答，直接退出，没有应答返回1，有应答返回0.
	{
		iic2_stop();
		return ;
	}
	iic2_send_byte_data(addr);
	if(iic2_get_ack()) 			//如果没有应答，直接退出，没有应答返回1，有应答返回0.
	{
		iic2_stop();
		return ;
	}
	iic2_send_byte_data(data);
	if(iic2_get_ack()) 			//如果没有应答，直接退出，没有应答返回1，有应答返回0.
	{
		iic2_stop();
		return ;
	}
	iic2_stop();
	return ;
}

//


//event_notify_cb touch_notify;
FT6336_TouchPointType tp;
/* 3 
**********************************************************************
* @fun     :FT6336_irq_fuc 
* @brief   :中断函数调用，生产按压事件
* @param   :None
* @return  :None 
**********************************************************************
*/
void FT6336_irq_fuc(void)
{
    ft6336_on_touch_count = 1;
}

/*
**********************************************************************
* @fun     :FT6336_scan_task 
* @brief   :触摸事件，扫描触摸点
* @param   :None
* @return  :None  4 
**********************************************************************
*/
void FT6336_scan_task(void)
{
    if (ft6336_on_touch_count)
    {
        tp = FT6336_scan();          /* read once, result in global tp */
        ft6336_on_touch_count = 0;
    }
}
/*
**********************************************************************
* @fun     :FT6336_init 
* @brief   :FT6336初始化函数
* @param   :None
* @return  :None 5 
**********************************************************************
*/
void FT6336_init(void)
{
   HAL_GPIO_WritePin(GPIOE, GPIO_PIN_1, GPIO_PIN_RESET);  
   HAL_Delay(10);
   HAL_GPIO_WritePin(GPIOE, GPIO_PIN_1, GPIO_PIN_SET);
   HAL_Delay(100);
}

/*
**********************************************************************
* @fun     :FT6336状态读取函数 6 
**********************************************************************
*/
uint8_t FT6336_read_device_mode(void)
{
    return (FT6336_readByte(FT6336_ADDR_DEVICE_MODE) & 0x70) >> 4;
}
// 7 
void FT6336_write_device_mode(DEVICE_MODE_Enum mode)
{
    FT6336_writeByte(FT6336_ADDR_DEVICE_MODE, (mode & 0x07) << 4);
}
//8
uint8_t FT6336_read_gesture_id(void)
{
    return FT6336_readByte(FT6336_ADDR_GESTURE_ID);
}
//9  读状态数值 ； 
uint8_t FT6336_read_td_status(void)
{
    return FT6336_readByte(FT6336_ADDR_TD_STATUS);
}
//10
uint8_t FT6336_read_touch_number(void)
{
    return FT6336_readByte(FT6336_ADDR_TD_STATUS) & 0x0F;
}

/*
**********************************************************************
* @fun     :FT6336_read_touch1_x 
* @brief   :读取touch1的数据
* @param   :None
* @return  :None 
**********************************************************************
*/
uint16_t FT6336_read_touch1_x(void)
{
    uint8_t read_buf[2];
    read_buf[0] = FT6336_readByte(FT6336_ADDR_TOUCH1_X);
    read_buf[1] = FT6336_readByte(FT6336_ADDR_TOUCH1_X + 1);
    return ((read_buf[0] & 0x0f) << 8) | read_buf[1];
}

// 读角度数值 ； 
uint16_t FT6336_read_touch1_y(void)
{
    uint8_t read_buf[2];
    read_buf[0] = FT6336_readByte(FT6336_ADDR_TOUCH1_Y);
    read_buf[1] = FT6336_readByte(FT6336_ADDR_TOUCH1_Y + 1);
    return ((read_buf[0] & 0x0f) << 8) | read_buf[1];
}
//
uint8_t FT6336_read_touch1_event(void)
{
    return FT6336_readByte(FT6336_ADDR_TOUCH1_EVENT) >> 6;
}
//
uint8_t FT6336_read_touch1_id(void)
{
    return FT6336_readByte(FT6336_ADDR_TOUCH1_ID) >> 4;
}
//
uint8_t FT6336_read_touch1_weight(void)
{
    return FT6336_readByte(FT6336_ADDR_TOUCH1_WEIGHT);
}
//
uint8_t FT6336_read_touch1_misc(void)
{
    return FT6336_readByte(FT6336_ADDR_TOUCH1_MISC) >> 4;
}


/*
**********************************************************************
* @fun     :FT6336_read_touch2_x 
* @brief   :读取touch2的数据
* @param   :None
* @return  :None 
**********************************************************************
*/
uint16_t FT6336_read_touch2_x(void)
{
    uint8_t read_buf[2];
    read_buf[0] = FT6336_readByte(FT6336_ADDR_TOUCH2_X);
    read_buf[1] = FT6336_readByte(FT6336_ADDR_TOUCH2_X + 1);
    return ((read_buf[0] & 0x0f) << 8) | read_buf[1];
}
//
uint16_t FT6336_read_touch2_y(void)
{
    uint8_t read_buf[2];
    read_buf[0] = FT6336_readByte(FT6336_ADDR_TOUCH2_Y);
    read_buf[1] = FT6336_readByte(FT6336_ADDR_TOUCH2_Y + 1);
    return ((read_buf[0] & 0x0f) << 8) | read_buf[1];
}
//
uint8_t FT6336_read_touch2_event(void)
{
    return FT6336_readByte(FT6336_ADDR_TOUCH2_EVENT) >> 6;
}
//
uint8_t FT6336_read_touch2_id(void)
{
    return FT6336_readByte(FT6336_ADDR_TOUCH2_ID) >> 4;
}
//
uint8_t FT6336_read_touch2_weight(void)
{
    return FT6336_readByte(FT6336_ADDR_TOUCH2_WEIGHT);
}
//
uint8_t FT6336_read_touch2_misc(void)
{
    return FT6336_readByte(FT6336_ADDR_TOUCH2_MISC) >> 4;
}

/*
**********************************************************************
* @fun     :Mode Parameter Register
**********************************************************************
*/
uint8_t FT6336_read_touch_threshold(void)
{
    return FT6336_readByte(FT6336_ADDR_THRESHOLD);
}
//
uint8_t FT6336_read_filter_coefficient(void)
{
    return FT6336_readByte(FT6336_ADDR_FILTER_COE);
}
//
uint8_t FT6336_read_ctrl_mode(void)
{
    return FT6336_readByte(FT6336_ADDR_CTRL);
}
//
void FT6336_write_ctrl_mode(CTRL_MODE_Enum mode)
{
    FT6336_writeByte(FT6336_ADDR_CTRL, mode);
}
//
uint8_t FT6336_read_time_period_enter_monitor(void)
{
    return FT6336_readByte(FT6336_ADDR_TIME_ENTER_MONITOR);
}
//
uint8_t FT6336_read_active_rate(void)
{
    return FT6336_readByte(FT6336_ADDR_ACTIVE_MODE_RATE);
}
//
uint8_t FT6336_read_monitor_rate(void)
{
    return FT6336_readByte(FT6336_ADDR_MONITOR_MODE_RATE);
}

/*
**********************************************************************
* @fun     :Gesture Parameters
**********************************************************************
*/
uint8_t FT6336_read_radian_value(void)
{
    return FT6336_readByte(FT6336_ADDR_RADIAN_VALUE);
}
//
void FT6336_write_radian_value(uint8_t val)
{
    FT6336_writeByte(FT6336_ADDR_RADIAN_VALUE, val);
}
//
uint8_t FT6336_read_offset_left_right(void)
{
    return FT6336_readByte(FT6336_ADDR_OFFSET_LEFT_RIGHT);
}
//
void FT6336_write_offset_left_right(uint8_t val)
{
    FT6336_writeByte(FT6336_ADDR_OFFSET_LEFT_RIGHT, val);
}
//
uint8_t FT6336_read_offset_up_down(void)
{
    return FT6336_readByte(FT6336_ADDR_OFFSET_UP_DOWN);
}
//
void FT6336_write_offset_up_down(uint8_t val)
{
    FT6336_writeByte(FT6336_ADDR_OFFSET_UP_DOWN, val);
}
//
uint8_t FT6336_read_distance_left_right(void)
{
    return FT6336_readByte(FT6336_ADDR_DISTANCE_LEFT_RIGHT);
}
//
void FT6336_write_distance_left_right(uint8_t val)
{
    FT6336_writeByte(FT6336_ADDR_DISTANCE_LEFT_RIGHT, val);
}
//
uint8_t FT6336_read_distance_up_down(void)
{
    return FT6336_readByte(FT6336_ADDR_DISTANCE_UP_DOWN);
}
//
void FT6336_write_distance_up_down(uint8_t val)
{
    FT6336_writeByte(FT6336_ADDR_DISTANCE_UP_DOWN, val);
}
//
uint8_t FT6336_read_distance_zoom(void)
{
    return FT6336_readByte(FT6336_ADDR_DISTANCE_ZOOM);
}
//
void FT6336_write_distance_zoom(uint8_t val)
{
    FT6336_writeByte(FT6336_ADDR_DISTANCE_ZOOM, val);
}


/*
**********************************************************************
* @fun     :System Information
**********************************************************************
*/
uint16_t FT6336_read_library_version(void)
{
    uint8_t read_buf[2];
    read_buf[0] = FT6336_readByte(FT6336_ADDR_LIBRARY_VERSION_H);
    read_buf[1] = FT6336_readByte(FT6336_ADDR_LIBRARY_VERSION_L);
    return ((read_buf[0] & 0x0f) << 8) | read_buf[1];
}
//
uint8_t FT6336_read_chip_id(void)
{
    return FT6336_readByte(FT6336_ADDR_CHIP_ID);
}
//
uint8_t FT6336_read_g_mode(void)
{
    return FT6336_readByte(FT6336_ADDR_G_MODE);
}
//
void FT6336_write_g_mode(G_MODE_Enum mode)
{
    FT6336_writeByte(FT6336_ADDR_G_MODE, mode);
}
//
uint8_t FT6336_read_pwrmode(void)
{
    return FT6336_readByte(FT6336_ADDR_POWER_MODE);
}
//
uint8_t FT6336_read_firmware_id(void)
{
    return FT6336_readByte(FT6336_ADDR_FIRMARE_ID);
}
//
uint8_t FT6336_read_focaltech_id(void)
{
    return FT6336_readByte(FT6336_ADDR_FOCALTECH_ID);
}
//
uint8_t FT6336_read_release_code_id(void)
{
    return FT6336_readByte(FT6336_ADDR_RELEASE_CODE_ID);
}
//
uint8_t FT6336_read_state(void)
{
    return FT6336_readByte(FT6336_ADDR_STATE);
}

/*
**********************************************************************
* @fun     :FT6336_scan 
* @brief   :FT6336触摸点读取
* @param   :None
* @return  :触摸点信息
**********************************************************************
*/
FT6336_TouchPointType FT6336_scan(void)
{
    FT6336_TouchPointType touchPoint;

    touchPoint.touch_count = FT6336_read_td_status();

    if (touchPoint.touch_count == 0)
    {
        touchPoint.tp[0].status = release;
        touchPoint.tp[1].status = release;
    }

    uint8_t id1 = FT6336_read_touch1_id(); // id1 = 0 or 1
    touchPoint.tp[id1].status = (touchPoint.tp[id1].status == release) ? touch : stream;
    touchPoint.tp[id1].x = FT6336_read_touch1_x();
    touchPoint.tp[id1].y = FT6336_read_touch1_y();
    touchPoint.tp[~id1 & 0x01].status = release;
		//printf("X==%d  Y==%d\n",touchPoint.tp[id1].x,touchPoint.tp[id1].y);
		
    return touchPoint;
}


