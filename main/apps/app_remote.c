/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：35 批 —— 纯按键遥控页（app_remote），遥控体验修正件。
 *
 * 进页：首页快捷层第 5 个钮（框选 UI_QUICK_BOX）。进入时一次 GC16 全刷，之后只有
 * 状态区变化（等待 → 已连接 → 接收中）才走页面刷，按键只重画提示行。
 *
 * 本页做四件事：
 *  ① 进页即补链路：没有订阅链路就 push_sink_arm() 拉起广播，状态区明说「等待手机
 *     连接…」；手机连上后 on_tick 自行刷新为「已连接」，无需退页重进。
 *  ② 按键不静默失败：链路未就绪时 push_sink 侧本来就会打 `REMOTE_EVT drop ...
 *     not_ready`，本页再补一行 `tap ... not_ready` 并把原因写在状态区。
 *  ③ 壁纸/文件推送期间不退出、不弹窗：状态区显示「正在接收…」，遥控帧照发。
 *  ④ 底部常驻退出路径提示。**不拦截物理下键**：功能菜单是全局导航，拦了会挡掉
 *     Books/Files/Settings/Images。
 *
 * 壁纸上屏（35 批前置 3，甲路线）：本页**不碰**壁纸落盘旗，也不改 app_loop 的
 * 无条件消费。实测该消费只写 NVS（路径 + 锁屏样式），全链无 display_* 调用，
 * ui_wallpaper_prepare_lock() 只在 sleep.c 里被调用——壁纸只在下次锁屏绘制时才
 * 上屏，遥控页画面因此不可能被覆盖。故 15 件冻结件零改动。
 *
 * English: pure-key remote page, 35th batch. Arms the push link on entry, refreshes
 * the status line when the phone connects, never fails a tap silently, keeps
 * running while a wallpaper transfer is in flight, and states the exit path at the
 * bottom. It does not touch the wallpaper flag: the existing consumer only writes
 * NVS settings, and the wallpaper is painted solely when the lock screen is drawn,
 * so the page cannot be overwritten (the 15 frozen files stay untouched).
 */

#include <stdio.h>
#include <string.h>

#include "app.h"
#include "esp_log.h"
#include "push_sink.h"
#include "remote_evt.h"
#include "settings.h"
#include "ui_kit.h"

#define TAG "app_remote"

#define RM_COLS 3
#define RM_ROWS 3
#define RM_GAP 22
#define RM_KEY_H 184
#define RM_STATUS_H 158
#define RM_IDLE_MS 30000
/// 进页补链路的窗口。30 min 与组件默认窗口同量级：窗口太短会在长会话中途断开
/// 已连接的手机（push_session 在 CONNECTED 态也看窗口到期），太长则离开页面后
/// 靠 on_exit 收摊。到窗口仍未连上时 on_tick 会再补一次（10 s 节流）。
#define RM_ARM_WINDOW_MS 1800000u
#define RM_REARM_MS 10000

typedef struct {
    uint8_t ev;
    const char* cn;
    const char* en;
} rm_key_t;

/// 事件号与文案一一对应（1..9 基线冻结，见 remote_evt.h）。顺序即屏上顺序。
static const rm_key_t k_keys[RM_ROWS * RM_COLS] = {
    {REMOTE_EV_PREV, "上一", "PREV"},
    {REMOTE_EV_PLAY, "播放", "PLAY"},
    {REMOTE_EV_NEXT, "下一", "NEXT"},
    {REMOTE_EV_VOL_UP, "音量+", "VOL+"},
    {REMOTE_EV_HOME, "主页", "HOME"},
    {REMOTE_EV_VOL_DOWN, "音量-", "VOL-"},
    {REMOTE_EV_PAGE, "翻页", "PAGE"},
    {REMOTE_EV_BACK, "返回", "BACK"},
    {REMOTE_EV_PAUSE, "暂停", "PAUSE"},
};

/// 链路展示态。WAIT 与 BLE_OFF 分开：后者不是「手机没来」，是根本没法广播。
typedef enum {
    RM_LINK_WAIT = 0,
    RM_LINK_UP,
    RM_LINK_XFER,
    RM_LINK_BLE_OFF,
} rm_link_t;

/// 首页 desc 的同名符号（app_dashboard.c 定义）；本页只做「回首页」一处引用。
extern const app_desc_t app_dashboard;

/// 按键下方提示行（tap 结果 / 默认说明）。
static char s_hint_buf[64] = "点按发送；无订阅链路 30 秒后退回首页";
static int64_t s_idle_ms;
static int64_t s_last_arm_ms;
static rm_link_t s_link = RM_LINK_WAIT;
/// 本次进页是否由本页拉起的广播。只有「自己开的」才由 on_exit 收摊，
/// 从推送页带着链路进来时不得把别人的会话掐掉。
static bool s_armed_by_page;
/// 本次进页补链路失败（电量不足 / 组件拒绝）。UI 不能继续写「已开始广播」。
static bool s_arm_failed;

