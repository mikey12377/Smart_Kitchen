/**
  * @file    freertos_demo.h
  * @brief   FreeRTOS 任务层入口（任务划分全部在 freertos_demo.c 里）
  *
  * 说明：本文件沿用工程里原有的 freertos_demo.c/h 占位文件，
  *       现在承载的就是整个项目的 RTOS 移植部分：
  *       6 个任务的定义、优先级、栈深度，以及 App_Start()。
  */
#ifndef __FREERTOS_DEMO_H__
#define __FREERTOS_DEMO_H__

/**
  * @brief 创建全部任务并启动调度器。
  * @note  调用前必须完成 HAL/外设初始化；本函数正常情况不会返回，
  *        只有堆不足导致调度器启动失败时才会返回。
  */
void App_Start(void);

#endif /* __FREERTOS_DEMO_H__ */
