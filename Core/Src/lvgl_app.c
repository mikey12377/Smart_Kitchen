/**
 * @file    lvgl_app.c
 * @brief   LVGL v8 应用层：lv_init / 显示 / 触摸 / 两个页面（控制 + 数据）
 *
 * 配色（深色 + 蓝绿点缀）：
 *   背景渐变  0x0C141C → 0x18293A
 *   卡片      0x16232F（带 12px 阴影）
 *   行卡片    0x1C2C3A
 *   主文字    0xF2F6FA   次要文字 0x7C93A8
 *   强调色    0x2E7DD1（标签页、开关）
 *   正常      0x35C46A   危险     0xFF5252
 *
 * 界面结构（240x320 竖屏，顶部 38px 是标签栏）：
 *
 *   Control 页                          Data 页
 *   ┌────────────────────┐             ┌────────────────────┐
 *   │ [Control] [ Data ] │             │ [Control] [ Data ] │
 *   │ ▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │  强调色细条  │ ▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔ │
 *   │ ✓ SAFE   Gas 489   │  状态胶囊   │ ✓ SAFE   Gas 489   │
 *   │ ┌────────────────┐ │             │ ┌────────────────┐ │
 *   │ │ Alarm      [●] │ │             │ │      ╱╲        │ │
 *   │ │ Fan        [●] │ │             │ │  ╱╲╱  ╲╱╲     │ │
 *   │ │ Gas        [●] │ │             │ │ ╱         ╲___ │ │
 *   │ │ Window     [○] │ │             │ └────────────────┘ │
 *   │ └────────────────┘ │             │ peak:1200 base:500 │
 *   │ FAN:0 VALVE:0 WIN:0│             │ thr:1000  1s/point │
 *   │ ⌁ Cloud: Linking   │             └────────────────────┘
 *   └────────────────────┘
 *
 * 开关直接写 voice_alarm / voice_fan / voice_valve_off / window_target ——
 * 和语音模块走的是同一批全局量，所以语音和触摸完全等价；
 * 开关显示的是"实际生效状态"，气体危险时会被强制跳到 ON。
 */

#include "lvgl_app.h"
#include "backlight.h"

#include "FreeRTOS.h"
#include "task.h"

#include "lvgl.h"
#include "lv_port_disp_template.h"
#include "ft6336.h"
#include "main.h"
#include "bsp.h"
#include "sensor.h"
#include "app_state.h"
#include "app_config.h"

#include <stdio.h>

/* ---------------- 配色 ---------------- */
#define COL_BG1        0xF7FBFFU
#define COL_BG2        0xD9ECFFU
#define COL_CARD       0xFFFFFFU
#define COL_ROW        0xF1F7FDU
#define COL_LINE       0xCFE0EEU
#define COL_TEXT       0x102A43U
#define COL_DIM        0x5B7893U
#define COL_ACCENT     0x1E88E5U
#define COL_OK         0x12B76AU
#define COL_WARN       0xE53935U
#define COL_PILL_OK    0xE2F8ECU
#define COL_PILL_WARN  0xFFE3E1U

/* ---------------- 内部状态 ---------------- */
static uint8_t  s_inited = 0;
static uint32_t s_last_tick = 0;

/* ---------------- 控制页对象 ---------------- */
enum { SW_ALARM = 0, SW_FAN, SW_GAS, SW_WINDOW, SW_NUM };

static lv_obj_t * s_sw[SW_NUM];
static lv_obj_t * s_pill;           /* 状态胶囊（背景随危险状态变色） */
static lv_obj_t * s_status;         /* ✓ SAFE   Gas 489 */
static lv_obj_t * s_outputs;
static lv_obj_t * s_cloud;

/* ---------------- 数据页对象 ---------------- */
static lv_obj_t * s_pill2;
static lv_obj_t * s_big_val;
static lv_obj_t * s_chart;
static lv_chart_series_t * s_ser_gas;
static lv_chart_series_t * s_ser_thr;
static lv_obj_t * s_stats;

