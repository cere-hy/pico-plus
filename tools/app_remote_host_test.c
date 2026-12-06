/* SPDX-License-Identifier: Apache-2.0
 * 中文：35 批 —— 遥控页（app_remote）宿主用例，组 32 的固件半（32a/32b/32c）。
 *
 * 直接把产线文件 app_remote.c 编进来（#include），因此能看见它的静态量：九宫格
 * 事件表、提示行、链路态、长按账本。push_sink / ui_kit / settings 全部是本文件的
 * 桩，桩只记录「被调用了几次、参数是什么」，不替被测代码做判断。
 *
 * 咬三件事：
 *  32a 退出提示文案在位且九宫格 Home/Back 仍发 9/8；本页不接管物理键、不改功能菜单
 *  32b 进页无链路 → push_sink_arm 被调用一次、状态区显示等待、按键走 not_ready 而非静默
 *  32c 链路 false→true → on_tick 自行刷新为「已连接」，无需退页重进
 *
 * 39/40 批续咬（组 38）：
 *  38a 四态×九键 param 矩阵逐格；0/1 态 ev3..7 恒 0（37h 的「翻页键无条件带模式」作废）
 *  38b 键面换字：网格/鼠标六键（含翻页）换字、退态复原
 *  38f BACK/PLAY/PAUSE/HOME 四态语义不变（完备性三问的机器牙）
 *  38g ev7 阅读态 param=0（上滑），与 35 批逐字节同
 *  38i 状态区预算 ≤200 px、操作提示替换「点按发送」行、退出提示两行常留
 *  38j 模式键长按循环步长 80→40→20→80，param 第 2..3 位带步长
 *  38k VOL 短按=方向、长按=媒体音量（param bit4），长按不误发短按
 *
 * 32g（壁纸不上屏覆盖）是源码结构判据，见 tools/remote_wallpaper_yield_test.py。
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

/* ---- 日志捕获：esp_log.h 的桩是空函数，这里换成可读的实现 ---- */
static char g_log[8192];

static void capture_log(const char* tag, const char* fmt, ...) {
    (void)tag;
    va_list ap;
    va_start(ap, fmt);
    const size_t used = strlen(g_log);
    if (used + 2 < sizeof g_log) {
        vsnprintf(g_log + used, sizeof g_log - used, fmt, ap);
        strncat(g_log, "|", sizeof g_log - strlen(g_log) - 1);
    }
    va_end(ap);
}

#undef ESP_LOGI
#define ESP_LOGI(tag, fmt, ...) capture_log((tag), (fmt), ##__VA_ARGS__)

/* ---- 绘制捕获 ---- */
static char g_paint[8192];

static void paint_add(const char* text) {
    if (!text || !text[0]) return;
    strncat(g_paint, text, sizeof g_paint - strlen(g_paint) - 1);
    strncat(g_paint, "|", sizeof g_paint - strlen(g_paint) - 1);
}

void ui_clear_page(uint8_t* fb) { (void)fb; }
int ui_draw_header(uint8_t* fb, const char* title, const char* subtitle) {
    (void)fb; paint_add(title); paint_add(subtitle); return 176;
}
void ui_draw_button(uint8_t* fb, EpdRect r, const char* label, bool on) {
    (void)fb; (void)r; (void)on; paint_add(label);
}
void ui_draw_choice_round_rect(uint8_t* fb, EpdRect r, int radius, bool on) {
    (void)fb; (void)r; (void)radius; (void)on;
}
void ui_text_box(uint8_t* fb, EpdRect box, int px, const char* text,
                 enum EpdFontFlags align, bool inverted) {
    (void)fb; (void)box; (void)px; (void)align; (void)inverted; paint_add(text);
}
/* 42 批 U1：字模宽度粗算——CJK 记 1 个 px、ASCII 记半个 px。只用于「会不会
 * 越过可用宽」的判据，不追像素级一致；与 ui_kit 的「全角宽、半角窄」同序。 */
