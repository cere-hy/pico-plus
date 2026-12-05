/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：37 批 —— 体感遥控页（app_remote）。在 35 批纯按键页上并入体感总开关与
 * 视频/阅读模式，两个切换都留在墨水屏页面里（手机面板零新增设置项）。
 * 39 批：模式由两态扩三态（视频 / 阅读 / 网格），翻页键随帧带 param=模式——
 * 网格是「同一帧、不同目标」，因此事件号一个没加，APK 侧凭 param=2 无状态进入。
 *
 * 为什么开关与模式都放设备侧：传感器电源只能设备管（APK 碰不到）；模式放设备侧
 * 还有一个结构好处——每帧自带 param，APK 无状态路由，「两个状态源不同步」这个
 * 隐患从设计上就不存在。
 *
 * 五条纪律（都来自 34/35/36 批的真机教训）：
 *  ① 进页即补链路；链路态变化自己刷状态区，不要求退页重进。
 *  ② 体感开关**进页默认关**、退页与断连强制关：传感器不空转是电源纪律。
 *  ③ 模式持久化，开关不持久化——开关是「这一次用不用」，模式是「习惯」。
 *  ④ 开关开着但没链路时倾斜照发，走既有 not_ready 回执，不静默吞掉。
 *  ⑤ 倾斜回调在**任务上下文**，只做「发帧 + 置待回执」，画屏与 NVS 全回主循环。
 *     DELIVER 类日志只证明「交了桥」，验收一律以肉眼可见动作为准（36 批挂账）。
 *
 * English: the 37th-batch remote page. Tilt master switch and video/reading mode
 * both live on the e-ink page; the phone panel gains no setting. The 39th batch
 * adds a third state (grid) and makes the PAGE key carry param=mode - the same
 * frame, a different target, so no new event number is needed.
 */

#include <stdio.h>
#include <string.h>

#include "app.h"
#include "app_remote_tilt.h"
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
/// 状态区：链路态一行 + 回执行一行 + 两个切换 + 两行退出提示。压到 190 px 后
/// 九宫格仍有 778 px 竖向余量（596 px 内容），不必再减回执行。
#define RM_STATUS_H 190
#define RM_IDLE_MS 30000
/// 进页补链路的窗口。30 min 与组件默认窗口同量级：窗口太短会在长会话中途断开
/// 已连接的手机（push_session 在 CONNECTED 态也看窗口到期），太长则离开页面后
/// 靠 on_exit 收摊。到窗口仍未连上时 on_tick 会再补一次（10 s 节流）。
#define RM_ARM_WINDOW_MS 1800000u
#define RM_REARM_MS 10000
/// 状态区两个切换的高度与间距（宽度按可用宽等分）。
#define RM_TOGGLE_H 56
#define RM_TOGGLE_GAP 44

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

/// 按键下方提示行（tap 结果 / 默认说明 / 体感回执）。
static char s_hint_buf[64] = "点按发送；无订阅链路 30 秒后退回首页";
static int64_t s_idle_ms;
static int64_t s_last_arm_ms;
static rm_link_t s_link = RM_LINK_WAIT;
/// 本次进页是否由本页拉起的广播。只有「自己开的」才由 on_exit 收摊，
/// 从推送页带着链路进来时不得把别人的会话掐掉。
static bool s_armed_by_page;
/// 本次进页补链路失败（电量不足 / 组件拒绝）。UI 不能继续写「已开始广播」。
static bool s_arm_failed;

/// 体感总开关（进页默认关，不持久化）与模式（三态持久化：0 视频 / 1 阅读 / 2 网格）。
static bool s_tilt_on;
static uint8_t s_mode;
/// 倾斜任务置的待回执：谁在什么时刻发了哪一帧、成没成。任务上下文只写这三个，
/// 主循环读走后清掉——跨任务的界面文案因此只有一处写者。
static volatile bool s_tilt_pending;
static volatile uint8_t s_tilt_pending_ev;
static volatile float s_tilt_pending_deg;
static volatile bool s_tilt_pending_ok;

/// 模式态数（0 视频 / 1 阅读 / 2 网格）。三态循环用它取模，别处不写 3。
#define RM_MODE_COUNT 3u