/* 底部消息条：替代原来 OLED 上的提示（校准结果、语音/云端反馈等） */
static lv_obj_t * s_toast;
static uint32_t   s_toast_until = 0;

/* 跨任务安全：别的任务只把文字写进这个缓冲并置标志，
   真正的 LVGL 调用由 GUI 任务在 ui_refresh_cb 里完成 ——
   LVGL 不是线程安全的，不能在非 GUI 任务里直接调它的 API。 */
static char             s_toast_buf[32];
static volatile uint8_t s_toast_pending = 0;
#define TOAST_MS   2000U

#define CHART_POINTS        60
#define CHART_SAMPLE_MS     1000U

/* ---------------------------------------------------------------- */
static void style_card(lv_obj_t * obj)
{
    lv_obj_set_style_bg_color(obj, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(COL_LINE), 0);
    lv_obj_set_style_radius(obj, 10, 0);
    lv_obj_set_style_shadow_width(obj, 12, 0);
    lv_obj_set_style_shadow_color(obj, lv_color_hex(0x9FB6C9), 0);
    lv_obj_set_style_shadow_opa(obj, LV_OPA_20, 0);
    lv_obj_set_style_shadow_ofs_y(obj, 3, 0);
    lv_obj_set_style_pad_all(obj, 6, 0);
}

/* ---------------------------------------------------------------------------
 *  底部消息条：替代原来 OLED 上的提示（校准结果、语音/云端反馈等）
 *  挂在系统层（lv_layer_sys）上，所以切到哪个标签页都能看到；
 *  不接收触摸，不会挡住下面的开关。
 * ------------------------------------------------------------------------- */
static void toast_create(void)
{
    s_toast = lv_label_create(lv_layer_sys());
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_clear_flag(s_toast, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(0x102A43), 0);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_toast, 1, 0);
    lv_obj_set_style_border_color(s_toast, lv_color_hex(COL_ACCENT), 0);
    lv_obj_set_style_radius(s_toast, 10, 0);
    lv_obj_set_style_pad_all(s_toast, 6, 0);
    lv_obj_set_style_text_color(s_toast, lv_color_hex(0xFFD24A), 0);
    lv_obj_align(s_toast, LV_ALIGN_BOTTOM_MID, 0, -6);
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
}

/* 对外接口：任意任务都可以调用。
 * 注意：这里【不碰 LVGL】，只把文字拷进缓冲并置标志，
 * 由 GUI 任务的 ui_refresh_cb() 真正更新界面。 */
void UI_Toast(const char *msg)
{
    uint8_t i;

    if (msg == NULL) {
        return;
    }

    taskENTER_CRITICAL();
    for (i = 0; (i < (sizeof(s_toast_buf) - 1U)) && (msg[i] != '\0'); i++) {
        s_toast_buf[i] = msg[i];
    }
    s_toast_buf[i] = '\0';
    s_toast_pending = 1U;
    taskEXIT_CRITICAL();
}

/* 换掉上面的写法：直接返回 pill 指针 */
static lv_obj_t * make_pill(lv_obj_t * page, lv_obj_t ** out_label)
{
    lv_obj_t * pill = lv_obj_create(page);
    lv_obj_t * lbl;

    lv_obj_set_size(pill, 224, 30);
    lv_obj_align(pill, LV_ALIGN_TOP_MID, 0, 2);
    lv_obj_set_style_bg_color(pill, lv_color_hex(COL_PILL_OK), 0);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill, 1, 0);
    lv_obj_set_style_border_color(pill, lv_color_hex(COL_OK), 0);
    lv_obj_set_style_radius(pill, 15, 0);
    lv_obj_set_style_pad_all(pill, 0, 0);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE);

    lbl = lv_label_create(pill);
    lv_label_set_text(lbl, LV_SYMBOL_OK "  SAFE");
    lv_obj_set_style_text_color(lbl, lv_color_hex(COL_TEXT), 0);
    lv_obj_center(lbl);

    *out_label = lbl;
    return pill;
}