int ui_text_fixed_width_px(int px, const char* text) {
    if (!text || px <= 0) return 0;
    int w = 0;
    const unsigned char* p = (const unsigned char*)text;
    while (*p) {
        const int step = *p < 0x80 ? 1
                       : (*p & 0xE0) == 0xC0 ? 2
                       : (*p & 0xF0) == 0xE0 ? 3 : 4;
        w += (step == 1) ? px / 2 : px;
        p += step;
    }
    return w;
}
/* 40b：记录所有单行直绘的最右沿，用来咬「状态区不溢出」。 */
static int g_text_right_max;
void ui_text(uint8_t* fb, int x, int y_top, int px, const char* text,
             enum EpdFontFlags align, bool inverted) {
    (void)fb; (void)y_top; (void)align; (void)inverted;
    const int right = x + ui_text_fixed_width_px(px, text);
    if (right > g_text_right_max) g_text_right_max = right;
    paint_add(text);
}
void ui_hairline(uint8_t* fb, int y, int x, int w, uint8_t color) {
    (void)fb; (void)y; (void)x; (void)w; (void)color;
}
/* 37 批：状态区抹底。桩不碰像素，但要吞掉 NULL fb（32a 的 render 就是 NULL）。 */
void ui_fill_round_rect(uint8_t* fb, EpdRect r, int radius, uint8_t color) {
    (void)fb; (void)radius; (void)color;
    /* 39b：键面整块抹底高度约 604 px，状态区 190 px——用高度区分，记进绘制流水。 */
    paint_add(r.height > 300 ? "[KFILL]" : "[SFILL]");
}
bool ui_rect_hit(EpdRect r, uint16_t x, uint16_t y) {
    return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
}

/* ---- push_sink / settings 桩 ---- */
static bool s_link_up;
static push_state_t s_state;
static int s_arm_calls;
static int s_cancel_calls;
static int s_send_calls;
static uint8_t s_last_event;
static char s_send_mode[64];
/* ---- 37 批：体感桩的账本 ---- */
static uint32_t s_last_param = 0xFFFFFFFFu;
static int s_tilt_start_calls;
static int s_tilt_stop_calls;
static bool s_tilt_on_saved;
static bool s_tilt_start_ok = true;
static uint8_t s_mode_saved;
static void (*s_tilt_cb)(uint8_t ev, float deg);

bool push_sink_link_up(void) { return s_link_up; }
push_state_t push_sink_state(void) { return s_state; }
bool push_sink_armed(void) { return s_arm_calls > s_cancel_calls; }
bool push_sink_pending(void) { return false; }
esp_err_t push_sink_arm(uint16_t token, uint32_t window_ms) {
    (void)token; (void)window_ms;
    s_arm_calls++;
    return ESP_OK;
}
void push_sink_cancel_why(const char* why) { (void)why; s_cancel_calls++; }
/* 37 批：带 param 的入口是唯一实作；单参入口退化成 wrapper（与产线同形）。
 * 用例因此能同时断言「九键 param=0」与「倾斜 param=模式」。 */
bool push_sink_remote_evt_send2(uint8_t event, uint32_t param) {
    s_send_calls++;
    s_last_event = event;
    s_last_param = param;
    snprintf(s_send_mode, sizeof s_send_mode, "%s", s_link_up ? "sent" : "not_ready");
    return s_link_up;
}
bool push_sink_remote_evt_send(uint8_t event) { return push_sink_remote_evt_send2(event, 0u); }

/* ---- 37 批：体感模块桩（只记账，不替被测代码判断） ---- */
bool app_remote_tilt_start(void* acc, void (*on_event)(uint8_t ev, float deg)) {
    if (acc == NULL || on_event == NULL || !s_tilt_start_ok) return false;
    s_tilt_start_calls++;
    s_tilt_on_saved = true;
    s_tilt_cb = on_event;
    return true;
}
void app_remote_tilt_stop(void) {
    if (s_tilt_on_saved) s_tilt_stop_calls++;
    s_tilt_on_saved = false;
    s_tilt_cb = NULL;
}
bool app_remote_tilt_running(void) { return s_tilt_on_saved; }
uint8_t app_remote_tilt_mode(void) { return s_mode_saved; }
void app_remote_tilt_set_mode(uint8_t mode) { s_mode_saved = mode; }

