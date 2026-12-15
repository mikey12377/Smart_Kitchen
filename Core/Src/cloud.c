/**
  * @file    cloud.c
  * @brief   华为云 IoTDA 接入（ESP8266 AT MQTT 固件）
  *
  * 连接流程（cloud_step）：
  *   0 AT 探测 → 1 ATE0 + CWMODE → 2 CWJAP? 查询 → 3 连热点
  *   → 4 配 SNTP → 5 取时间算密码 → 6 断旧连接 + 配账号
  *   → 7 MQTTCONN → 8 MQTTSUB → 已连接
  *
  * 关键点：
  *   1) 密码按 UTC 整点变化，整点会被踢下线，必须自动重连；
  *   2) 平台命令 20 秒内必须回响应，否则超时；
  *   3) 发布状态机只有一个推进者（Cloud_Pub_Advance 逻辑内嵌在 Cloud_Publish），
  *      避免多人调用互相踢；内容存静态区，任何调用者都能推进。
  */
#include "main.h"
#include "usart.h"
#include "gpio.h"
#include "app_config.h"
#include "app_state.h"
#include "bsp.h"
#include "crypto.h"
#include "lvgl_app.h"
#include "cloud.h"
#include "flash_log.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
/* ============================================================================
 *  华为云 IoTDA 接入  (STM32 --USART3--> ESP8266 AT MQTT 固件 --> 华为云)
 *  ① 属性上报   ② 平台/APP 远程查看   ③ 命令下发 + 响应(避免平台超时)
 * ==========================================================================*/



/* ---------------- 云端状态 ---------------- */

static uint8_t  cloud_sub = 0;               /* 步骤内部子状态 */
static uint8_t  cloud_sent = 0;
static uint8_t  cloud_retry = 0;
static uint32_t cloud_t0 = 0;
static uint32_t cloud_report_t = 0;
static uint8_t  pub_state = 0;
static uint8_t  cloud_pub_mode = 0;          /* 0=MQTTPUBRAW  1=MQTTPUB 内联 */
static uint16_t pub_start = 0;               /* 发布前的缓冲写入位置 */
static uint32_t pub_t0 = 0;
static char     pub_topic[192];              /* 当前发布的目标主题 */
static char     pub_payload[512];            /* 当前发布的内容（属性变多，必须放大） */
static uint32_t cloud_pub_ok = 0;            /* 上报成功次数（调试用） */
static uint32_t cloud_pub_fail = 0;          /* 上报失败次数（调试用） */
static uint8_t  cloud_time_try = 0;          /* 取时间的尝试次数 */
static uint32_t cloud_conn_try = 0;          /* MQTT 连接尝试次数 */

/* ---------------- 上报节流用：上一次成功上报时的状态快照 ----------------
 * 0xFF / -1 表示"还没报过"，第一次一定会触发一次上报。 */
static uint8_t rep_danger = 0xFF;
static uint8_t rep_fan    = 0xFF;
static uint8_t rep_valve  = 0xFF;
static uint8_t rep_alarm  = 0xFF;
static int32_t rep_window = -1;
static uint32_t rep_gas   = 0xFFFFFFFFU;     /* 哨兵值：ADC 永远到不了，表示还没报过 */

static char cloud_ts[11] = "2026010100";     /* yyyyMMddHH (UTC) */
static char cloud_pwd[65];
static char cloud_uuid[40];
static char cloud_topic[192];
static char cloud_cmd[768];                  /* 内联发布时要塞下整个转义后的 JSON */
static char cloud_pl[512];                   /* 属性上报报文 */

/* 小工具：从字符串里取无符号整数 */
static uint32_t Cloud_AtoU(const char *s, const char **end)
{
    uint32_t v = 0;
    while ((*s >= '0') && (*s <= '9')) { v = v * 10U + (uint32_t)(*s - '0'); s++; }
    if (end != NULL) *end = s;
    return v;
}

/* yyyyMMddHH = HMAC-SHA256(key = 时间戳, data = 设备密钥) */
static void Cloud_MakePassword(void)
{
    static const char hx[] = "0123456789abcdef";
    uint8_t mac[32];
    uint8_t i;

    Hmac_Sha256((const uint8_t *)cloud_ts, (uint32_t)strlen(cloud_ts),
                (const uint8_t *)CLOUD_SECRET, (uint32_t)strlen(CLOUD_SECRET), mac);

    for (i = 0; i < 32U; i++) {
        cloud_pwd[i * 2]      = hx[(mac[i] >> 4) & 0x0FU];
        cloud_pwd[i * 2 + 1U] = hx[mac[i] & 0x0FU];
    }
    cloud_pwd[64] = '\0';
}

/* 公历日期 → 1970-01-01 起的天数（Howard Hinnant 的标准算法） */
static uint32_t Cloud_DaysFromCivil(int y, int m, int d)
{
    int era, yoe, doy, doe;

    y -= (m <= 2) ? 1 : 0;
    era = (y >= 0 ? y : (y - 399)) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (uint32_t)(era * 146097 + doe - 719468);
}