/* 顶部一条 2px 的强调色细条 */
static void make_accent_bar(lv_obj_t * page)
{
    lv_obj_t * bar = lv_obj_create(page);
    lv_obj_set_size(bar, 224, 2);
    lv_obj_align(bar, LV_ALIGN_TOP_MID, 0, -2);
    lv_obj_set_style_bg_color(bar, lv_color_hex(COL_ACCENT), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_80, 0);
    lv_obj_set_style_border_width(bar, 0, 0);
    lv_obj_set_style_radius(bar, 1, 0);
    lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
}

/* ---------------------------------------------------------------- */
static void touch_read_cb(lv_indev_drv_t * drv, lv_indev_data_t * data)
{
    FT6336_TouchPointType tp = FT6336_scan();

    if((tp.touch_count > 0U) && (tp.tp[0].status == 1U)) {
        data->point.x = (lv_coord_t)tp.tp[0].x;
        data->point.y = (lv_coord_t)tp.tp[0].y;
        data->state   = LV_INDEV_STATE_PR;

        Backlight_NotifyTouch();   /* 有人点屏就恢复全亮，并重置降亮计时 */
    }
    else {
        data->state   = LV_INDEV_STATE_REL;
    }
    (void)drv;
}

/* ---------------------------------------------------------------- */
static void sw_event_cb(lv_event_t * e)
{
    lv_obj_t * sw = lv_event_get_target(e);
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    uint8_t on = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1U : 0U;

    switch(id) {
        case SW_ALARM:
            voice_alarm = on;
            UART6_Print(on ? "[UI] alarm ON\r\n" : "[UI] alarm OFF\r\n");
            break;
        case SW_FAN:
            voice_fan = on;
            UART6_Print(on ? "[UI] fan ON\r\n" : "[UI] fan OFF\r\n");
            break;
        case SW_GAS:
            voice_valve_off = (on != 0U) ? 0U : 1U;
            UART6_Print(on ? "[UI] gas valve OPEN\r\n" : "[UI] gas valve CUT\r\n");
            break;
        case SW_WINDOW:
            window_target = (on != 0U) ? WINDOW_TRAVEL_STEPS : 0;
            motor_running = 1;
            UART6_Print(on ? "[UI] window OPEN\r\n" : "[UI] window CLOSE\r\n");
            break;
        default:
            break;
    }
}

static void ui_switch_set(int id, uint8_t on)
{
    if((id < 0) || (id >= (int)SW_NUM) || (s_sw[id] == NULL)) return;

    if(on != 0U) lv_obj_add_state(s_sw[id], LV_STATE_CHECKED);
    else         lv_obj_clear_state(s_sw[id], LV_STATE_CHECKED);
}