bool app_settings_ble_turner(void) { return true; }

#include "app_remote.c"

/* app_remote.c 里只有一处 extern 引用（回首页）；定义放在包含之后，
 * 因为 app_desc_t 由 app.h 引入。 */
const app_desc_t app_dashboard = {.title = "首页"};

/* ---- 断言 ---- */
static int s_checks;
static int s_red;

static void check(bool cond, const char* msg) {
    s_checks++;
    if (!cond) {
        s_red++;
        printf("[FAIL] %s\n", msg);
    } else {
        printf("[PASS] %s\n", msg);
    }
}

static void reset_all(void) {
    s_link_up = false;
    s_state = PUSH_STATE_WINDOW;
    s_arm_calls = s_cancel_calls = s_send_calls = 0;
    s_last_event = 0;
    s_last_param = 0xFFFFFFFFu;
    s_send_mode[0] = 0;
    s_tilt_start_calls = s_tilt_stop_calls = 0;
    s_tilt_on_saved = false;
    s_tilt_start_ok = true;
    s_tilt_cb = NULL;
    s_mode_saved = 0;
    g_paint[0] = 0;
    g_log[0] = 0;
}

static void paint_page(void) {
    g_paint[0] = 0;
    app_remote.render(NULL, NULL);
}

/* ---- 触摸桩：按下沿 + 由 on_tick 结算的长按 ---- */
static cst836u_touch_t s_touch;

static app_redraw_t press_rect(app_ctx_t* ctx, EpdRect r) {
    s_touch.touched = true;
    s_touch.count = 1;
    s_touch.x = (uint16_t)(r.x + r.width / 2);
    s_touch.y = (uint16_t)(r.y + r.height / 2);
    return app_remote.on_touch(ctx, &s_touch);
}

/// 短按：按下 → 100 ms → 抬手 → on_tick（导航态 VOL/模式键在抬手时结算）。
static app_redraw_t tap_rect(app_ctx_t* ctx, EpdRect r) {
    const app_redraw_t r0 = press_rect(ctx, r);
    ctx->now_ms += 100;
    s_touch.touched = false;
    (void)app_remote.on_tick(ctx);
    return r0;
}

static app_redraw_t tap_key(app_ctx_t* ctx, int idx) { return tap_rect(ctx, rm_key_rect(idx)); }

/// 长按：按下 → 700 ms → on_tick（先结长按）→ 抬手 → on_tick（不补短按）。
static void hold_rect(app_ctx_t* ctx, EpdRect r) {
    press_rect(ctx, r);
    ctx->now_ms += 700;
    (void)app_remote.on_tick(ctx);
    s_touch.touched = false;
    (void)app_remote.on_tick(ctx);
}