/* ---- 版式 ---- */

static int rm_key_w(void) {
    return (ui_w() - 2 * UI_MARGIN - (RM_COLS - 1) * RM_GAP) / RM_COLS;
}

/// 九宫格顶边：在页眉之下与状态区之上居中，上下留白均衡。
static int rm_grid_top(void) {
    const int status_top = ui_h() - UI_MARGIN - RM_STATUS_H;
    const int area_top = UI_CONTENT_TOP + 16;
    const int grid_h = RM_ROWS * RM_KEY_H + (RM_ROWS - 1) * RM_GAP;
    const int top = area_top + (status_top - 16 - area_top - grid_h) / 2;
    return top < area_top ? area_top : top;
}

static EpdRect rm_key_rect(int idx) {
    return (EpdRect){
        .x = UI_MARGIN + (idx % RM_COLS) * (rm_key_w() + RM_GAP),
        .y = rm_grid_top() + (idx / RM_COLS) * (RM_KEY_H + RM_GAP),
        .width = rm_key_w(),
        .height = RM_KEY_H,
    };
}

/// 触控热区：比视觉框四边各外扩 4 px（合计 +8 px），补墨水屏边角容差。
/// 间距 22 > 8，相邻热区不重叠。
static EpdRect rm_hit_rect(int idx) {
    EpdRect r = rm_key_rect(idx);
    r.x -= 4;
    r.y -= 4;
    r.width += 8;
    r.height += 8;
    return r;
}

/* ---- 链路 ---- */

static bool rm_ble_ready(void) {
    return app_settings_ble_turner() && !app_settings_flight_mode();
}

static rm_link_t rm_link_now(void) {
    if (!push_sink_link_up()) return rm_ble_ready() ? RM_LINK_WAIT : RM_LINK_BLE_OFF;
    if (push_sink_state() == PUSH_STATE_RECEIVING) return RM_LINK_XFER;
    return RM_LINK_UP;
}

static const char* rm_link_text(void) {
    switch (s_link) {
        case RM_LINK_BLE_OFF: return "蓝牙已关闭：设置 → 蓝牙 打开后可连";
        case RM_LINK_WAIT:
            return s_arm_failed ? "无法开启广播：检查电量/蓝牙后退出重进"
                                : "等待手机连接…（已开始广播）";
        case RM_LINK_XFER: return "正在接收…（壁纸/文件），遥控帧照发";
        default: return "已连接：可以直接按键";
    }
}

/**
 * 补链路：没有订阅链路时拉起推送广播。只做组件已有的 arm 动作，不新开时间源。
 * 返回 true 表示本页开启了一个窗口（on_exit 负责收摊）。
 */
static bool rm_arm(void) {
    if (!rm_ble_ready()) {
        ESP_LOGI(TAG, "adv skipped: bluetooth off / flight mode");
        return false;
    }
    const esp_err_t err = push_sink_arm(0, RM_ARM_WINDOW_MS);
    if (err == ESP_OK) {
        s_armed_by_page = true;
        s_arm_failed = false;
        ESP_LOGI(TAG, "adv on enter: arm ok window=%u ms", (unsigned)RM_ARM_WINDOW_MS);
        return true;
    }
    // INVALID_STATE = 已有会话在跑（从推送页带着链路进来），属正常，不刷警告。
    if (err != ESP_ERR_INVALID_STATE) {
        s_arm_failed = true;
        ESP_LOGW(TAG, "adv on enter: arm failed err=%d", (int)err);
    }
    return false;
}

/**
 * 输入抽象层（34 批续）：按键回调与发射之间的唯一接缝。
 *
 * 本批只有按键一个输入源，函数体就是一次转发；体感批把陀螺仪判定接到这里，
 * 9 个键的调用点一个都不用改。**唯一**允许直调 push_sink_remote_evt_send 的地方
 * 是本函数——其它位置出现直调即视为绕过抽象层（验收判据）。
 */
static bool remote_input_emit(uint8_t event) {
    return push_sink_remote_evt_send(event);
}

/* ---- 绘制 ---- */

static void draw_key(uint8_t* fb, int idx) {
    const EpdRect r = rm_key_rect(idx);
    ui_draw_choice_round_rect(fb, r, UI_BTN_RADIUS, false);
    // 内缩 12 px 的自适应文本框：中文大、英文小，各自按框宽缩到放得下。
    // 旧版单行居中绘制不量宽，长标签（音量+ Vol+）会直接顶到框边。
    ui_text_box(fb, (EpdRect){r.x + 12, r.y + 28, r.width - 24, 72}, 40,
                k_keys[idx].cn, EPD_DRAW_ALIGN_CENTER, false);
    ui_text_box(fb, (EpdRect){r.x + 12, r.y + 112, r.width - 24, 38}, 22,
                k_keys[idx].en, EPD_DRAW_ALIGN_CENTER, false);
}

