/**
  * @file    app_state.h
  * @brief   鍚勬ā鍧楀叡浜�鐨勫叏灞€鐘舵€侊紙璋侀兘鍙�鑳借�诲啓锛屾墍浠ラ泦涓�澹版槑锛�
  *
  * 瑙勫垯锛氬彉閲忓畾涔夊湪 app_state.c锛屽叾瀹� .c 閫氳繃杩欎釜澶存枃浠� extern 璁块棶銆�
  */
#ifndef __APP_STATE_H__
#define __APP_STATE_H__

#include <stdint.h>

/* ---------- 姘斾綋妫€娴� ---------- */
extern uint32_t gas_adc_value;      /* 鏈€杩戜竴娆￠噰鏍�(澶氱偣骞冲潎)缁撴灉 */
extern uint32_t gas_safe_baseline;  /* 娲佸噣绌烘皵鍩虹嚎锛屽彲鐢� KEY2 鏍″噯 */
extern uint8_t  is_danger;          /* 1 = 姘斾綋瓒呮爣 */
extern uint8_t  gas_ready;          /* 閲囧埌杩囨湁鏁堝€煎悗鎵嶅厑璁告牎鍑� */
extern uint32_t gas_max;            /* 涓婄數浠ユ潵鏈€澶у€� */
extern uint32_t gas_samples;        /* 鎴愬姛閲囨牱娆℃暟 */
extern uint8_t  gas_err;            /* 鏈€杩戜竴娆� ADC 鐨� HAL 杩斿洖鍊� */
extern uint32_t gas_raw_value;      /* 未滤波的原始均值 */
extern int32_t  gas_rate;             /* 浓度变化率，单位：每秒 */

/* ---------- 鎵ц�屽櫒 ---------- */
extern uint32_t beep_until;         /* 鎻愮ず闊崇粨鏉熸椂鍒伙紝0 = 鏃犳彁绀洪煶 */
extern int32_t  window_pos;         /* 绐楁埛褰撳墠浣嶇疆(姝�)锛�0 = 鍏ㄥ叧 */
extern int32_t  window_target;      /* 绐楁埛鐩�鏍囦綅缃�(姝�) */
extern uint8_t  motor_running;      /* 1 = 鐢垫満姝ｅ湪璧� */


/* ---------- 璇�闊虫剰鍥撅紙涓庢皵浣撳嵄闄╁彇"鎴�"锛� ---------- */
extern uint8_t  voice_alarm;        /* 璇�闊虫墦寮€鐨勮�︽姤 */
extern uint8_t  voice_fan;          /* 璇�闊虫墦寮€鐨勯�庢墖 */
extern uint8_t  voice_valve_off;    /* 璇�闊冲垏鏂�鐕冩皵 */
extern uint8_t  voice_last_cmd;     /* 鏈€鍚庢墽琛岀殑璇�闊冲懡浠わ紙璋冭瘯鐢�锛� */

/* ---------- 缁煎悎杈撳嚭 ---------- */
extern uint8_t  alarm_out;          /* 缁煎悎鎶ヨ�� = 姘斾綋鍗遍櫓 || 璇�闊虫姤璀� */
extern uint8_t  fan_out;            /* 椋庢墖鏈€缁堣緭鍑� */
extern uint8_t  valve_shut;         /* 鐕冩皵闃€鏈€缁堢姸鎬侊細1 = 鍒囨柇 */

/* ---------- 浜戠��杩炴帴鐘舵€侊紙鏄剧ず妯″潡瑕佺敤锛� ---------- */
extern uint8_t  cloud_step;         /* 褰撳墠杩炴帴姝ラ�� 0~8 */
extern uint8_t  cloud_link;         /* 1 = MQTT 宸茶繛鎺� */

/* ---------- 缃戠粶鏃堕棿锛圫NTP锛夛細缁欐姤璀︽棩蹇楁墦鏃堕棿鎴崇敤 ---------- */
extern uint32_t cloud_unix;         /* 鏈€杩戜竴娆″悓姝ュ埌鐨� UTC 绉掞紝0 = 杩樻病鍚屾�ヨ繃 */
extern uint32_t cloud_unix_uptime;  /* 鍚屾�ラ偅涓€鍒荤殑涓婄數绉掓暟锛圚AL_GetTick()/1000锛� */

/* ---------- 鏄剧ず ---------- */

/* ---------- ESP8266 鎺ユ敹缂撳啿锛圲SART3 涓�鏂�鍐欍€佷富寰�鐜�璇伙級 ---------- */
extern volatile uint8_t       wifi_rx_byte;
extern volatile uint32_t      wifi_rx_tick;
extern unsigned char          esp8266_buf[512];
extern volatile unsigned short esp8266_cnt;
extern uint8_t  wifi_step;
extern uint8_t  wifi_retry;
extern uint32_t wifi_send_time;

/* ---------- 璇�闊虫帴鏀讹紙USART1 涓�鏂�鍐欍€佷富寰�鐜�璇伙級 ---------- */
extern volatile uint8_t  voice_rx_byte;
extern volatile uint8_t  voice_cmd;
extern volatile uint8_t  voice_query;
extern volatile uint8_t  voice_last_rx;
extern volatile uint32_t voice_rx_total;
extern volatile uint8_t  voice_hist[3];

#endif /* __APP_STATE_H__ */