/* 一行：小卡片 + 标签 + 开关 */
static void make_row(lv_obj_t * parent, const char * text, int id)
{
    lv_obj_t * row = lv_obj_create(parent);
    lv_obj_t * lbl;
    lv_obj_t * sw;

    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_height(row, 40);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(row, lv_color_hex(COL_ROW), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_radius(row, 8, 0);
    lv_obj_set_style_pad_left(row, 10, 0);
    lv_obj_set_style_pad_right(row, 8, 0);
    lv_obj_set_style_pad_column(row, 6, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lbl = lv_label_create(row);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, lv_color_hex(COL_TEXT), 0);

    sw = lv_switch_create(row);
    lv_obj_set_size(sw, 46, 24);
    /* 开关配色：关=深灰蓝，开=绿色 */
    lv_obj_set_style_bg_color(sw, lv_color_hex(0xC9D9E7), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, lv_color_hex(0xAFC4D6), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sw, lv_color_hex(COL_OK), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, lv_color_hex(0xFFFFFF), LV_PART_KNOB);
    lv_obj_set_style_border_width(sw, 1, LV_PART_KNOB);
    lv_obj_set_style_border_color(sw, lv_color_hex(COL_LINE), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_add_event_cb(sw, sw_event_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)id);

    s_sw[id] = sw;
}

/* ---------------------------------------------------------------- */
/* 300ms：数值、输出、开关状态 */
static void ui_refresh_cb(lv_timer_t * t)
{
    char buf[56];
    uint32_t thr = gas_safe_baseline + GAS_ALARM_DELTA;
    uint32_t ppm = Gas_AdcToPpm(gas_adc_value, gas_safe_baseline);
    const char *sym = (is_danger != 0U) ? LV_SYMBOL_WARNING : LV_SYMBOL_OK;

    (void)t;

    Backlight_Task();   /* 无人操作 30s 降亮；报警时强制全亮 */

    /* ---- 控制页 ---- */
    (void)snprintf(buf, sizeof(buf), "%s  %s    Gas %lu ppm", sym,
                   (is_danger != 0U) ? "DANGER" : "SAFE",
                   (unsigned long)ppm);
    lv_label_set_text(s_status, buf);
    lv_obj_set_style_bg_color(s_pill, lv_color_hex((is_danger != 0U) ? COL_PILL_WARN : COL_PILL_OK), 0);
    lv_obj_set_style_border_color(s_pill, lv_color_hex((is_danger != 0U) ? COL_WARN : COL_OK), 0);

    (void)snprintf(buf, sizeof(buf), "FAN %u   VALVE %u   WIN %ld",
                   (unsigned)fan_out, (unsigned)valve_shut, (long)window_pos);
    lv_label_set_text(s_outputs, buf);

    lv_label_set_text(s_cloud, (cloud_link != 0U) ? (LV_SYMBOL_WIFI "  Cloud: Online")
                                                  : (LV_SYMBOL_WIFI "  Cloud: Linking"));

    ui_switch_set(SW_ALARM,  (alarm_out != 0U)  ? 1U : 0U);
    ui_switch_set(SW_FAN,    (fan_out != 0U)    ? 1U : 0U);
    ui_switch_set(SW_GAS,    (valve_shut == 0U) ? 1U : 0U);
    ui_switch_set(SW_WINDOW, (window_target != 0) ? 1U : 0U);

    /* ---- 数据页 ---- */
    (void)snprintf(buf, sizeof(buf), "%s  %s    Gas %lu ppm", sym,
                   (is_danger != 0U) ? "DANGER" : "SAFE",
                   (unsigned long)ppm);
    lv_label_set_text(s_big_val, buf);
    lv_obj_set_style_bg_color(s_pill2, lv_color_hex((is_danger != 0U) ? COL_PILL_WARN : COL_PILL_OK), 0);
    lv_obj_set_style_border_color(s_pill2, lv_color_hex((is_danger != 0U) ? COL_WARN : COL_OK), 0);

    /* ① 有别的任务要求显示消息 → 在这里（GUI 任务里）真正更新 LVGL */
    if ((s_toast != NULL) && (s_toast_pending != 0U)) {
        s_toast_pending = 0U;
        lv_label_set_text(s_toast, s_toast_buf);
        lv_obj_clear_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_toast);
        s_toast_until = lv_tick_get() + TOAST_MS;
    }

    /* ② 到期自动隐藏 */
    if ((s_toast != NULL) && !lv_obj_has_flag(s_toast, LV_OBJ_FLAG_HIDDEN) &&
        (lv_tick_get() > s_toast_until)) {
        lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    }

    (void)snprintf(buf, sizeof(buf), "peak %lu  base %lu  thr %lu ppm",
                   (unsigned long)Gas_AdcToPpm(gas_max, gas_safe_baseline),
                   (unsigned long)Gas_AdcToPpm(gas_safe_baseline, gas_safe_baseline),
                   (unsigned long)Gas_AdcToPpm(thr, gas_safe_baseline));
    lv_label_set_text(s_stats, buf);
}

