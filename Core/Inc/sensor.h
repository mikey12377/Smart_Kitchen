/**
  * @file    sensor.h
  * @brief   检测与执行器任务
  */
#ifndef __SENSOR_H__

#include <stdint.h>
#define __SENSOR_H__

void Gas_Task(void);      /* 采样 + 危险判定 */
void LED_Task(void);      /* 指示灯 */
void Fan_Task(void);      /* 风扇继电器 */
void Relay_Task(void);    /* 燃气阀继电器 */
void Buzzer_Task(void);   /* 蜂鸣器 */
void Stepper_Task(void);  /* 步进电机（窗户） */


/* 由 ADC 码值 + 基线估算可燃气体浓度（ppm，未标定，仅参考） */
uint32_t Gas_AdcToPpm(uint32_t adc, uint32_t base);

#endif /* __SENSOR_H__ */