/* 把年月日时分秒换算成 Unix 时间戳。华为云 MQTT 的鉴权密码要用它。 */
static uint32_t Cloud_ToUnix(uint32_t y, uint32_t mo, uint32_t d,
                             uint32_t hh, uint32_t mm, uint32_t ss)
{
    uint32_t days = Cloud_DaysFromCivil((int)y, (int)mo, (int)d);

    return days * 86400U + hh * 3600U + mm * 60U + ss;
}

/* 解析 +CIPSNTPTIME:Thu Oct 29 09:23:45 2026
   顺带算出 UTC 秒数，存到 cloud_unix，供报警日志打时间戳。 */
static uint8_t Cloud_ParseTime(const char *s)
{
    static const char *mon[12] = {"Jan","Feb","Mar","Apr","May","Jun",
                                  "Jul","Aug","Sep","Oct","Nov","Dec"};
    const char *p, *q;
    char m[4];
    uint32_t day, hh, year, mm = 0, ss = 0;
    uint8_t i;

    p = strstr(s, "+CIPSNTPTIME:");
    if (p == NULL) return 0;
    p += 13;

    q = strchr(p, ' ');
    if (q == NULL) return 0;
    while (*q == ' ') q++;                       /* 跳过星期 */
    if (strlen(q) < 4U) return 0;

    m[0] = q[0]; m[1] = q[1]; m[2] = q[2]; m[3] = '\0';
    q += 3;
    while (*q == ' ') q++;
    day = Cloud_AtoU(q, &q);
    while (*q == ' ') q++;
    hh = Cloud_AtoU(q, &q);                      /* 取 09:23:45 里的 09 */
    if (*q == ':') mm = Cloud_AtoU(q + 1, &q);   /* 23 */
    if (*q == ':') ss = Cloud_AtoU(q + 1, &q);   /* 45 */
    while ((*q != '\0') && (*q != ' ')) q++;
    while (*q == ' ') q++;
    year = Cloud_AtoU(q, NULL);

    for (i = 0; i < 12U; i++) if (strncmp(m, mon[i], 3) == 0) break;
    if ((i >= 12U) || (year < 2020U) || (day < 1U) || (day > 31U) || (hh > 23U)) return 0;

    snprintf(cloud_ts, sizeof(cloud_ts), "%04u%02u%02u%02u",
             (unsigned)year, (unsigned)(i + 1U), (unsigned)day, (unsigned)hh);

    /* 记下时间基准：之后用"基准 + 上电秒数增量"推算当前时间 */
    cloud_unix        = Cloud_ToUnix(year, (uint32_t)(i + 1U), day, hh, mm, ss);
    cloud_unix_uptime = HAL_GetTick() / 1000U;

    return 1;
}

/* 判断取到的时间是否可信：模块没同步成功时会返回默认/编译日期 */
static uint8_t Cloud_TimeValid(void)
{
    /* 注意：只取前 4 位当年份，不能把整个 "2026102910" 当数字 */
    uint32_t y = (uint32_t)(cloud_ts[0] - '0') * 1000U
               + (uint32_t)(cloud_ts[1] - '0') * 100U
               + (uint32_t)(cloud_ts[2] - '0') * 10U
               + (uint32_t)(cloud_ts[3] - '0');

    if ((y < 2024U) || (y > 2100U)) return 0;
    if (strcmp(cloud_ts, "2026010100") == 0) return 0;   /* 典型默认值 */
    if (strcmp(cloud_ts, "1970010100") == 0) return 0;
    return 1;
}

/* 连接状态机跳转：切到下一步并复位超时计时。 */
static void Cloud_Goto(uint8_t step)
{
    cloud_step = step;
    cloud_sub = 0;
    cloud_sent = 0;
    cloud_retry = 0;
    cloud_t0 = 0;
    ESP8266_Clear();
}

/* 发一条 AT 并等期望回应：0=进行中 1=成功 2=超过重试次数 */
static uint8_t Cloud_At(const char *cmd, const char *expect, uint32_t timeout_ms, uint8_t max_retry)
{
    if (cloud_sent == 0) {
        ESP8266_Clear();
        (void)HAL_UART_Transmit(&huart3, (uint8_t *)cmd, (uint16_t)strlen(cmd), 200);
        cloud_t0 = HAL_GetTick();
        cloud_sent = 1;
        return 0;
    }
    if (strstr((char *)esp8266_buf, expect) != NULL) {
        cloud_sent = 0;
        return 1;
    }
    /* 模块回了 ERROR 就立刻判失败，不用白等超时 */
    if (strstr((char *)esp8266_buf, "ERROR") != NULL) {
        cloud_sent = 0;
        cloud_retry = 0;
        return 2;
    }
    if ((HAL_GetTick() - cloud_t0) > timeout_ms) {
        cloud_sent = 0;
        if (++cloud_retry >= max_retry) { cloud_retry = 0; return 2; }
    }
    return 0;
}