/* 1s：往折线图推一个点 */
static void chart_timer_cb(lv_timer_t * t)
{
    uint32_t thr = gas_safe_baseline + GAS_ALARM_DELTA;
    uint32_t ppm, ppm_thr;
    lv_coord_t hi;

    (void)t;

    ppm     = Gas_AdcToPpm(gas_adc_value, gas_safe_baseline);
    ppm_thr = Gas_AdcToPpm(thr, gas_safe_baseline);

    hi = (lv_coord_t)((ppm > ppm_thr) ? (ppm + ppm / 5U) : (ppm_thr + ppm_thr / 5U));
    if (hi < 1500) hi = 1500;
    lv_chart_set_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, 0, hi);

    lv_chart_set_next_value(s_chart, s_ser_gas, (lv_coord_t)ppm);
    lv_chart_set_next_value(s_chart, s_ser_thr, (lv_coord_t)ppm_thr);
}

/* ---------------------------------------------------------------- */
static void build_control_tab(lv_obj_t * page)
{
    lv_obj_t * panel;

    lv_obj_set_style_pad_all(page, 4, 0);
    lv_obj_set_style_pad_top(page, 8, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, 0);

    make_accent_bar(page);
    s_pill = make_pill(page, &s_status);

    panel = lv_obj_create(page);
    lv_obj_set_size(panel, 224, 178);
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, 40);
    style_card(panel);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(panel, 2, 0);

    make_row(panel, "Alarm",  SW_ALARM);
    make_row(panel, "Fan",    SW_FAN);
    make_row(panel, "Gas",    SW_GAS);
    make_row(panel, "Window", SW_WINDOW);

    s_outputs = lv_label_create(page);
    lv_label_set_text(s_outputs, "FAN 0   VALVE 0   WIN 0");
    lv_obj_set_style_text_color(s_outputs, lv_color_hex(COL_DIM), 0);
    lv_obj_align(s_outputs, LV_ALIGN_TOP_MID, 0, 226);

    s_cloud = lv_label_create(page);
    lv_label_set_text(s_cloud, LV_SYMBOL_WIFI "  Cloud: Linking");
    lv_obj_set_style_text_color(s_cloud, lv_color_hex(COL_DIM), 0);
    lv_obj_align(s_cloud, LV_ALIGN_TOP_MID, 0, 248);
}

static void build_data_tab(lv_obj_t * page)
{
    lv_obj_t * hint;
    uint8_t i;

    lv_obj_set_style_pad_all(page, 4, 0);
    lv_obj_set_style_pad_top(page, 8, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, 0);

    make_accent_bar(page);
    s_pill2 = make_pill(page, &s_big_val);

    s_chart = lv_chart_create(page);
    lv_obj_set_size(s_chart, 224, 150);
    lv_obj_align(s_chart, LV_ALIGN_TOP_MID, 0, 40);
    lv_chart_set_type(s_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_chart, CHART_POINTS);
    lv_chart_set_range(s_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 3000);
    lv_chart_set_div_line_count(s_chart, 4, 0);
    lv_chart_set_update_mode(s_chart, LV_CHART_UPDATE_MODE_SHIFT);

    lv_obj_set_style_bg_color(s_chart, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_bg_opa(s_chart, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_chart, 1, 0);
    lv_obj_set_style_border_color(s_chart, lv_color_hex(COL_LINE), 0);
    lv_obj_set_style_radius(s_chart, 10, 0);
    lv_obj_set_style_pad_all(s_chart, 4, 0);
    /* 网格线（LV_PART_MAIN 的 line 属性） */
    lv_obj_set_style_line_width(s_chart, 1, LV_PART_MAIN);
    lv_obj_set_style_line_color(s_chart, lv_color_hex(0xD5E3EF), LV_PART_MAIN);
    lv_obj_set_style_line_opa(s_chart, LV_OPA_70, LV_PART_MAIN);
    /* 曲线（LV_PART_ITEMS 的 line 属性） */
    lv_obj_set_style_line_width(s_chart, 3, LV_PART_ITEMS);
    lv_obj_set_style_size(s_chart, 0, LV_PART_INDICATOR);

    s_ser_gas = lv_chart_add_series(s_chart, lv_color_hex(COL_OK), LV_CHART_AXIS_PRIMARY_Y);
    s_ser_thr = lv_chart_add_series(s_chart, lv_color_hex(COL_WARN), LV_CHART_AXIS_PRIMARY_Y);

    for(i = 0; i < CHART_POINTS; i++) {
        lv_chart_set_next_value(s_chart, s_ser_gas, 0);
        lv_chart_set_next_value(s_chart, s_ser_thr, 0);
    }

    s_stats = lv_label_create(page);
    lv_label_set_text(s_stats, "peak 0    base 300    thr 800");
    lv_obj_set_style_text_color(s_stats, lv_color_hex(COL_DIM), 0);
    lv_obj_align(s_stats, LV_ALIGN_TOP_MID, 0, 196);

    hint = lv_label_create(page);
    lv_label_set_text(hint, "green: gas(ppm)   red: threshold");
    lv_obj_set_style_text_color(hint, lv_color_hex(0x6B8299), 0);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 218);
}