/// 模式的中文短名（状态区按钮用）。未知值按视频——与 APK 侧「非法位按视频处理」同口径。
static const char* rm_mode_cn(uint8_t m) {
    switch (m) {
        case 1: return "阅读";
        case 2: return "网格";
        default: return "视频";
    }
}

/// 模式的日志短名（英文，与 37 批既有 "video"/"reading" 逐字同，只追加 "grid"）。
static const char* rm_mode_tag(uint8_t m) {
    switch (m) {
        case 1: return "reading";
        case 2: return "grid";
        default: return "video";
    }
}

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

static int rm_status_top(void) {
    return ui_h() - UI_MARGIN - RM_STATUS_H;
}

static int rm_toggle_w(void) {
    return (ui_w() - 2 * UI_MARGIN - RM_TOGGLE_GAP) / 2;
}

static EpdRect rm_tilt_rect(void) {
    return (EpdRect){UI_MARGIN, rm_status_top() + 8, rm_toggle_w(), RM_TOGGLE_H};
}

static EpdRect rm_mode_rect(void) {
    return (EpdRect){UI_MARGIN + rm_toggle_w() + RM_TOGGLE_GAP, rm_status_top() + 8,
                     rm_toggle_w(), RM_TOGGLE_H};
}

static EpdRect rm_toggle_hit(EpdRect r) {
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
 * 输入抽象层（34 批续，37 批扩参，39 批扩模式语义）：按键回调、倾斜回调与发射之间
 * 的唯一接缝。
 *
 * 九宫格只有翻页键带 param（=当前模式）；其余八键恒 0——它们没有「模式」这层语义，
 * 跟着带 mode 只会让接收端多一条要判的脏路径。倾斜恒带当前模式（37 批既定）。
 * 「唯一允许直调 push_sink_remote_evt_send 的地方是本函数」继续成立，只是现在走的是
 * 带 param 的 send2；别处出现 send 直调即视为绕过抽象层。
 */
static bool remote_input_emit(uint8_t event, uint32_t param) {
    return push_sink_remote_evt_send2(event, param);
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

/// 只画状态区。render 与「状态区局部刷新」共用这一份：两块画法必须一模一样，
/// 否则局部刷新之后同一页会出现两种版式。
static void rm_paint_status(uint8_t* fb) {
    const int sy = rm_status_top();
    ui_fill_round_rect(fb, (EpdRect){0, sy, ui_w(), RM_STATUS_H}, 0, 0xFF);
    ui_hairline(fb, sy, UI_MARGIN, ui_w() - 2 * UI_MARGIN, 0x70);

    const EpdRect rt = rm_tilt_rect();
    ui_draw_choice_round_rect(fb, rt, UI_BTN_RADIUS, s_tilt_on);
    ui_text_box(fb, (EpdRect){rt.x + 8, rt.y + 12, rt.width - 16, 32}, 30,
                s_tilt_on ? "体感：开" : "体感：关", EPD_DRAW_ALIGN_CENTER, false);

    const EpdRect rm = rm_mode_rect();
    // 模式与开关的关系写在框里：开关关时模式框仍是灰框（可见但不暗示已生效）。
    ui_draw_choice_round_rect(fb, rm, UI_BTN_RADIUS, s_mode != 0);
    char mode_line[24];
    snprintf(mode_line, sizeof(mode_line), "模式：%s", rm_mode_cn(s_mode));
    ui_text_box(fb, (EpdRect){rm.x + 8, rm.y + 12, rm.width - 16, 32}, 30,
                mode_line, EPD_DRAW_ALIGN_CENTER, false);

    ui_text(fb, UI_MARGIN, sy + 72, UI_PX_CAPTION, rm_link_text(),
            EPD_DRAW_ALIGN_LEFT, false);
    ui_text(fb, UI_MARGIN, sy + 104, UI_PX_CAPTION, s_hint_buf,
            EPD_DRAW_ALIGN_LEFT, false);
    ui_text(fb, UI_MARGIN, sy + 134, UI_PX_CAPTION,
            "退出：物理下键 → 功能菜单 → 首页", EPD_DRAW_ALIGN_LEFT, false);
    ui_text(fb, UI_MARGIN, sy + 160, UI_PX_CAPTION,
            "返回遥控：右下角箭头", EPD_DRAW_ALIGN_LEFT, false);
}

static void render(app_ctx_t* ctx, uint8_t* fb) {
    (void)ctx;
    ui_clear_page(fb);
    ui_draw_header(fb, "遥控 Remote", "纯按键 · 基线 1..9 · 体感");
    for (int i = 0; i < RM_ROWS * RM_COLS; ++i) draw_key(fb, i);
    rm_paint_status(fb);
}

/* ---- 体感 ---- */

/// 任务上下文：发帧 + 置待回执。不画屏、不写 NVS、不打 UI 文案。
static void rm_on_tilt_event(uint8_t ev, float deg) {
    const bool ok = remote_input_emit(ev, (uint32_t)s_mode);
    s_tilt_pending_ev = ev;
    s_tilt_pending_deg = deg;
    s_tilt_pending_ok = ok;
    s_tilt_pending = true;
}

static void rm_tilt_set(bool on, app_ctx_t* ctx) {
    if (on == s_tilt_on) return;
    if (on) {
        if (ctx->sensor_ready && app_remote_tilt_start(ctx->acc, rm_on_tilt_event)) {
            s_tilt_on = true;
            ESP_LOGI(TAG, "tilt switch on (mode=%u)", (unsigned)s_mode);
        } else {
            s_tilt_on = false;
            snprintf(s_hint_buf, sizeof(s_hint_buf), "%s",
                     ctx->sensor_ready ? "体感启动失败：传感器忙" : "体感不可用：无传感器");
            ESP_LOGW(TAG, "tilt switch on refused (sensor_ready=%d)", (int)ctx->sensor_ready);
        }
    } else {
        s_tilt_on = false;
        app_remote_tilt_stop();
        ESP_LOGI(TAG, "tilt switch off: task stopped, sensor powered down");
    }
}

/// 链路掉下来时强制关：手机都断了，传感器没有理由继续 25 Hz 采样。
static void rm_tilt_force_off(const char* why) {
    if (!s_tilt_on) return;
    s_tilt_on = false;
    app_remote_tilt_stop();
    ESP_LOGI(TAG, "tilt forced off: %s", why);
}

/* ---- 交互 ---- */

static app_redraw_t rm_on_touch(app_ctx_t* ctx, const cst836u_touch_t* touch) {
    if (ui_rect_hit(rm_toggle_hit(rm_tilt_rect()), touch->x, touch->y)) {
        rm_tilt_set(!s_tilt_on, ctx);
        rm_paint_status(ctx->fb);
        return APP_REDRAW_AREA;
    }
    if (ui_rect_hit(rm_toggle_hit(rm_mode_rect()), touch->x, touch->y)) {
        s_mode = (uint8_t)((s_mode + 1u) % RM_MODE_COUNT);
        app_remote_tilt_set_mode(s_mode);
        ESP_LOGI(TAG, "mode -> %s (%u)", rm_mode_tag(s_mode), (unsigned)s_mode);
        // 网格态改写了翻页键的含义（确认），进态时明说一次；退回媒体模式时不刷文案，
        // 免得盖掉上一条回执。
        if (s_mode == 2u) {
            snprintf(s_hint_buf, sizeof(s_hint_buf), "%s", "网格：翻页=确认，倾斜=换焦点");
        }
        rm_paint_status(ctx->fb);
        return APP_REDRAW_AREA;
    }
    for (int i = 0; i < RM_ROWS * RM_COLS; ++i) {
        if (!ui_rect_hit(rm_hit_rect(i), touch->x, touch->y)) continue;
        // 39 批：只有翻页键把模式当 param 送出去（网格态 = 确认），其余八键恒 0。
        const uint32_t param = k_keys[i].ev == REMOTE_EV_PAGE ? (uint32_t)s_mode : 0u;
        const bool sent = remote_input_emit(k_keys[i].ev, param);
        if (sent) {
            snprintf(s_hint_buf, sizeof(s_hint_buf), "%s → 已发送 (event=%u)",
                     k_keys[i].cn, (unsigned)k_keys[i].ev);
        } else {
            snprintf(s_hint_buf, sizeof(s_hint_buf), "%s → 未发送：not_ready (event=%u)",
                     k_keys[i].cn, (unsigned)k_keys[i].ev);
        }
        // 与固件 REMOTE_EVT 日志、APK 入口锚三方对账用的同一组值。
        if (sent) {
            ESP_LOGI(TAG, "tap event=%u param=%u sent=1", (unsigned)k_keys[i].ev,
                     (unsigned)param);
        } else {
            ESP_LOGI(TAG, "tap event=%u param=%u sent=0 not_ready", (unsigned)k_keys[i].ev,
                     (unsigned)param);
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
    // 开关不持久化：每次进页都从「关」开始，避免上次忘了关而整页会话都在采样。
    s_tilt_on = false;
    app_remote_tilt_stop();
    s_mode = app_remote_tilt_mode();
    s_tilt_pending = false;
    if (s_link == RM_LINK_WAIT) (void)rm_arm();
    if (s_link == RM_LINK_BLE_OFF) {
        ESP_LOGI(TAG, "enter without bluetooth: no advertising, taps will log not_ready");
    }
    snprintf(s_hint_buf, sizeof(s_hint_buf), "%s", "点按发送；无订阅链路 30 秒后退回首页");
}

static void rm_on_exit(app_ctx_t* ctx) {
    (void)ctx;
    // 退页先收摊传感器：这一步与链路收摊彼此独立，谁先谁后都不影响对方。
    rm_tilt_force_off("page exit");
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
        if (now == RM_LINK_UP || now == RM_LINK_XFER) {
            s_idle_ms = 0;
        } else {
            // 断连：体感强制关（35 批已真机验证 link 1→0 事件存在）。
            rm_tilt_force_off("link down");
        }
        return APP_REDRAW_PAGE;
    }

    // 倾斜回执：任务只置标记，文案与刷屏在这里做，界面因此只有主循环一个写者。
    if (s_tilt_pending) {
        s_tilt_pending = false;
        const uint8_t ev = s_tilt_pending_ev;
        const char* side = ev == REMOTE_EV_TILT_L ? "左倾" : "右倾";
        if (s_tilt_pending_ok) {
            snprintf(s_hint_buf, sizeof(s_hint_buf), "体感 %s → 已发送 (event=%u, %s)",
                     side, (unsigned)ev, rm_mode_cn(s_mode));
            // ang= 是 37 批续二的现场判据：竖屏直立应≈0，左右各 25° 应异号。
            ESP_LOGI(TAG, "tilt event=%u sent=1 mode=%u ang=%+.0f", (unsigned)ev,
                     (unsigned)s_mode, (double)s_tilt_pending_deg);
        } else {
            snprintf(s_hint_buf, sizeof(s_hint_buf), "体感 %s → 未发送：not_ready (event=%u)",
                     side, (unsigned)ev);
            ESP_LOGI(TAG, "tilt event=%u sent=0 not_ready mode=%u ang=%+.0f", (unsigned)ev,
                     (unsigned)s_mode, (double)s_tilt_pending_deg);
        }
        rm_paint_status(ctx->fb);
        return APP_REDRAW_AREA;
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
    rm_tilt_force_off("idle back to home");
    ctx->request_app = &app_dashboard;
    return APP_REDRAW_FULL;
}

/// 状态区局部刷新区域（APP_REDRAW_AREA 只推这一块）。
static EpdRect rm_area_hint(app_ctx_t* ctx) {
    (void)ctx;
    return (EpdRect){0, rm_status_top(), ui_w(), RM_STATUS_H};
}

const app_desc_t app_remote = {
    .title = "遥控 Remote",
    .detail = "纯按键 + 体感遥控 Key & tilt remote",
    .enter_full = true,
    .render = render,
    .area_hint = rm_area_hint,
    .on_enter = rm_on_enter,
    .on_exit = rm_on_exit,
    .on_tick = rm_on_tick,
    .on_touch = rm_on_touch,
};
