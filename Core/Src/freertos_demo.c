/**
  * @file    freertos_demo.c
  * @brief   FreeRTOS 任务层：把裸机的前后台大循环拆成 7 个独立任务
  *
  * 任务划分（优先级数字越大越紧急）：
  *   任务            周期    优先级   栈(字)   职责
  *   Task_Actuator   2 ms      5      192    步进电机脉冲 / 蜂鸣器节奏 / 风扇 / 继电器
  *   Task_Sensor    10 ms      4      320    气体采样 + 综合输出 + 窗户联动（安全核心）
  *   Task_Key       10 ms      3      160    按键校准 / KEY3 长按恢复出厂
  *   Task_Voice     10 ms      3      320    语音命令执行 + 接收看门狗
  *   Task_Cloud      5 ms      2      512    ESP8266 / 华为云连接状态机
  *   Task_Lvgl       5 ms      1     2048    LVGL 刷新（唯一调用 LVGL 的任务）
  *
  * 为什么这样分级：
  *   · 电机最高：开环控制，脉冲间隔一乱就丢步（表现为"只震不转"）
  *   · 采样次高：安全判定要"跟手"，同时负责驱动联锁输出
  *   · 交互居中：按键与语音是人的意图，延迟几十毫秒就能被感知
  *   · 网络较低：AT 指令一次要等几百毫秒，但绝不能拖累控制
  *   · 显示最低：纯输出，慢一点看不出来；即使卡住也不影响安全链路
  *
  * 设计要点：
  *   1) 各 xxx_Task() 内部本来就有 HAL_GetTick() 节拍判断，
  *      拆成任务时一行业务逻辑都没改，RTOS 只负责"按时把它叫起来"。
  *   2) 所有任务统一用 vTaskDelayUntil，周期严格固定，不随执行时间漂移。
  *   3) 全程没有 HAL_Delay，任何一个功能卡顿都不会拖累其他功能。
  *   4) GUI 栈给到 2048 字（8KB）：LVGL 绘制是递归的，给 4KB 会栈溢出。
  */
#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "main.h"
#include "usart.h"
#include "app_config.h"
#include "app_state.h"
#include "bsp.h"
#include "sensor.h"
#include "keys.h"
#include "voice.h"
#include "cloud.h"
#include "freertos_demo.h"
#include "lvgl_app.h"

#include <stdio.h>   /* 仅用于启动时的内存自检打印 */

/* ---------------- 优先级（数字越大越高，必须 < configMAX_PRIORITIES=7） ------- */
#define PRIO_ACTUATOR   ( tskIDLE_PRIORITY + 5U )   /* 步进电机节奏，最要紧 */
#define PRIO_SENSOR     ( tskIDLE_PRIORITY + 4U )   /* 采样 + 安全联锁 */
#define PRIO_KEY        ( tskIDLE_PRIORITY + 3U )   /* 人机交互 */
#define PRIO_VOICE      ( tskIDLE_PRIORITY + 3U )
#define PRIO_CLOUD      ( tskIDLE_PRIORITY + 2U )   /* 网络，重但不急 */
#define PRIO_LVGL       ( tskIDLE_PRIORITY + 1U )   /* LVGL 刷新，最低优先级 */

/* ---------------- 栈深度（单位：字 = 4 字节） -------------- */
#define STK_ACTUATOR    192U
#define STK_SENSOR      320U
#define STK_KEY         160U
#define STK_VOICE       320U
#define STK_CLOUD       512U    /* snprintf 那几条 AT 指令比较吃栈 */
#define STK_LVGL        2048U   /* LVGL 绘制递归较深，别小于 768 */

/* ---------------- 周期（tick，1 tick = 1 ms） -------------- */
#define PERIOD_ACTUATOR   ( 2U )
#define PERIOD_SENSOR     ( 10U )
#define PERIOD_KEY        ( 10U )
#define PERIOD_VOICE      ( 10U )
#define PERIOD_CLOUD      ( 5U )
#define PERIOD_LVGL       ( 5U )

/* ---------------- 周期控制 ----------------
 * xTaskDelayUntil 有个坑：如果任务体内的某次调用被阻塞了很久（串口打印、
 * I2C 刷屏都可能），醒来后发现已经落后于自己的节拍，它会一路全速"补跑"
 * 直到追上进度——表现为几百次空转。
 * 这里在落后超过 5 个周期时直接重新对齐，牺牲一次相位换来不会抽风。 */
static void Task_DelayUntil(TickType_t *last, uint32_t period_ms)
{
    TickType_t now  = xTaskGetTickCount();
    TickType_t step = pdMS_TO_TICKS(period_ms);

    if ((now - *last) > (step * 5U)) {
        *last = now;
    }
    /* vTaskDelayUntil 是 do{...}while(0) 形式的宏，不能加 (void) 强转 */
    vTaskDelayUntil(last, step);
}

/* ==========================================================================
 *  执行器任务：2 ms
 *  原先是主循环里每圈都调，现在固定 2 ms 一跑，保证步进电机不丢拍。
 * ========================================================================== */
static void Task_Actuator(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    (void)arg;

    for (;;)
    {
        Stepper_Task();     /* 电机：内部 3 ms 判据 */
        Buzzer_Task();      /* 报警节奏 / 按键提示音 */
        LED_Task();
        Fan_Task();
        Relay_Task();

        Task_DelayUntil(&last, PERIOD_ACTUATOR);
    }
}

/* ==========================================================================
 *  传感任务：10 ms
 *  采样周期 500 ms 由 Gas_Task 内部把关，这里只负责及时把
 *  "气体危险 / 语音意图 -> 综合输出 / 窗户联动" 算出来。
 * ========================================================================== */
