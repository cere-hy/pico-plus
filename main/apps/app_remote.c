/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：34 批阶段 3 —— 纯按键遥控页（app_remote）。
 *
 * 进页：首页快捷层第 5 个钮（框选 UI_QUICK_BOX）。首页 desc 的 on_quick_box 设
 * request_app 后返回 APP_REDRAW_NONE，由主循环切页；本页 enter_full=true，进入时
 * 一次 GC16 全刷，之后按键只重画提示行（APP_REDRAW_PAGE）。
 *
 * 本页只做三件事：画 9 个基线键、命中即经 remote_input_emit() 发 24 B 遥控帧、
 * 链路断开 30 s 自动回首页。发射收口在一个函数里，体感批只改那一层的输入源。
 * 不做长按连发、不做方向/档位编码（param 恒 0，面板定稿后追加）。
 *
 * 为什么 30 s 用 push_sink_link_up()：它答的是「有连接且对端已订阅 STATUS」。
 * 只判连接会让「连上但没订阅」的假在线页一直挂着；订阅态才是能发帧的真条件。
 *
 * English: pure-key remote page. Entered from the home quick layer's 5th button
 * (box-select slot). Paints nine baseline keys, emits a 24 B frame per tap, and
 * returns home after 30 s without a subscribed link. No repeat, no direction or
 * volume-step encoding yet (param stays 0 until the panel is frozen).
 */

#include <stdio.h>

#include "app.h"
#include "esp_log.h"
#include "push_sink.h"
#include "remote_evt.h"
#include "ui_kit.h"

#define TAG "app_remote"

#define RM_COLS 3
#define RM_ROWS 3
#define RM_GAP 16
#define RM_KEY_H 140
#define RM_IDLE_MS 30000

typedef struct {
    uint8_t ev;
    const char* label;
} rm_key_t;

/// 事件号与文案一一对应（1..9 基线冻结，见 remote_evt.h）。顺序即屏上顺序。
static const rm_key_t k_keys[RM_ROWS * RM_COLS] = {
    {REMOTE_EV_PREV, "上一 Prev"},
    {REMOTE_EV_PLAY, "播放 Play"},
    {REMOTE_EV_NEXT, "下一 Next"},
    {REMOTE_EV_VOL_UP, "音量+ Vol+"},
    {REMOTE_EV_HOME, "主页 Home"},
    {REMOTE_EV_VOL_DOWN, "音量- Vol-"},
    {REMOTE_EV_PAGE, "翻页 Page"},
    {REMOTE_EV_BACK, "返回 Back"},
    {REMOTE_EV_PAUSE, "暂停 Pause"},
};

/// 底栏提示行（tap 结果 / 默认说明）。
static char s_hint_buf[64] = "点按发送；无订阅链路 30 秒后退回首页";

/// 首页 desc 的同名符号（app_dashboard.c 定义）；本页只做「回首页」一处引用。
extern const app_desc_t app_dashboard;
static int64_t s_idle_ms;

static EpdRect key_rect(int idx) {
    const int cw = (ui_w() - 2 * UI_MARGIN - (RM_COLS - 1) * RM_GAP) / RM_COLS;
    const int x = UI_MARGIN + (idx % RM_COLS) * (cw + RM_GAP);
    const int y = UI_CONTENT_TOP + 24 + (idx / RM_COLS) * (RM_KEY_H + RM_GAP);
    return (EpdRect){.x = x, .y = y, .width = cw, .height = RM_KEY_H};
}

/**
 * 输入抽象层（34 批续）：按键回调与发射之间的唯一接缝。
 *
 * 本批只有按键一个输入源，函数体就是一次转发；体感批把陀螺仪判定接到这里，
 * 9 个键的调用点一个都不用改。**唯一**允许直调 push_sink_remote_evt_send 的地方
 * 是本函数——其它位置出现直调即视为绕过抽象层（验收判据）。
 *
 * English: single seam between input sources and the emitter. The motion batch will
 * hook the gyro decision here without touching any key call site.
 */
static bool remote_input_emit(uint8_t event) {
    return push_sink_remote_evt_send(event);
}

static void render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    ui_draw_header(fb, "遥控 Remote", "纯按键 · 基线 1..9");
    for (int i = 0; i < RM_ROWS * RM_COLS; ++i) {
        ui_draw_button(fb, key_rect(i), k_keys[i].label, false);
    }
    const int hint_y = UI_CONTENT_TOP + 24 + RM_ROWS * (RM_KEY_H + RM_GAP) + 8;
    ui_text(fb, UI_MARGIN, hint_y, UI_PX_CAPTION, s_hint_buf, EPD_DRAW_ALIGN_LEFT, false);
}

static app_redraw_t on_touch(app_ctx_t* ctx, const cst836u_touch_t* touch) {
    (void)ctx;
    for (int i = 0; i < RM_ROWS * RM_COLS; ++i) {
        if (!ui_rect_hit(key_rect(i), touch->x, touch->y)) continue;
        const bool sent = remote_input_emit(k_keys[i].ev);
        snprintf(s_hint_buf, sizeof(s_hint_buf), "%s → %s (event=%u)",
                 k_keys[i].label, sent ? "sent" : "not sent", (unsigned)k_keys[i].ev);
        // 与固件 REMOTE_EVT 日志、APK 入口锚三方对账用的同一组值。
        ESP_LOGI(TAG, "tap event=%u sent=%d", (unsigned)k_keys[i].ev, sent ? 1 : 0);
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static void on_enter(app_ctx_t* ctx) {
    (void)ctx;
    s_idle_ms = 0;
    snprintf(s_hint_buf, sizeof(s_hint_buf), "%s", "点按发送；无订阅链路 30 秒后退回首页");
}

static app_redraw_t on_tick(app_ctx_t* ctx) {
    if (push_sink_link_up()) {
        s_idle_ms = 0;
        return APP_REDRAW_NONE;
    }
    if (s_idle_ms == 0) {
        s_idle_ms = ctx->now_ms;
        return APP_REDRAW_NONE;
    }
    if (ctx->now_ms - s_idle_ms < RM_IDLE_MS) return APP_REDRAW_NONE;
    s_idle_ms = 0;
    ESP_LOGI(TAG, "idle %d ms without subscribed link, back to home", RM_IDLE_MS);
    ctx->request_app = &app_dashboard;
    return APP_REDRAW_FULL;
}

const app_desc_t app_remote = {
    .title = "遥控 Remote",
    .detail = "纯按键遥控 Key remote",
    .enter_full = true,
    .render = render,
    .on_enter = on_enter,
    .on_tick = on_tick,
    .on_touch = on_touch,
};