static void render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    ui_draw_header(fb, "遥控 Remote", "纯按键 · 基线 1..9");
    for (int i = 0; i < RM_ROWS * RM_COLS; ++i) draw_key(fb, i);

    const int sy = ui_h() - UI_MARGIN - RM_STATUS_H;
    ui_hairline(fb, sy, UI_MARGIN, ui_w() - 2 * UI_MARGIN, 0x70);
    ui_text(fb, UI_MARGIN, sy + 8, UI_PX_LABEL_SM, rm_link_text(),
            EPD_DRAW_ALIGN_LEFT, false);
    ui_text(fb, UI_MARGIN, sy + 44, UI_PX_CAPTION, s_hint_buf,
            EPD_DRAW_ALIGN_LEFT, false);
    ui_text(fb, UI_MARGIN, sy + 82, UI_PX_CAPTION,
            "退出：物理下键 → 功能菜单 → 首页", EPD_DRAW_ALIGN_LEFT, false);
    ui_text(fb, UI_MARGIN, sy + 114, UI_PX_CAPTION,
            "返回遥控：右下角箭头", EPD_DRAW_ALIGN_LEFT, false);
}

/* ---- 交互 ---- */

static app_redraw_t rm_on_touch(app_ctx_t* ctx, const cst836u_touch_t* touch) {
    (void)ctx;
    for (int i = 0; i < RM_ROWS * RM_COLS; ++i) {
        if (!ui_rect_hit(rm_hit_rect(i), touch->x, touch->y)) continue;
        const bool sent = remote_input_emit(k_keys[i].ev);
        if (sent) {
            snprintf(s_hint_buf, sizeof(s_hint_buf), "%s → 已发送 (event=%u)",
                     k_keys[i].cn, (unsigned)k_keys[i].ev);
        } else {
            snprintf(s_hint_buf, sizeof(s_hint_buf), "%s → 未发送：not_ready (event=%u)",
                     k_keys[i].cn, (unsigned)k_keys[i].ev);
        }
        // 与固件 REMOTE_EVT 日志、APK 入口锚三方对账用的同一组值。
        if (sent) {
            ESP_LOGI(TAG, "tap event=%u sent=1", (unsigned)k_keys[i].ev);
        } else {
            ESP_LOGI(TAG, "tap event=%u sent=0 not_ready", (unsigned)k_keys[i].ev);
        }
        return APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static void rm_on_enter(app_ctx_t* ctx) {
    s_idle_ms = 0;
    s_last_arm_ms = ctx->now_ms;
    s_armed_by_page = false;
    s_arm_failed = false;
    s_link = rm_link_now();
    if (s_link == RM_LINK_WAIT) (void)rm_arm();
    if (s_link == RM_LINK_BLE_OFF) {
        ESP_LOGI(TAG, "enter without bluetooth: no advertising, taps will log not_ready");
    }
    snprintf(s_hint_buf, sizeof(s_hint_buf), "%s", "点按发送；无订阅链路 30 秒后退回首页");
}

static void rm_on_exit(app_ctx_t* ctx) {
    (void)ctx;
    if (!s_armed_by_page) return;
    s_armed_by_page = false;
    const push_state_t st = push_sink_state();
    if (st == PUSH_STATE_RECEIVING || st == PUSH_STATE_PROCESSING) {
        // 传输中不掐：壁纸/文件要落完，窗口由 push_sink 自己到期。留一行如实记账。
        ESP_LOGI(TAG, "exit during transfer (state=%d): arm kept until window expiry", (int)st);
        return;
    }
    push_sink_cancel_why("remote page exit");
    ESP_LOGI(TAG, "exit: arm opened by this page, cancelled");
}

static app_redraw_t rm_on_tick(app_ctx_t* ctx) {
    const rm_link_t now = rm_link_now();
    if (now != s_link) {
        ESP_LOGI(TAG, "link %d -> %d", (int)s_link, (int)now);
        s_link = now;
        if (now == RM_LINK_UP || now == RM_LINK_XFER) s_idle_ms = 0;
        return APP_REDRAW_PAGE;
    }
    if (s_link == RM_LINK_UP || s_link == RM_LINK_XFER) {
        s_idle_ms = 0;
        return APP_REDRAW_NONE;
    }
    // 窗口到期或被组件收摊后补一次（10 s 节流），避免长期停在「没有广播」。
    if (s_link == RM_LINK_WAIT && !push_sink_armed() && !push_sink_pending() &&
        ctx->now_ms - s_last_arm_ms >= RM_REARM_MS) {
        s_last_arm_ms = ctx->now_ms;
        (void)rm_arm();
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
    .on_enter = rm_on_enter,
    .on_exit = rm_on_exit,
    .on_tick = rm_on_tick,
    .on_touch = rm_on_touch,
};
