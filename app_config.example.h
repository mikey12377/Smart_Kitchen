/**
  * @file    app_config.h
  * @brief   全部可调参数集中在这里（改阈值、改 WiFi、改云端账号都只改这个文件）
  */
#ifndef __APP_CONFIG_H__
#define __APP_CONFIG_H__

/* ==================== 气体检测 ==================== */
#define GAS_SAMPLE_MS        200U    /* 采样周期(ms)：越短本地读数越"跟手" */
#define GAS_ALARM_DELTA      500U    /* 高于基线多少判定为危险 */
#define GAS_CLEAR_DELTA      350U    /* 低于基线多少才解除（回差，防继电器反复吸合） */
#define GAS_CALIB_MIN_VALUE  50U     /* 校准时允许的最小 ADC 值，防止把 0 写成基线 */
#define GAS_AVG_SAMPLES      8U      /* 每次采样取多少个点求平均 */

/* ---------------- 气体信号处理算法参数 ---------------- */
#define GAS_MED_N            5U      /* 中值滤波窗口（取最近 5 次的中位数） */
#define GAS_LIMIT_STEP       150U    /* 限幅：单次跳变最多允许 150，挡住毛刺 */
#define GAS_LP_NUM           1U      /* 一阶低通系数 a = NUM/DEN = 1/4 */
#define GAS_LP_DEN           4U
#define GAS_RATE_ALARM       300     /* 变化率报警：每秒上涨超过 300 算快速上升 */
#define GAS_RATE_MIN_DELTA   150U    /* 快速上升还要求已高于基线 150，避免基线附近抖动 */
#define GAS_RATE_CONFIRM     2U      /* 连续 2 次满足才认定，抑制偶发 */
#define GAS_ALGO_DEBUG       0       /* 1 = 串口输出 CSV：原始值,滤波值,变化率 */

#define BASELINE_DEBUG       0       /* 1 = 每分钟打印一次基线结算结果 */

/* 1 = 每秒往 USART6 打印一次实时读数（标定用，答辩前记得关掉） */
#define GAS_DEBUG            0

/* ==================== 显示与执行器 ==================== */
/* 步进电机节拍。扭矩和"每分钟步数"成反比：
 *   MOTOR_STEP_MS       最高速时的节拍，越小越快、越没劲
 *   MOTOR_START_STEP_MS 起步节拍，越大起步越有力（必须先大后小）
 *   MOTOR_ACCEL_STEPS   用多少步从起步节拍加速到最高速
 * 带负载堵转时，先把 MOTOR_STEP_MS 调大（如 8），能转之后再往回调。 */
/* 1 = åªè¦ USART1 æ¶å°å­èå°±æå°ï¼æ¥è¯­é³é¾è·¯ç¨ï¼ */
/* 1 = æ¯ 5 ç§æå° LVGL åå­æ± å GUI ä»»å¡æ å©ä½ï¼æ¥å¡å±ç¨ï¼ */
#define LVGL_DIAG            1

#define VOICE_DEBUG          0

/* 蜂鸣器音量：占空比 = 1 / BUZZ_DUTY_DIV（一个 ARR 周期里高电平所占比例）
 *   原来用 ARR/2（50%），声音很响；现在改成 1/6 ≈ 16.7%，
 *   输出功率约为原来的 1/3，听感明显变小但不至于听不见。
 *   想更小声就改成 8 或 10；觉得太轻就改回 3~4。 */
#define BUZZ_DUTY_DIV   6U
#define BUZZ_CCR(arr)   ((uint32_t)((arr) + 1U) / BUZZ_DUTY_DIV)

#define MOTOR_STEP_MS        10U     /* 最高速节拍(ms/步)：越小越快、越没劲 */
#define MOTOR_START_STEP_MS  18U     /* 起步节拍(ms/步)：越大起步越有力 */
#define MOTOR_ACCEL_STEPS    64U     /* 加速段步数 */
#define WINDOW_TRAVEL_STEPS  2048    /* 开窗/关窗的全行程步数 */