/* 把 JSON 里的双引号转义，用于内联发布 */
static void Cloud_EscapeCopy(char *dst, uint32_t dstsz, const char *src)
{
    uint32_t i = 0;

    while ((*src != '\0') && (i + 2U < dstsz)) {
        if (*src == '"') dst[i++] = '\\';
        dst[i++] = *src++;
    }
    dst[i] = '\0';
}

/* 发布完成后：只有缓冲里没有待处理的命令时才清空，避免清掉正在接收的命令 */
static void Cloud_Pub_Done(void)
{
    if (strstr((char *)esp8266_buf, "+MQTTSUBRECV:") == NULL) {
        ESP8266_Clear();
    }
    pub_start = 0;
}

/* 发布一条消息（内部状态机，非阻塞）：0=忙 1=完成 2=失败
   两种 AT 写法都支持：
     cloud_pub_mode=0: AT+MQTTPUBRAW=0,"topic",len,0,0  → 等 '>' → 发数据
     cloud_pub_mode=1: AT+MQTTPUB=0,"topic",0,0,"data"  → 数据内联，没有 '>'
   先试 RAW，失败自动切内联一次。
   注意：不清空整个接收缓冲，只从 pub_start 往后找回应，避免清掉正在接收的命令。
 */
static uint8_t Cloud_Publish(const char *topic, const char *data)
{
    uint32_t len = 0;
    char *win;

    switch (pub_state) {
    case 0:
        /* 把主题和内容存进静态区：之后任何调用者都可以用 NULL 继续推进状态机，
           不会因为参数不同而把内容搞混 */
        strncpy(pub_topic, topic, sizeof(pub_topic) - 1U);
        pub_topic[sizeof(pub_topic) - 1U] = '\0';
        strncpy(pub_payload, data, sizeof(pub_payload) - 1U);
        pub_payload[sizeof(pub_payload) - 1U] = '\0';
        len = (uint32_t)strlen(pub_payload);

        pub_start = (uint16_t)esp8266_cnt;         /* 记住发送前的写入位置 */
        if (cloud_pub_mode == 0) {
            snprintf(cloud_cmd, sizeof(cloud_cmd),
                     "AT+MQTTPUBRAW=0,\"%s\",%u,0,0\r\n", pub_topic, (unsigned)len);
        } else {
            static char esc[512];                  /* 静态，避免占用栈 */
            Cloud_EscapeCopy(esc, sizeof(esc), pub_payload);
            snprintf(cloud_cmd, sizeof(cloud_cmd),
                     "AT+MQTTPUB=0,\"%s\",0,0,\"%s\"\r\n", pub_topic, esc);
        }
        (void)HAL_UART_Transmit(&huart3, (uint8_t *)cloud_cmd, (uint16_t)strlen(cloud_cmd), 200);
        pub_t0 = HAL_GetTick();
        pub_state = 1;
        return 0;

    case 1:
        len = (uint32_t)strlen(pub_payload);
        win = (char *)esp8266_buf + pub_start;
        if (strstr(win, "ERROR") != NULL) {
            if (cloud_pub_mode == 0) {             /* RAW 不支持，换内联重试 */
                cloud_pub_mode = 1;
                pub_state = 0;
                return 0;
            }
            pub_state = 0;
            Cloud_Pub_Done();
            return 2;
        }
        if (cloud_pub_mode == 1) {                 /* 内联方式：直接等 OK */
            if (strstr(win, "OK") != NULL) {
                pub_state = 0;
                Cloud_Pub_Done();
                return 1;
            }
        } else if (strchr(win, '>') != NULL) {
            pub_start = (uint16_t)esp8266_cnt;     /* 发数据前也记一次位置 */
            (void)HAL_UART_Transmit(&huart3, (uint8_t *)pub_payload, (uint16_t)len, 200);
            pub_t0 = HAL_GetTick();
            pub_state = 2;
            return 0;
        }
        if ((HAL_GetTick() - pub_t0) > 3000U) { pub_state = 0; return 2; }
        return 0;

    case 2:
        win = (char *)esp8266_buf + pub_start;
        if (strstr(win, "OK") != NULL) {
            pub_state = 0;
            Cloud_Pub_Done();
            return 1;
        }
        if (strstr(win, "ERROR") != NULL) {
            pub_state = 0;
            Cloud_Pub_Done();
            return 2;
        }
        if ((HAL_GetTick() - pub_t0) > 3000U) { pub_state = 0; return 2; }
        return 0;

    default:
        pub_state = 0;
        return 2;
    }
}

