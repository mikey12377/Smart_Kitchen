/**
 * @file    lvgl_app.h
 * @brief   LVGL v8 应用层：初始化 + 周期任务 + 示例界面
 */
#ifndef __LVGL_APP_H__
#define __LVGL_APP_H__

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 初始化 LVGL（lv_init / 显示 / 触摸 / 界面）
 * @note  调用前必须先完成：
 *          MX_SPI2_Init();     // SPI2 + PI0/PE2/PE5
 *          I2C2_GPIO_Init();   // 触摸的软件 I2C（PH4/PH5）
 *          FT6336_PE3_INTER(); // 触摸中断（PE3）
 * @retval 0 成功
 */
int LVGL_App_Init(void);

/**
 * @brief 在屏幕底部弹一条提示（2 秒后自动消失）
 * @note  可以在任意任务里调用：内部只改 LVGL 对象，不直接做绘制；
 *        实际重绘由 GUI 任务的 lv_timer_handler 完成。
 *        LVGL 还没初始化时调用是安全的（直接忽略）。
 */
void UI_Toast(const char *msg);

/**
 * @brief LVGL 主循环，放在一个独立任务里周期调用（建议 5ms 一次）
 *        内部会自己补 lv_tick_inc()，不需要额外挂 SysTick
 */
void LVGL_Task(void);

#ifdef __cplusplus
}
#endif

#endif /* __LVGL_APP_H__ */