static void build_ui(void)
{
    lv_obj_t * scr = lv_scr_act();
    lv_obj_t * tv;
    lv_obj_t * btns;
    lv_obj_t * tab_ctrl;
    lv_obj_t * tab_data;

    /* 背景：竖直渐变 */
    lv_obj_set_style_bg_color(scr, lv_color_hex(COL_BG1), 0);
    lv_obj_set_style_bg_grad_color(scr, lv_color_hex(COL_BG2), 0);
    lv_obj_set_style_bg_grad_dir(scr, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    tv = lv_tabview_create(scr, LV_DIR_TOP, 38);
    lv_obj_set_style_bg_color(tv, lv_color_hex(COL_BG1), 0);
    lv_obj_set_style_bg_opa(tv, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(tv, 0, 0);
    lv_obj_set_style_pad_all(tv, 0, 0);

    /* 标签栏：深色底 + 选中的标签用强调色 */
    btns = lv_tabview_get_tab_btns(tv);
    lv_obj_set_style_bg_color(btns, lv_color_hex(0xE9F2FA), 0);
    lv_obj_set_style_bg_opa(btns, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(btns, lv_color_hex(0x4A6880), 0);
    lv_obj_set_style_bg_color(btns, lv_color_hex(COL_ACCENT), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(btns, lv_color_hex(0xFFFFFF), LV_PART_ITEMS | LV_STATE_CHECKED);

    toast_create();

    tab_ctrl = lv_tabview_add_tab(tv, "Control");
    tab_data = lv_tabview_add_tab(tv, "Data");

    build_control_tab(tab_ctrl);
    build_data_tab(tab_data);

    lv_timer_create(ui_refresh_cb, 300, NULL);
    lv_timer_create(chart_timer_cb, CHART_SAMPLE_MS, NULL);

    ui_refresh_cb(NULL);
    chart_timer_cb(NULL);
}

/* ---------------------------------------------------------------- */
int LVGL_App_Init(void)
{
    static lv_indev_drv_t indev_drv;

    lv_init();
    lv_port_disp_init();

    lv_indev_drv_init(&indev_drv);
    indev_drv.type    = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = touch_read_cb;
    lv_indev_drv_register(&indev_drv);

    build_ui();

    s_last_tick = HAL_GetTick();
    s_inited = 1U;

    UART6_Print("[LVGL] init done\r\n");
    return 0;
}

/* ---------------------------------------------------------------- */
void LVGL_Task(void)
{
    uint32_t now;

    if(s_inited == 0U) {
        return;
    }

    now = HAL_GetTick();
    lv_tick_inc(now - s_last_tick);
    s_last_tick = now;

#if LVGL_DIAG
    {
        static uint32_t diag_t = 0;
        if ((diag_t == 0U) || ((HAL_GetTick() - diag_t) >= 5000U)) {
            lv_mem_monitor_t mon;
            char b[96];
            diag_t = HAL_GetTick();
            lv_mem_monitor(&mon);
            (void)snprintf(b, sizeof(b),
                           "[DIAG] lvmem free=%u frag=%u%% gui_stack=%u\r\n",
                           (unsigned)mon.free_size,
                           (unsigned)mon.frag_pct,
                           (unsigned)uxTaskGetStackHighWaterMark(NULL));
            UART6_Print(b);
        }
    }
#endif

    (void)lv_timer_handler();
}