/* 有没有"值得马上报一次"的状态变化。
   窗户位置在电机转动时每 4 ms 就变一次，这里照样返回 1——
   真正防止刷屏的是 Cloud_Report_Task 里的 CLOUD_REPORT_FAST_MS 限速，
   效果是开窗那 8 秒里云端每秒更新一次位置，能看到进度。 */
static uint8_t Cloud_StateChanged(void)
{
    if (rep_gas == 0xFFFFFFFFU) {
        return 1;                       /* 一次都还没报过，先报一次 */
    }

    /* ADC 是连续量，用死区判断：噪声导致的 ±几 不触发，真涨上去才报 */
    if ((gas_adc_value > (rep_gas + GAS_REPORT_DELTA)) ||
        ((gas_adc_value + GAS_REPORT_DELTA) < rep_gas)) {
        return 1;
    }

    if ((is_danger  != rep_danger) ||
        (fan_out    != rep_fan)    ||
        (valve_shut != rep_valve)  ||
        (alarm_out  != rep_alarm)  ||
        (window_pos != rep_window)) {
        return 1;
    }
    return 0;
}

/* 记下"这次发出去的是哪一组状态" */
static void Cloud_StateSnapshot(void)
{
    rep_gas    = gas_adc_value;
    rep_danger = is_danger;
    rep_fan    = fan_out;
    rep_valve  = valve_shut;
    rep_alarm  = alarm_out;
    rep_window = window_pos;
}

/* 属性上报：心跳（固定周期）+ 变化触发（实时）
 *
 * 原来只有 10 秒心跳，报警发生到云端能看到最多要等 10 秒。
 * 现在两条路：
 *   1) 心跳：每 CLOUD_REPORT_MS(5 s) 必报一次，保证 gasValue/uptime 有固定刷新；
 *   2) 突变：danger/fan/valve/alarm/窗户位置一变，最快 CLOUD_REPORT_FAST_MS(1 s)
 *      就上报，实测端到端约 1~1.3 秒。
 * 两者都受 CLOUD_REPORT_FAST_MS 限速，避免连续刷屏把 MQTT 通道占满。 */
static void Cloud_Report_Task(void)
{
    static uint8_t busy = 0;
    char  bsp_time_str[24];        /* 最近一次报警时间（UTC+8 可读字符串） */
    uint32_t gas_ppm;

    if (busy == 0) {
        uint32_t now = HAL_GetTick();

        if (pub_state != 0) {
            /* 有别的发布（比如命令响应）正在进行：顺便推进它，
               否则它永远完成不了，平台就会超时 */
            (void)Cloud_Publish(NULL, NULL);
            return;
        }

        if ((now - cloud_report_t) >= CLOUD_REPORT_MS) {
            /* 心跳到期：无论有没有变化都报一次 */
        } else if ((Cloud_StateChanged() != 0) &&
                   ((now - cloud_report_t) >= CLOUD_REPORT_FAST_MS)) {
            /* 状态变了，而且离上次上报已经够久：立刻报。
               打一行日志，方便和云端刷新时刻对照排查。 */
            UART6_Print("[CLOUD] fast report\r\n");
        } else {
            return;
        }

        cloud_report_t = now;
        Cloud_StateSnapshot();

        /* 一次把所有关心的状态都报上去。
           注意：这些变量全部来自 app_state.c，业务逻辑里一直在维护，
           这里只是把它们拼进 JSON，不新增任何采集代码。 */
        BSP_FormatTime(FlashLog_LastTime(), bsp_time_str, sizeof(bsp_time_str));
        gas_ppm = Gas_AdcToPpm(gas_adc_value, gas_safe_baseline);
        snprintf(cloud_pl, sizeof(cloud_pl),
                 "{\"services\":[{\"service_id\":\"%s\",\"properties\":{"
                 "\"%s\":%lu,\"%s\":%u,\"%s\":%lu,\"%s\":%lu,"
                 "\"%s\":%ld,\"%s\":%u,\"%s\":%u,\"%s\":%u,\"%s\":%lu,"
                 "\"%s\":%lu,\"%s\":\"%s\",\"%s\":%u,\"%s\":%u,\"%s\":%lu}}]}",
                 CLOUD_SERVICE,
                 PROP_GAS,      (unsigned long)gas_adc_value,
                 PROP_DANGER,   (unsigned)is_danger,
                 PROP_BASELINE, (unsigned long)gas_safe_baseline,
                 PROP_GAS_MAX,  (unsigned long)gas_max,
                 PROP_WINDOW,   (long)window_pos,
                 PROP_FAN,      (unsigned)fan_out,
                 PROP_VALVE,    (unsigned)valve_shut,
                 PROP_ALARM,    (unsigned)alarm_out,
                 PROP_UPTIME,   (unsigned long)(HAL_GetTick() / 1000U),
                 /* 下面四个来自设备端 Flash 日志：掉电保留的报警摘要 */
                 PROP_ALARM_CNT,  (unsigned long)FlashLog_Count(),
                 PROP_ALARM_TIME, bsp_time_str,
                 PROP_ALARM_GAS,  (unsigned)FlashLog_LastGas(),
                 PROP_ALARM_PEAK, (unsigned)FlashLog_LastPeak(),
                 PROP_GAS_PPM, (unsigned long)gas_ppm);
        snprintf(cloud_topic, sizeof(cloud_topic),
                 "$oc/devices/%s/sys/properties/report", CLOUD_DEVICE_ID);
        busy = 1;
    }

    /* busy==1：继续推进发布状态机（这一步不能因为有别的发布在进行就跳过，
       否则 pub_state 会永久卡住） */
    {
        uint8_t pr = Cloud_Publish(cloud_topic, cloud_pl);

        if (pr == 1) {
            busy = 0;
            cloud_pub_ok++;
            cloud_pub_fail = 0;
        } else if (pr == 2) {
            busy = 0;
            cloud_pub_fail++;
            UART6_Print("[CLOUD] pub fail\r\n");
            if (cloud_pub_fail >= 3U) {
                UART6_Print("[CLOUD] link dead -> reconnect\r\n");
                cloud_pub_fail = 0;
                cloud_link = 0;
                Cloud_Goto(0);
            }
        }
    }
}

