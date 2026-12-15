/**
  * @file    app_state.c
  * @brief   全局状态变量定义
  */
#include "app_state.h"

/* ---------- 气体检测 ---------- */
uint32_t gas_adc_value = 0;         //当前气体的读数
uint32_t gas_safe_baseline = 300;   //安全基线
uint8_t  is_danger = 0;             //为1时判定为危险
uint8_t  gas_ready = 0;             //为1时表示采集到有效值
uint32_t gas_max = 0;               //上电以来采集到的峰值
uint32_t gas_samples = 0;           //采样次数
uint8_t  gas_err = 0;               //ADC转换失败的原因码
uint32_t gas_raw_value = 0;       // 未滤波的原始均值（留着做对比实验）
int32_t  gas_rate = 0;              // 浓度变化率（每秒）

/* ---------- 执行器 ---------- */
uint32_t beep_until = 0;            //提示音响到什么时候为止
int32_t  window_pos = 0;            //窗户现在的位置（0表示全关 2048表示全开）
int32_t  window_target = 0;         //窗户要去的位置（目标位置）
uint8_t  motor_running = 0;         //1表示电机正在转动运行

/* ---------- 语音意图 ---------- */
uint8_t  voice_alarm = 0;           //语音/屏幕要求开警报
uint8_t  voice_fan = 0;             //语音/屏幕要求开风扇
uint8_t  voice_valve_off = 0;       //语音/屏幕要求关闭燃气
uint8_t  voice_last_cmd = 0;        //最后执行的命令号（调试看）

/* ---------- 综合输出 ---------- */
uint8_t  alarm_out = 0;             //蜂鸣器最终响不响
uint8_t  fan_out = 0;               //风扇转不转
uint8_t  valve_shut = 0;            //燃气有没有切断

/* ---------- 云端连接状态 ---------- */
uint8_t  cloud_step = 0;            //连接状态机走到第几步（0-9）
uint8_t  cloud_link = 0;            //1表示已经连上华为云端

/* ---------- 网络时间（SNTP），给报警日志打时间戳 ---------- */
uint32_t cloud_unix = 0;           /* 0 = 还没同步过，时间不可信 */
uint32_t cloud_unix_uptime = 0;

/* ---------- 显示 ---------- */

/* ---------- ESP8266 接收缓冲 ---------- */
volatile uint8_t       wifi_rx_byte;      //中断收到的那个字节   被中断/其他任务修改的变量，必须加 volatile。
volatile uint32_t      wifi_rx_tick = 0;  //解析出来的命令号
unsigned char          esp8266_buf[512];
volatile unsigned short esp8266_cnt = 0;
uint8_t  wifi_step = 0;
uint8_t  wifi_retry = 0;
uint32_t wifi_send_time = 0;

/* ---------- 语音接收 ---------- */
volatile uint8_t  voice_rx_byte;                  //中断收到的那一个字节
volatile uint8_t  voice_cmd = 0;                  //解析出来的命令号（1-8，0表示没有命令）
volatile uint8_t  voice_query = 0;                //1表示模块问空气状态是多少
volatile uint8_t  voice_last_rx = 0;              //最后收到的字节原文（调试）
volatile uint32_t voice_rx_total = 0;             //开机到现在一共收到的字节原文（调试）
volatile uint8_t  voice_hist[3] = {0, 0, 0};      //最近收到的三个字节（调试）