int main(void) {
    app_ctx_t ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.now_ms = 1000;
    ctx.touch = &s_touch;

    /* 32a · 退出提示在位；Home/Back 仍 9/8；本页不接管物理键。 */
    reset_all();
    paint_page();
    const bool hint_ok = strstr(g_paint, "物理下键") && strstr(g_paint, "功能菜单") &&
                         strstr(g_paint, "首页") && strstr(g_paint, "右下角箭头");
    const bool keys_ok = k_keys[4].ev == REMOTE_EV_HOME && k_keys[4].ev == 9u &&
                         k_keys[7].ev == REMOTE_EV_BACK && k_keys[7].ev == 8u;
    const EpdRect rh = rm_key_rect(4), rb = rm_key_rect(7);
    tap_key(&ctx, 4);
    const uint8_t ev_home = s_last_event;
    tap_key(&ctx, 7);
    const uint8_t ev_back = s_last_event;
    const bool menu_untouched = !app_remote.owns_keys && app_remote.on_power_short == NULL;
    check(hint_ok && keys_ok && ev_home == 9u && ev_back == 8u && menu_untouched,
          "32a：退出提示（物理下键/功能菜单/首页/右下箭头）在位；Home/Back 仍发 9/8；不接管物理键");
    (void)rh; (void)rb;

    /* 32b · 进页无链路 → arm 一次 + 等待提示 + 按键 not_ready。 */
    reset_all();
    ctx.now_ms = 1000;
    app_remote.on_enter(&ctx);
    paint_page();
    const bool wait_shown = strstr(g_paint, "等待手机连接") != NULL;
    const app_redraw_t red0 = tap_key(&ctx, 0);
    check(s_arm_calls == 1 && wait_shown && red0 == APP_REDRAW_PAGE && s_send_calls == 1 &&
                  strcmp(s_send_mode, "not_ready") == 0 && strstr(s_hint_buf, "not_ready") &&
                  strstr(g_log, "not_ready") && strstr(g_log, "tap event="),
          "32b：无链路进页 → push_sink_arm 恰 1 次、状态区显示等待、按键 not_ready 有日志不静默");

    /* 32c · 链路 false→true → on_tick 自行刷新为已连接，无需重进。 */
    reset_all();
    ctx.now_ms = 1000;
    app_remote.on_enter(&ctx);
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    ctx.now_ms = 1200;
    const app_redraw_t tk = app_remote.on_tick(&ctx);
    paint_page();
    check(tk == APP_REDRAW_PAGE && strstr(g_paint, "已连接") && s_arm_calls == 1,
          "32c：链路 false→true 后 on_tick 刷成「已连接」（未重进、未重复 arm）");

    /* 35d · 退页/断连强制关 + 再进页默认关、模式记忆保留。 */
    reset_all();
    ctx.now_ms = 1000;
    ctx.acc = (void*)0x1;
    ctx.sensor_ready = true;
    s_mode_saved = 1; // 上次会话停在「鼠标」
    app_remote.on_enter(&ctx);
    paint_page();
    const bool enter_off = (s_tilt_start_calls == 0) && !app_remote_tilt_running() && !s_tilt_on;
    const bool mode_kept = strstr(g_paint, "模式：鼠标") != NULL;

    const EpdRect rt = rm_tilt_rect();
    tap_rect(&ctx, rt);
    paint_page();
    const bool on_ok = s_tilt_start_calls == 1 && app_remote_tilt_running() &&
                       strstr(g_paint, "体感：开") != NULL;

    // 链路掉线：强制关
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    ctx.now_ms += 200;
    (void)app_remote.on_tick(&ctx);
    s_link_up = false;
    s_state = PUSH_STATE_WINDOW;
    ctx.now_ms += 200;
    (void)app_remote.on_tick(&ctx);
    const bool link_down_off = !app_remote_tilt_running() && s_tilt_stop_calls >= 1;

    // 再开一次，然后退页
    tap_rect(&ctx, rt);
    const bool on_again = app_remote_tilt_running();
    app_remote.on_exit(&ctx);
    const bool exit_off = !app_remote_tilt_running();

    // 再进页：仍默认关，模式仍是阅读
    app_remote.on_enter(&ctx);
    paint_page();
    const bool reenter_off = !app_remote_tilt_running();
    const bool mode_still = strstr(g_paint, "模式：鼠标") != NULL;

    check(enter_off && mode_kept && on_ok && link_down_off && on_again && exit_off &&
              reenter_off && mode_still,
          "35d：进页默认关/断连强制关/退页收摊/再进页默认关且模式记忆保留");

    /* 39a · 二态循环 0⇄1；九键 param 逐格；param=2/3 不再产生。 */
    reset_all();
    ctx.now_ms = 5000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 0;
    app_remote.on_enter(&ctx);
    const EpdRect mode_btn = rm_mode_rect();
    bool cycle_ok = (s_mode == 0u);
    tap_rect(&ctx, mode_btn);
    cycle_ok = cycle_ok && s_mode == 1u && s_mode_saved == 1u;
    paint_page();
    const bool mouse_text = strstr(g_paint, "模式：鼠标") != NULL;
    tap_rect(&ctx, mode_btn);
    cycle_ok = cycle_ok && s_mode == 0u && s_mode_saved == 0u;
    paint_page();
    const bool video_text = strstr(g_paint, "模式：视频") != NULL;
    check(cycle_ok && mouse_text && video_text,
          "39a：模式键二态循环 0⇄1，settings 写回与「模式：鼠标/视频」在位");

    /* 39a/39h · 九键 param 矩阵：视频态全 0；鼠标态 ev1/2/3..7=1、ev8/9=0。 */
    const int nine_ev[9] = {REMOTE_EV_PREV, REMOTE_EV_PLAY, REMOTE_EV_NEXT,
                            REMOTE_EV_VOL_UP, REMOTE_EV_HOME, REMOTE_EV_VOL_DOWN,
                            REMOTE_EV_PAGE, REMOTE_EV_BACK, REMOTE_EV_PAUSE};
    bool map_ok = true;
    s_mode = 0; s_step_idx = 0;
    for (int i = 0; i < 9; i++) {
        tap_key(&ctx, i);
        if (s_last_event != nine_ev[i] || s_last_param != 0u) map_ok = false;
    }
    s_mode = 1; s_step_idx = 0;
    const uint32_t mouse_zero[9] = {1u,1u,1u,1u,0u,1u,1u,0u,1u};
    for (int i = 0; i < 9; i++) {
        tap_key(&ctx, i);
        if (s_last_event != nine_ev[i] || s_last_param != mouse_zero[i]) map_ok = false;
    }
    check(map_ok,
          "39a/39h：视频态九键 param 全 0；鼠标态 ev1/2/3..7=1、ev8/9=0（35 批逐字节回归）");

    bool only01 = true;
    for (int i = 0; i < 9; i++) {
        s_mode = 0; tap_key(&ctx, i);
        if ((s_last_param & 0x3u) > 1u) only01 = false;
        s_mode = 1; tap_key(&ctx, i);
        if ((s_last_param & 0x3u) > 1u) only01 = false;
    }
    check(only01,
          "39a：二态下 param 低 2 位只出现 0/1，2/3 不再产生（网格/阅读态已下线）");

    /* 39c · 鼠标态九键逐格：方向键带步长、PAGE=轻点、PAUSE=翻页、PLAY=toggle。 */
    s_mode = 1; s_step_idx = 1;
    tap_key(&ctx, 0);
    const bool s0 = (s_last_event == REMOTE_EV_PREV && s_last_param == 5u);
    tap_key(&ctx, 2);
    const bool s2 = (s_last_event == REMOTE_EV_NEXT && s_last_param == 5u);
    tap_key(&ctx, 3);
    const bool s3 = (s_last_event == REMOTE_EV_VOL_UP && s_last_param == 5u);
    tap_key(&ctx, 5);
    const bool s5 = (s_last_event == REMOTE_EV_VOL_DOWN && s_last_param == 5u);
    tap_key(&ctx, 6);
    const bool s6 = (s_last_event == REMOTE_EV_PAGE && s_last_param == 5u);
    tap_key(&ctx, 1);
    const bool sPlay = (s_last_event == REMOTE_EV_PLAY && s_last_param == 1u);
    tap_key(&ctx, 8);
    const bool sPause = (s_last_event == REMOTE_EV_PAUSE && s_last_param == 1u);
    tap_key(&ctx, 4);
    const bool sHome = (s_last_event == REMOTE_EV_HOME && s_last_param == 0u);
    tap_key(&ctx, 7);
    const bool sBack = (s_last_event == REMOTE_EV_BACK && s_last_param == 0u);
    check(s0 && s2 && s3 && s5 && s6 && sPlay && sPause && sHome && sBack,
          "39c：鼠标态九键逐格（PAGE=轻点 ev7/5、PAUSE=翻页 ev2/1、PLAY=toggle ev1/1；步长只进方向键）");

    /* 39b · 跨态换字先整块抹底再画（30436 残影的机器牙）。 */
    reset_all();
    ctx.now_ms = 7000;
    s_mode_saved = 0;
    app_remote.on_enter(&ctx);
    g_paint[0] = 0;
    tap_rect(&ctx, mode_btn);
    const char* kfill = strstr(g_paint, "[KFILL]");
    const char* up_text = strstr(g_paint, "上移");
    check(kfill != NULL && up_text != NULL && kfill < up_text,
          "39b：跨态换字先整块抹底再画（[KFILL] 先于新字），30436 叠字的机器牙");

    /* 39c/39i · 键面字样与复原 + 鼠标提示替换通用行 + 退出两行常留 + 预算。 */
    reset_all();
    ctx.now_ms = 7500;
    s_mode_saved = 0;
    app_remote.on_enter(&ctx);
    s_mode = 1;
    paint_page();
    const bool mouse_face = strstr(g_paint, "上移") && strstr(g_paint, "下移") &&
                            strstr(g_paint, "左移") && strstr(g_paint, "右移") &&
                            strstr(g_paint, "轻点") && strstr(g_paint, "播放/暂停") &&
                            strstr(g_paint, "翻页");
    rm_set_mode_hint();
    /* 42ui2（U7）：提示行只写按钮字面表达不了的信息。本用例只断「不再用通用行」，
     * 具体文案由 40h 单条咬住，避免两处判据互相牵连。 */
    const bool mouse_hint = s_hint_buf[0] != 0 && !strstr(s_hint_buf, "点按发送");
    const bool exits_kept = strstr(g_paint, "物理下键") && strstr(g_paint, "右下角箭头");
    const bool budget = (160 + 28 <= RM_STATUS_H) && (RM_STATUS_H <= 200);
    s_mode = 0;
    paint_page();
    const bool restored = strstr(g_paint, "上一") && strstr(g_paint, "下一") &&
                          strstr(g_paint, "音量+") && strstr(g_paint, "音量-") &&
                          strstr(g_paint, "翻页") && strstr(g_paint, "播放") &&
                          !strstr(g_paint, "上移");
    check(mouse_face && mouse_hint && exits_kept && budget && restored,
          "39c/39i：鼠标态九键换字、提示替换通用行、退出两行常留、190 px 预算、视频态逐字复原");

    /* 40g（42ui2）· 模式按钮单行回归：按钮内不再有副字「长按=步长」，切档回执行
     * 给「步长→X」；短按仍切态，档位编号照旧进 param。 */
    reset_all();
    ctx.now_ms = 8000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 1;
    app_remote.on_enter(&ctx);
    g_paint[0] = 0;
    hold_rect(&ctx, mode_btn);
    const bool step1 = (s_step_idx == 1u) && strstr(g_paint, "步长→中") != NULL &&
                       strstr(g_paint, "长按=步长") == NULL;
    g_paint[0] = 0;
    hold_rect(&ctx, mode_btn);
    const bool step2 = (s_step_idx == 2u) && strstr(g_paint, "步长→小") != NULL;
    g_paint[0] = 0;
    hold_rect(&ctx, mode_btn);
    const bool step0 = (s_step_idx == 0u) && strstr(g_paint, "步长→大") != NULL;
    const uint8_t step_before = s_step_idx;
    tap_rect(&ctx, mode_btn); // 短按仍切态
    const bool short_is_mode = (s_step_idx == step_before) && (s_mode == 0u);
    s_mode = 1; s_step_idx = 1;
    tap_key(&ctx, 0);
    const bool step_in_param = (s_last_event == REMOTE_EV_PREV && s_last_param == 5u);
    check(step1 && step2 && step0 && short_is_mode && step_in_param &&
              strstr(g_log, "step -> 中") != NULL,
          "40g：模式按钮单行回归——无副字、切档回执行「步长→X」；短按仍切态，档位进 param（1|1<<2=5）");

    /* 40i（43 批）· 唯一隐藏交互的硬判据：短按切态档位不变 / 长按档位+1 模式不变 /
     * 连按三次回默认。此前「模式键短按切态、长按调步长」只靠 40g 顺带覆盖，
     * 本条把它单独立牙——隐藏交互第一次有自己的断言。 */
    reset_all();
    ctx.now_ms = 12000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    app_remote.on_enter(&ctx);
    // ① 短按：切态，档位保持
    s_mode = 1; s_step_idx = 2;
    tap_rect(&ctx, mode_btn);
    const bool short_keeps_step = (s_mode == 0u) && (s_step_idx == 2u);
    // ② 长按：档位 +1（2→0），模式不变
    s_mode = 1; s_step_idx = 2;
    g_paint[0] = 0;
    hold_rect(&ctx, mode_btn);
    const bool hold_keeps_mode = (s_mode == 1u) && (s_step_idx == 0u);
    // ③ 连按三次：0→1→2→0 回默认
    s_mode = 1; s_step_idx = 0;
    hold_rect(&ctx, mode_btn);
    hold_rect(&ctx, mode_btn);
    hold_rect(&ctx, mode_btn);
    const bool triple_back = (s_step_idx == 0u) && (s_mode == 1u);
    check(short_keeps_step && hold_keeps_mode && triple_back,
          "40i：短按切态档位不变 / 长按档位+1 模式不变 / 连按三次回默认");

    /* 39e · 体感：鼠标态左/右倾都带 param=1，只翻页不碰光标。 */
    reset_all();
    ctx.now_ms = 9000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 1;
    ctx.acc = (void*)0x1;
    ctx.sensor_ready = true;
    s_tilt_start_ok = true;
    app_remote.on_enter(&ctx);
    tap_rect(&ctx, rm_tilt_rect());
    const bool cb_ready = (s_tilt_cb != NULL);
    if (cb_ready) s_tilt_cb(REMOTE_EV_TILT_L, 25.0f);
    ctx.now_ms += 100;
    (void)app_remote.on_tick(&ctx);
    const bool tilt_l = (s_last_event == REMOTE_EV_TILT_L && s_last_param == 1u) &&
                        strstr(s_hint_buf, "鼠标") != NULL;
    if (cb_ready) s_tilt_cb(REMOTE_EV_TILT_R, -25.0f);
    ctx.now_ms += 100;
    (void)app_remote.on_tick(&ctx);
    const bool tilt_r = (s_last_event == REMOTE_EV_TILT_R && s_last_param == 1u);
    check(cb_ready && tilt_l && tilt_r,
          "39e：鼠标态左倾 ev10 / 右倾 ev11 均带 param=1（APK 走上下翻页，不移动光标）");

    /* 39k · VOL 不再有长按媒体覆盖：短按/按住都只发一次、param 不含 bit4。 */
    reset_all();
    ctx.now_ms = 10000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 1;
    app_remote.on_enter(&ctx);
    s_step_idx = 0;
    const int sends0 = s_send_calls;
    tap_key(&ctx, 3);
    const bool vol_short = (s_last_event == REMOTE_EV_VOL_UP && s_last_param == 1u &&
                            s_send_calls == sends0 + 1);
    const int sends1 = s_send_calls;
    hold_rect(&ctx, rm_key_rect(3));
    const bool vol_hold = (s_last_event == REMOTE_EV_VOL_UP && s_last_param == 1u &&
                           s_send_calls == sends1 + 1 &&
                           (s_last_param & RM_PARAM_MEDIA_OVERRIDE) == 0u);
    check(vol_short && vol_hold && !strstr(g_log, "hold=vol"),
          "39k：VOL 短按/按住都只发一次 param=1，不含 bit4（媒体覆盖随 41 批废弃）");

    /* 35b · 倾斜帧 param 仍是「当前模式」：鼠标态=1。 */
    reset_all();
    ctx.now_ms = 11000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 1;
    app_remote.on_enter(&ctx);
    s_tilt_start_ok = true;
    ctx.acc = (void*)0x1;
    ctx.sensor_ready = true;
    tap_rect(&ctx, rm_tilt_rect());
    const bool cb_ready2 = (s_tilt_cb != NULL);
    if (cb_ready2) s_tilt_cb(REMOTE_EV_TILT_L, 27.0f);
    ctx.now_ms += 100;
    (void)app_remote.on_tick(&ctx);
    check(cb_ready2 && s_last_event == REMOTE_EV_TILT_L && s_last_param == 1u &&
              strstr(s_hint_buf, "体感") && strstr(s_hint_buf, "鼠标"),
          "35b：倾斜 event=10 带 param=1（鼠标态），回执文案写明模式");
    check(strstr(g_log, "tilt event=10 sent=1 mode=1 ang=+27") != NULL,
          "35j：触发日志含 ang=+27（带符号、与发帧同一角度）");

    /* 40b · 测量先行：300 px 槽位放 40 字文案必须截尾补省略号且不越界；
     * 状态区真路径注入 60 字提示，整行最右沿不得越过可用宽（30476 的机器牙）。 */
    reset_all();
    ctx.now_ms = 12000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 1;
    app_remote.on_enter(&ctx);
    g_paint[0] = 0;
    const int used = rm_text_fit(NULL, UI_MARGIN, 0, 300, 22,
            "长按模式键=调步长 这一段故意写超宽用于测量");
    const bool fit_ok = (used <= 300) && strstr(g_paint, "…") != NULL &&
                        strstr(g_paint, "这一段故意写超宽用于测量") == NULL;
    strcpy(s_hint_buf,
           "长按模式键=调步长 这一段故意写超宽用于测量并在真路径再延长一截");
    g_text_right_max = 0;
    paint_page();
    const bool page_ok = (g_text_right_max <= ui_w() - UI_MARGIN) &&
                         strstr(g_paint, "并在真路径再延长一截") == NULL;
    check(fit_ok && page_ok,
          "40b：超长文案测量→截尾补省略号，最右沿不出可用宽（30476 的机器牙）");

    /* 40h · 提示行「长按模式键=调步长」两态同一句且完整在屏内；
     * 切档回执行 1.6 s 后自动复原提示行（档位值不常占屏）。 */
    s_mode = 1; s_step_idx = 0;
    rm_set_mode_hint();          /* 不继承 40b 注入的长文案，避免用例互相耦合 */
    g_paint[0] = 0;
    g_text_right_max = 0;
    paint_page();
    const bool hint_mouse = strstr(g_paint, "长按模式键=调步长") != NULL &&
                            g_text_right_max <= ui_w() - UI_MARGIN;
    s_mode = 0;
    rm_set_mode_hint();
    g_paint[0] = 0;
    g_text_right_max = 0;
    paint_page();
    const bool hint_video = strstr(g_paint, "长按模式键=调步长") != NULL &&
                            g_text_right_max <= ui_w() - UI_MARGIN;

    reset_all();
    ctx.now_ms = 14000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 1;
    app_remote.on_enter(&ctx);
    hold_rect(&ctx, rm_mode_rect());
    const bool flash_shown = strstr(s_hint_buf, "步长→") != NULL;
    g_paint[0] = 0;
    ctx.now_ms += 2000;
    const app_redraw_t flash_tick = app_remote.on_tick(&ctx);
    const bool flash_gone = flash_tick == APP_REDRAW_AREA &&
                            strcmp(s_hint_buf, "长按模式键=调步长") == 0 &&
                            strstr(g_paint, "长按模式键=调步长") != NULL;
    check(hint_mouse && hint_video && flash_shown && flash_gone,
          "40h：提示行两态同句且完整在屏内；切档回执行「步长→X」1.6 s 后复原（U7）");

    /* 40f · 二态循环回归 + 退出两行常留（U4 复验）。 */
    reset_all();
    ctx.now_ms = 13000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 0;
    app_remote.on_enter(&ctx);
    tap_rect(&ctx, rm_mode_rect());
    paint_page();
    const bool mouse_exits = strstr(g_paint, "物理下键") && strstr(g_paint, "右下角箭头");
    tap_rect(&ctx, rm_mode_rect());
    paint_page();
    const bool video_exits = strstr(g_paint, "物理下键") && strstr(g_paint, "右下角箭头");
    check(mouse_exits && video_exits && s_mode == 0u,
          "40f：二态循环回归，鼠标/视频两态退出两行都常留（U4 复验）");

    printf("app_remote_host_test: %d checks, %d red\n", s_checks, s_red);
    return s_red == 0 ? 0 : 1;
}