/* 定时重新订阅：模块的订阅偶尔会丢，每 30 秒补一次，成本很低 */
static void Cloud_Resub_Task(void)
{
    static uint32_t resub_t = 0;

    if (pub_state != 0) return;
    if (HAL_GetTick() - resub_t < 30000U) return;
    resub_t = HAL_GetTick();

    snprintf(cloud_cmd, sizeof(cloud_cmd),
             "AT+MQTTSUB=0,\"$oc/devices/%s/sys/commands/#\",1\r\n", CLOUD_DEVICE_ID);
    (void)HAL_UART_Transmit(&huart3, (uint8_t *)cloud_cmd, (uint16_t)strlen(cloud_cmd), 200);
    UART6_Print("[CLOUD] resubscribe\r\n");
}

/* 处理平台下发的命令，并立刻回响应（否则平台 20 秒后报超时） */
static void Cloud_Recv_Task(void)
{
    char *p, *q, *d, *r;
    uint8_t act = 0;

    if (pub_state != 0) return;                   /* 有消息正在发，等它完成 */

    /* 关键：一行的数据是分多次中断进来的，必须等这一行收完再解析，
       否则只能拿到 "+MQTTSUBRECV:0,"$oc/devices/6ae2..." 这种半截内容 */
    if ((HAL_GetTick() - wifi_rx_tick) < 50U) return;
    if (esp8266_cnt == 0) return;

    /* 订阅结果（有些固件是异步返回的）：+MQTTSUB:<link>,<errcode> */
    if (strstr((char *)esp8266_buf, "+MQTTSUB:") != NULL) {
        UART6_Print("[CLOUD] suback:");
        UART6_Print((char *)esp8266_buf);
        UART6_Print("\r\n");
        ESP8266_Clear();
        return;
    }

    p = strstr((char *)esp8266_buf, "+MQTTSUBRECV:");
    if (p == NULL) return;

    UART6_Print("[CLOUD] RX:");
    UART6_Print(p);
    UART6_Print("\r\n");

    q = strchr(p, '"');
    if (q == NULL) { ESP8266_Clear(); return; }
    q++;
    d = strchr(q, '"');
    if (d == NULL) { ESP8266_Clear(); return; }

    /* 从 topic 里取 request_id */
    cloud_uuid[0] = '\0';
    r = strstr(q, "request_id=");
    if ((r != NULL) && (r < d)) {
        uint8_t i = 0;
        r += 11;
        while ((r < d) && (i < (sizeof(cloud_uuid) - 1U))) cloud_uuid[i++] = *r++;
        cloud_uuid[i] = '\0';
    }

    /* 按 command_name 分派：fan / window / alarm，另外保留旧命令 switch */
    {
        char cname[16];
        char val[8];
        uint8_t i;
        char *k;

        cname[0] = '\0';
        k = strstr(p, "\"command_name\":\"");
        if (k != NULL) {
            k += 16;
            i = 0;
            while ((*k != '"') && (*k != '\0') && (i < (sizeof(cname) - 1U))) cname[i++] = *k++;
            cname[i] = '\0';
        }

        /* 参数值：新命令叫 on_off，旧命令叫 switch */
        val[0] = '\0';
        k = strstr(p, "\"on_off\":\"");
        if (k == NULL) k = strstr(p, "\"switch\":\"");
        if (k != NULL) {
            k = strchr(k, ':');
            if (k != NULL) {
                k++;
                if (*k == '"') k++;
                i = 0;
                while ((*k != '"') && (*k != '\0') && (i < (sizeof(val) - 1U))) val[i++] = *k++;
                val[i] = '\0';
            }
        }

        act = (strncmp(val, "on", 2U) == 0) ? 1U
            : ((strncmp(val, "off", 3U) == 0) ? 2U : 0U);

        if (strcmp(cname, "fan") == 0) {
            voice_fan = (act == 1U) ? 1U : 0U;
            UI_Toast((act == 1U) ? "CLOUD: FAN ON" : "CLOUD: FAN OFF");
            UART6_Print((act == 1U) ? "[CLOUD] fan ON\r\n" : "[CLOUD] fan OFF\r\n");
            act = 3U;                              /* 已处理 */
        } else if (strcmp(cname, "window") == 0) {
            if ((act == 2U) && (is_danger != 0)) { /* 危险时不允许远程关窗 */
                UI_Toast("DENIED: GAS!");
                UART6_Print("[CLOUD] window close DENIED (gas)\r\n");
            } else {
                window_target = (act == 1U) ? WINDOW_TRAVEL_STEPS : 0;
                motor_running = 1;
                UI_Toast((act == 1U) ? "CLOUD: WIN OPEN" : "CLOUD: WIN CLOSE");
                UART6_Print("[CLOUD] window OK\r\n");
            }
            act = 3U;
        } else if (strcmp(cname, "alarm") == 0) {
            voice_alarm = (act == 1U) ? 1U : 0U;
            UI_Toast((act == 1U) ? "CLOUD: ALARM ON" : "CLOUD: ALARM OFF");
            UART6_Print((act == 1U) ? "[CLOUD] alarm ON\r\n" : "[CLOUD] alarm OFF\r\n");
            act = 3U;
        }
        /* 其余（含旧的 switch）走下面的兼容逻辑 */
    }

    if (act == 1) {                               /* 旧命令 switch=on：风扇 + 开窗 */
        voice_fan = 1;
        window_target = WINDOW_TRAVEL_STEPS;
        motor_running = 1;
        UI_Toast("CLOUD: ON");
        UART6_Print("[CLOUD] cmd ON\r\n");
    } else if (act == 2) {                        /* 旧命令 switch=off：风扇 + 关窗 */
        voice_fan = 0;
        if (is_danger == 0) { window_target = 0; motor_running = 1; }
        UI_Toast("CLOUD: OFF");
        UART6_Print("[CLOUD] cmd OFF\r\n");
    }

    /* 先把这一行从缓冲里消费掉，避免同一条命令被重复执行；
       注意顺序：必须先清空，再发响应，这样发布用的缓冲偏移才是有效的 */
    ESP8266_Clear();

    if (cloud_uuid[0] != '\0') {
        snprintf(cloud_topic, sizeof(cloud_topic),
                 "$oc/devices/%s/sys/commands/response/request_id=%s",
                 CLOUD_DEVICE_ID, cloud_uuid);
        strcpy(cloud_pl, "{\"result_code\":0}");
        UART6_Print("[CLOUD] resp sending...\r\n");
        (void)Cloud_Publish(cloud_topic, cloud_pl);
    }
}