/* ==================== WiFi 与 AT 指令 ==================== */
#define WIFI_RETRY_MS        3000U   /* 单条 AT 指令的重发周期(ms) */
#define WIFI_RETRY_LOG       20U     /* 每重试多少次打印一条提示 */

#define WIFI_NAME            "YOUR_WIFI_SSID"      /* ← 改成你自己的热点 */
#define WIFI_PASS            "YOUR_WIFI_PASSWORD"     /* ← 改成你自己的密码 */

/* ==================== 华为云 IoTDA ==================== */
#define CLOUD_DEVICE_ID  "YOUR_DEVICE_ID"
#define CLOUD_SECRET     "YOUR_DEVICE_SECRET"
#define CLOUD_HOST       "YOUR_INSTANCE.iotda-device.cn-south-4.myhuaweicloud.com"
#define CLOUD_PORT       "1883"
#define CLOUD_SERVICE    "stm32"
#define CLOUD_REPORT_MS  2000U       /* 心跳上报周期（没变化时也报一次，2 秒） */
#define CLOUD_REPORT_FAST_MS 1000U   /* 状态变化后最快多久能再报一次，防止刷屏 */
#define GAS_REPORT_DELTA 30U         /* ADC 变化超过这个死区才触发一次即时上报，滤掉噪声 */

/* 属性名必须和华为云"产品模型"里定义的一致。
 * 模型里没定义的属性，平台会直接丢弃，设备影子上一片空白。 */
#define PROP_GAS         "gasValue"     /* int  0~4095  MQ-2 原始值 */
#define PROP_DANGER      "danger"       /* int  0/1     是否危险 */
#define PROP_BASELINE    "baseline"     /* int  洁净空气基线 */
#define PROP_GAS_MAX     "gasMax"       /* int  上电以来峰值 */
#define PROP_WINDOW      "windowPos"    /* int  0~2048  窗户位置 */
#define PROP_FAN         "fan"          /* int  0/1     风扇输出 */
#define PROP_VALVE       "valve"        /* int  0/1     燃气阀已切断 */
#define PROP_ALARM       "alarm"        /* int  0/1     声光报警 */
#define PROP_UPTIME      "uptime"       /* int  运行秒数 */

/* 设备端 Flash 报警日志摘要（掉电保留） */
#define PROP_ALARM_CNT   "alarmCount"     /* int  累计报警次数 */
#define PROP_ALARM_TIME  "lastAlarmTime"  /* int  最近一次报警的 UTC 秒，0=未同步过时间 */
#define PROP_ALARM_GAS   "lastAlarmGas"   /* int  最近一次触发时的读数 */
#define PROP_ALARM_PEAK  "lastAlarmPeak"  /* int  最近一次的峰值 */
#define PROP_GAS_PPM     "gasPpm"        /* int  估算浓度 ppm（未标定，仅参考） */

/* ---------------- MQ-2 浓度换算（未标定） ----------------
 * 曲线取数据手册 LPG（丙烷/丁烷）典型拟合：
 *     Rs/R0 = 11.65 * ppm^(-0.464)
 * 反推：log10(ppm) = (log10(Rs/R0) - 1.0663) / -0.464
 * 换气体或重新标定后，改 MQ2_PPM_B / MQ2_PPM_M 两个常数即可。
 * 说明：基线(base)作为洁净空气电阻 R0，Rs/R0 的比值里负载电阻会被约掉。 */
#define MQ2_VC        5.0f       /* 传感器模块供电电压(V) */
#define MQ2_VREF      3.3f       /* ADC 参考电压(V) */
#define MQ2_FULL      4095.0f    /* 12 位满量程 */
#define MQ2_PPM_B     1.0663f    /* log10(11.65) */
#define MQ2_PPM_M     (-0.464f)  /* 曲线斜率 */

#endif /* __APP_CONFIG_H__ */