static void Task_Sensor(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    uint8_t    last_window_state = 0;   /* 与上电默认状态一致，避免开机就动电机 */
    (void)arg;

    /* 调度器已经跑起来：打印一次剩余堆，确认任务都建成功了。
       正常情况下 16 KB 堆里约用掉 9.5 KB，剩 ~6.5 KB 都算健康。 */
    {
        char msg[64];
        (void)snprintf(msg, sizeof(msg), "[RTOS] 6 tasks running, heap free = %u B\r\n",
                       (unsigned)xPortGetFreeHeapSize());
        UART6_Print(msg);
    }

    for (;;)
    {
        Gas_Task();

        /* 综合输出：气体危险与语音指令取"或" —— 语音永远不能覆盖真实危险 */
        alarm_out  = ((is_danger != 0) || (voice_alarm != 0))     ? 1U : 0U;
        fan_out    = ((is_danger != 0) || (voice_fan != 0))       ? 1U : 0U;
        valve_shut = ((is_danger != 0) || (voice_valve_off != 0)) ? 1U : 0U;

        /* 窗户的自动逻辑只跟随真实气体状态；语音手动开/关窗在 Voice_Task 里处理。
           先写目标再置 running=1，执行器任务读到的永远是新的目标值。 */
        if (is_danger != last_window_state)
        {
            last_window_state = is_danger;
            window_target = (is_danger != 0) ? WINDOW_TRAVEL_STEPS : 0;
            motor_running = 1;
        }

        Task_DelayUntil(&last, PERIOD_SENSOR);
    }
}

/* ==========================================================================
 *  按键任务：10 ms（内部还有 20 ms 消抖判据）
 * ========================================================================== */
static void Task_Key(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    (void)arg;

    for (;;)
    {
        Key_Calibrate_Task();
        Key_Test_Reset_Task();

        Task_DelayUntil(&last, PERIOD_KEY);
    }
}

/* ==========================================================================
 *  语音任务：10 ms
 *  命令解析本身在 USART1 中断里完成，这里只做动作执行。
 *  另外兼职"接收看门狗"：中断万一没挂上就补挂一次，
 *  避免出现"说第一句有反应、后面全哑"。
 * ========================================================================== */
static void Task_Voice(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    (void)arg;

    for (;;)
    {
        Voice_Task();

        if (huart1.RxState != HAL_UART_STATE_BUSY_RX)
        {
            Voice_Rx_Arm();
        }

        Task_DelayUntil(&last, PERIOD_VOICE);
    }
}

/* ==========================================================================
 *  云端任务：5 ms
 *  连接状态机 / 属性上报 / 命令接收，全靠内部 HAL_GetTick() 计时推进。
 * ========================================================================== */
static void Task_Cloud(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    (void)arg;

    for (;;)
    {
        Cloud_Task();

        Task_DelayUntil(&last, PERIOD_CLOUD);
    }
}

/* ==========================================================================
 *  LVGL 任务：5 ms
 *  lv_timer_handler() 不是线程安全的，只能在这一个任务里调用。
 *  刷新本身是阻塞 SPI 发送（1/10 屏 ≈ 6~12 ms），所以优先级放在最低。
 * ========================================================================== */
static void Task_Lvgl(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    (void)arg;

    for (;;)
    {
        LVGL_Task();

        Task_DelayUntil(&last, PERIOD_LVGL);
    }
}

/* -------------------------------------------------------------------------- */

static void App_CreateTask(TaskFunction_t fn, const char *name,
                           configSTACK_DEPTH_TYPE stack, UBaseType_t prio)
{
    if (xTaskCreate(fn, name, stack, NULL, prio, NULL) != pdPASS)
    {
        /* 堆不够：先把话说清楚再停，否则板子看起来就是"上电没反应" */
        UART6_Print("[RTOS] xTaskCreate failed (heap too small)\r\n");
        for (;;) { }
    }
}

void App_Start(void)
{
    /* 互斥量必须在调度器启动前创建（串口打印 / 语音发送共用） */
    BSP_Rtos_Init();

    /* 任务名最多 configMAX_TASK_NAME_LEN-1 = 3 个字符 */
    App_CreateTask(Task_Actuator, "ACT", STK_ACTUATOR, PRIO_ACTUATOR);
    App_CreateTask(Task_Sensor,   "SEN", STK_SENSOR,   PRIO_SENSOR);
    App_CreateTask(Task_Key,      "KEY", STK_KEY,      PRIO_KEY);
    App_CreateTask(Task_Voice,    "VOC", STK_VOICE,    PRIO_VOICE);
    App_CreateTask(Task_Cloud,    "CLD", STK_CLOUD,    PRIO_CLOUD);
    App_CreateTask(Task_Lvgl,     "GUI", STK_LVGL,     PRIO_LVGL);

    vTaskStartScheduler();

    /* 只有空闲任务/定时器任务都建不出来（堆不足）才会走到这里 */
    UART6_Print("[RTOS] vTaskStartScheduler returned - out of heap\r\n");
    for (;;) { }
}

/* ==========================================================================
 *  FreeRTOS 栈溢出钩子（configCHECK_FOR_STACK_OVERFLOW = 2）
 *  打印出是哪个任务溢出了，然后复位 —— 比屏幕卡住、系统假死好排查得多
 * ========================================================================== */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    char msg[64];
    (void)xTask;
    (void)snprintf(msg, sizeof(msg), "\r\n!! STACK OVERFLOW in task: %s\r\n", pcTaskName);
    UART6_Print(msg);
    HAL_Delay(50);
    NVIC_SystemReset();
}