/* 云端总任务：连接状态机 + 上报 + 收命令 */
void Cloud_Task(void)
{
    uint8_t r;

    if (cloud_link != 0) {
        /* 掉线检测：华为云密码按小时变，整点会被踢下线，这里自动重连 */
        if (strstr((char *)esp8266_buf, "+MQTTDISCONNECTED") != NULL) {
            UART6_Print("[CLOUD] disconnected, reconnecting...\r\n");
            cloud_link = 0;
            Cloud_Goto(2);
            return;
        }
        Cloud_Recv_Task();
        Cloud_Report_Task();
        Cloud_Resub_Task();

        /* 兜底：发布状态机万一卡住超过 5 秒，强制解锁 */
        if ((pub_state != 0) && (HAL_GetTick() - pub_t0 > 5000U)) {
            UART6_Print("[CLOUD] pub state stuck, force reset\r\n");
            pub_state = 0;
        }

        /* 心跳：每 10 秒一行，用来确认串口和链路还活着（日志量很小） */
        {
            static uint32_t hb_t = 0;
            if (HAL_GetTick() - hb_t > 10000U) {
                char hb[40];
                hb_t = HAL_GetTick();
                snprintf(hb, sizeof(hb), "[CLOUD] alive, pub ok=%lu\r\n",
                         (unsigned long)cloud_pub_ok);
                UART6_Print(hb);
            }
        }

        /* 调试转储：把模块主动发来的其它内容（如订阅确认、异常）打出来 */
        if ((pub_state == 0) && (esp8266_cnt > 0) &&
            ((HAL_GetTick() - wifi_rx_tick) > 50U)) {
            if (strstr((char *)esp8266_buf, "+MQTTSUBRECV:") == NULL) {
                UART6_Print("[RAW]");
                UART6_Print((char *)esp8266_buf);
                UART6_Print("\r\n");
                ESP8266_Clear();
            }
        }
        return;
    }

    switch (cloud_step) {
    case 0:                                        /* 探测模块 */
        /* 刚发过 AT+RST：非阻塞地等 2 秒再来。
           这里绝对不能 vTaskDelay——云端任务停 2 秒不说，
           vTaskDelayUntil 之后还会"补跑"，连发几百次状态机。 */
        if (cloud_sub == 1) {
            if (HAL_GetTick() - cloud_t0 < 2000U) break;
            Cloud_Goto(0);
            break;
        }
        r = Cloud_At("AT\r\n", "OK", 800U, 5U);
        if (r == 1) { Cloud_Goto(1); }
        else if (r == 2) {
            /* 模块彻底没反应：硬复位一次，从头发起 */
            UART6_Print("[CLOUD] no module, sending AT+RST\r\n");
            (void)HAL_UART_Transmit(&huart3, (uint8_t *)"AT+RST\r\n", 8, 100);
            ESP8266_Clear();
            cloud_t0 = HAL_GetTick();
            cloud_sub = 1;                        /* 下一次进来走上面的分支等待 */
        }
        break;

    case 1:
        if (cloud_sub == 0) {
            /* 关键：先关掉 AT 回显，否则模块会把命令原样吐回来，
               导致后面的回应匹配到“自己的回显”而误判成功 */
            r = Cloud_At("ATE0\r\n", "OK", 1000U, 3U);
            if (r != 0) { cloud_sub = 1; }
        } else {
            r = Cloud_At("AT+CWMODE=1\r\n", "OK", 1000U, 3U);
            if (r == 1) Cloud_Goto(2);
            else if (r == 2) Cloud_Goto(0);
        }
        break;

    case 2:                                        /* 先问：是不是已经连上热点了 */
        r = Cloud_At("AT+CWJAP?\r\n", "No AP", 2000U, 1U);
        if (r == 1) {
            Cloud_Goto(3);                         /* 没连，去连 */
        } else if (r == 2) {
            if (strstr((char *)esp8266_buf, "+CWJAP:") != NULL) {
                UART6_Print("[CLOUD] already joined AP\r\n");
                Cloud_Goto(4);                     /* 已连，跳过 */
            } else {
                Cloud_Goto(3);
            }
        }
        break;

    case 3:                                        /* 连热点 */
        snprintf(cloud_cmd, sizeof(cloud_cmd), "AT+CWJAP=\"%s\",\"%s\"\r\n",
                 WIFI_NAME, WIFI_PASS);
        r = Cloud_At(cloud_cmd, "GOT IP", 20000U, 3U);
        if (r == 1) { UART6_Print("[CLOUD] wifi ok\r\n"); Cloud_Goto(4); }
        else if (r == 2) Cloud_Goto(0);
        break;

    case 4:                                        /* 配置网络时间(UTC)，等 5 秒同步 */
        if (cloud_sub == 0) {
            r = Cloud_At("AT+CIPSNTPCFG=1,0,\"ntp.aliyun.com\"\r\n", "OK", 2000U, 2U);
            if (r != 0) {
                UART6_Print("[CLOUD] sntp cfg:");
                UART6_Print((char *)esp8266_buf);
                UART6_Print("\r\n");
                cloud_sub = 1;
                cloud_t0 = HAL_GetTick();
            }
        } else {
            if (HAL_GetTick() - cloud_t0 > 5000U) { Cloud_Goto(5); }
        }
        break;

    case 5:                                        /* 取时间并算密码 */
        r = Cloud_At("AT+CIPSNTPTIME?\r\n", "+CIPSNTPTIME:", 3000U, 5U);
        if (r == 1) {
            UART6_Print("[CLOUD] sntp raw:");
            UART6_Print((char *)esp8266_buf);
            UART6_Print("\r\n");
            if (Cloud_ParseTime((char *)esp8266_buf) && Cloud_TimeValid()) {
                Cloud_MakePassword();
                UART6_Print("[CLOUD] ts=");  UART6_Print(cloud_ts);
                UART6_Print(" pwd=");        UART6_Print(cloud_pwd);
                UART6_Print("\r\n");
                cloud_time_try = 0;
                Cloud_Goto(6);
            } else {
                UART6_Print("[CLOUD] time invalid, retry\r\n");
                if (++cloud_time_try >= 10U) {     /* 试 10 次还不行，回去重新检查热点 */
                    cloud_time_try = 0;
                    Cloud_Goto(2);
                } else {
                    Cloud_Goto(5);
                }
            }
        } else if (r == 2) {
            UART6_Print("[CLOUD] sntp no reply\r\n");
            Cloud_Goto(4);
        }
        break;

    case 6:                                        /* 先断开旧连接，再配置账号 */
        if (cloud_sub == 0) {                      /* 断开残留的 MQTT 连接 */
            ESP8266_Clear();
            (void)HAL_UART_Transmit(&huart3, (uint8_t *)"AT+MQTTDISCONN=0\r\n", 19, 100);
            cloud_t0 = HAL_GetTick();
            cloud_sub = 1;
            break;
        }
        if (cloud_sub == 1) {                      /* 清掉旧配置 */
            if (HAL_GetTick() - cloud_t0 < 400U) break;
            ESP8266_Clear();
            (void)HAL_UART_Transmit(&huart3, (uint8_t *)"AT+MQTTCLEAN=0\r\n", 17, 100);
            cloud_t0 = HAL_GetTick();
            cloud_sub = 2;
            break;
        }
        if (cloud_sub == 2) {                      /* 等模块处理完 */
            if (HAL_GetTick() - cloud_t0 < 400U) break;
            ESP8266_Clear();
            cloud_sub = 3;
            break;
        }
        snprintf(cloud_cmd, sizeof(cloud_cmd),
                 "AT+MQTTUSERCFG=0,1,\"%s_0_0_%s\",\"%s\",\"%s\",0,0,\"\"\r\n",
                 CLOUD_DEVICE_ID, cloud_ts, CLOUD_DEVICE_ID, cloud_pwd);
        r = Cloud_At(cloud_cmd, "OK", 2000U, 3U);
        if (r == 1) { UART6_Print("[CLOUD] usercfg ok\r\n"); Cloud_Goto(7); }
        else if (r == 2) {
            UART6_Print("[CLOUD] usercfg fail, raw:");
            UART6_Print((char *)esp8266_buf);
            UART6_Print("\r\n");
            Cloud_Goto(6);
        }
        break;

    case 7:                                        /* 连接华为云 */
        snprintf(cloud_cmd, sizeof(cloud_cmd), "AT+MQTTCONN=0,\"%s\",%s,0\r\n",
                 CLOUD_HOST, CLOUD_PORT);
        r = Cloud_At(cloud_cmd, "+MQTTCONNECTED", 15000U, 2U);
        if (r == 1) { UART6_Print("[CLOUD] mqtt ok\r\n"); Cloud_Goto(8); }
        else if (r == 2) {
            /* 记录失败原因，方便在屏幕上看 */
            cloud_conn_try++;
            UART6_Print("[CLOUD] conn fail, raw:");
            UART6_Print((char *)esp8266_buf);
            UART6_Print("\r\n");
            Cloud_Goto(4);                             /* 重新取时间再试 */
        }
        break;

    case 8:                                        /* 订阅命令主题 */
        if (cloud_sub == 0) {                      /* 连上后稍等一下再订阅，模块需要时间就绪 */
            cloud_t0 = HAL_GetTick();
            cloud_sub = 1;
            break;
        }
        if (cloud_sub == 1) {
            if (HAL_GetTick() - cloud_t0 < 800U) break;
            ESP8266_Clear();
            snprintf(cloud_cmd, sizeof(cloud_cmd),
                     "AT+MQTTSUB=0,\"$oc/devices/%s/sys/commands/#\",1\r\n", CLOUD_DEVICE_ID);
            UART6_Print("[CLOUD] sub cmd:");
            UART6_Print(cloud_cmd);
            cloud_sub = 2;
            break;
        }
        /* 注意：这个 AT 固件订阅成功只回 OK，不返回 +MQTTSUB 事件 */
        r = Cloud_At(cloud_cmd, "OK", 5000U, 3U);
        if (r == 1) {
            cloud_link = 1;
            cloud_report_t = 0;
            UART6_Print("[CLOUD] subscribed, online\r\n");
        } else if (r == 2) {
            UART6_Print("[CLOUD] sub fail, raw:");
            UART6_Print((char *)esp8266_buf);
            UART6_Print("\r\n");

            /* 诊断：换一个超短 topic 再订阅一次，
               用来判断是不是这个固件的 topic 长度上限导致失败 */
            r = Cloud_At("AT+MQTTSUB=0,\"t\",0\r\n", "+MQTTSUB", 3000U, 1U);
            if (r == 1) {
                UART6_Print("[CLOUD] SHORT TOPIC OK -> long topic rejected (length limit)\r\n");
            } else {
                UART6_Print("[CLOUD] SHORT TOPIC ALSO FAIL -> not a length issue\r\n");
            }

            Cloud_Goto(6);                         /* 回到"断开+重配账号" */
        }
        break;

    default:
        Cloud_Goto(0);
        break;
    }
}

// ----------------- 8. 屏幕任务 -----------------

/* 新增：语音任务处理函数
 * 命令编号与天问积木一一对应：
 *   1=打开窗户  2=关闭窗户  3=打开风扇  4=关闭风扇
 *   5=关闭燃气  6=打开警报  7=解除警报  8=停止(撤销所有语音强制)
 * 安全原则：语音只能“往安全方向”覆盖，危险状态下拒绝关窗/关风扇/解除警报
 */
