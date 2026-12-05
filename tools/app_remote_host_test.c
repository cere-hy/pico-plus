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
void ui_text(uint8_t* fb, int x, int y_top, int px, const char* text,
             enum EpdFontFlags align, bool inverted) {
    (void)fb; (void)x; (void)y_top; (void)px; (void)align; (void)inverted; paint_add(text);
}
void ui_hairline(uint8_t* fb, int y, int x, int w, uint8_t color) {
    (void)fb; (void)y; (void)x; (void)w; (void)color;
}
/* 37 批：状态区抹底。桩不碰像素，但要吞掉 NULL fb（32a 的 render 就是 NULL）。 */
void ui_fill_round_rect(uint8_t* fb, EpdRect r, int radius, uint8_t color) {
    (void)fb; (void)r; (void)radius; (void)color;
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

/// 38a 的期望值：导航态 ev3..7 带模式（+步长）；其余恒 0。
static uint32_t expected_param(uint8_t mode, uint8_t ev, uint8_t step) {
    if (ev >= REMOTE_EV_PREV && ev <= REMOTE_EV_PAGE && mode >= 2u)
        return (uint32_t)mode | ((uint32_t)step << 2);
    return 0u;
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
    s_mode_saved = 1; // 上次会话停在「阅读」
    app_remote.on_enter(&ctx);
    paint_page();
    const bool enter_off = (s_tilt_start_calls == 0) && !app_remote_tilt_running() && !s_tilt_on;
    const bool mode_kept = strstr(g_paint, "模式：阅读") != NULL;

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
    const bool mode_still = strstr(g_paint, "模式：阅读") != NULL;

    check(enter_off && mode_kept && on_ok && link_down_off && on_again && exit_off &&
              reenter_off && mode_still,
          "35d：进页默认关/断连强制关/退页收摊/再进页默认关且模式记忆保留");

    /* 38a · 四态×九键 param 矩阵逐格。 */
    reset_all();
    ctx.now_ms = 5000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    app_remote.on_enter(&ctx);
    int bad_cells = 0;
    int first_bad_m = -1, first_bad_i = -1;
    uint32_t first_bad_got = 0, first_bad_want = 0;
    for (uint8_t m = 0; m < 4; m++) {
        for (int i = 0; i < 9; i++) {
            s_mode = m;
            s_step_idx = 0;
            tap_key(&ctx, i);
            const uint32_t want = expected_param(m, k_keys[i].ev, 0);
            if (s_last_event != k_keys[i].ev || s_last_param != want) {
                if (bad_cells == 0) { first_bad_m = m; first_bad_i = i;
                                      first_bad_got = s_last_param; first_bad_want = want; }
                bad_cells++;
            }
        }
    }
    check(bad_cells == 0 && s_send_calls == 36,
          "38a：四态×九键 param 矩阵逐格（0/1 态 ev3..7 恒 0，导航态带模式；36 格全发）");
    if (bad_cells) {
        printf("  首个错格 mode=%d key=%d got=%u want=%u\n", first_bad_m, first_bad_i,
               (unsigned)first_bad_got, (unsigned)first_bad_want);
    }

    // 38a 的显式半边：0/1 态 ev3..7 一个都不能带非 0（这是 40 批对 39 批的修正）。
    bool zero_ok = true;
    for (uint8_t m = 0; m < 2 && zero_ok; m++) {
        s_mode = m;
        for (int i = 0; i < 9; i++) {
            if (k_keys[i].ev < REMOTE_EV_PREV || k_keys[i].ev > REMOTE_EV_PAGE) continue;
            tap_key(&ctx, i);
            if (s_last_param != 0u) zero_ok = false;
        }
    }
    check(zero_ok, "38a：0/1 态 ev3..7 恒 param=0（39 批「翻页键无条件带模式」作废）");

    /* 38g · 阅读态翻页键回到 param=0（上滑），与 35 批逐字节同。 */
    reset_all();
    ctx.now_ms = 6000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 1;
    app_remote.on_enter(&ctx);
    g_log[0] = 0;
    tap_key(&ctx, 6); // PAGE
    check(s_last_event == REMOTE_EV_PAGE && s_last_param == 0u &&
              strstr(g_log, "tap event=7 param=0") != NULL,
          "38g：阅读态翻页键 ev7 param=0（上滑），与 35 批逐字节同");

    /* 38f · BACK/PLAY/PAUSE/HOME 四态语义不变、param 恒 0。 */
    bool complete = true;
    const int fixed_idx[4] = {1, 8, 7, 4}; // PLAY / PAUSE / BACK / HOME
    for (uint8_t m = 0; m < 4 && complete; m++) {
        s_mode = m;
        for (int k = 0; k < 4; k++) {
            tap_key(&ctx, fixed_idx[k]);
            if (s_last_event != k_keys[fixed_idx[k]].ev || s_last_param != 0u) complete = false;
        }
    }
    check(complete, "38f：BACK/PLAY/PAUSE/HOME 四态事件与 param 不变（完备性三问的机器牙）");

    /* 38b · 键面换字与退态复原。 */
    reset_all();
    ctx.now_ms = 7000;
    app_remote.on_enter(&ctx);
    s_mode = 2;
    paint_page();
    const bool grid_face = strstr(g_paint, "上移") && strstr(g_paint, "下移") &&
                           strstr(g_paint, "左移") && strstr(g_paint, "右移") &&
                           strstr(g_paint, "确认") && !strstr(g_paint, "音量+");
    s_mode = 3;
    paint_page();
    const bool mouse_face = strstr(g_paint, "轻点") && strstr(g_paint, "上移") &&
                            !strstr(g_paint, "确认") && !strstr(g_paint, "翻页=确认");
    s_mode = 0;
    paint_page();
    const bool restored = strstr(g_paint, "上一") && strstr(g_paint, "下一") &&
                          strstr(g_paint, "音量+") && strstr(g_paint, "音量-") &&
                          strstr(g_paint, "翻页") && !strstr(g_paint, "上移");
    check(grid_face && mouse_face && restored,
          "38b：网格/鼠标态六键换字（含翻页→确认/轻点），退回 0 态逐字复原");

    /* 38i · 状态区预算 + 操作提示替换通用行 + 退出提示常留。 */
    s_mode = 2;
    rm_set_mode_hint();
    paint_page();
    const bool grid_hint = strstr(s_hint_buf, "方向键=移动") && strstr(s_hint_buf, "翻页=确认") &&
                           !strstr(s_hint_buf, "点按发送");
    const bool exits_kept = strstr(g_paint, "物理下键") && strstr(g_paint, "右下角箭头");
    const bool budget = (160 + 28 <= RM_STATUS_H) && (RM_STATUS_H <= 200);
    check(grid_hint && exits_kept && budget,
          "38i：操作提示替换「点按发送」行、退出两行常留、状态区 188/190 ≤ 200 px");

    /* 38j · 模式键长按循环步长 80→40→20→80；param 第 2..3 位带步长。 */
    reset_all();
    ctx.now_ms = 8000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 3;
    app_remote.on_enter(&ctx);
    const EpdRect mode_btn = rm_mode_rect();
    hold_rect(&ctx, mode_btn);
    const bool step1 = (s_step_idx == 1u) && strstr(s_hint_buf, "步长40") != NULL;
    hold_rect(&ctx, mode_btn);
    const bool step2 = (s_step_idx == 2u) && strstr(s_hint_buf, "步长20") != NULL;
    hold_rect(&ctx, mode_btn);
    const bool step0 = (s_step_idx == 0u) && strstr(s_hint_buf, "步长80") != NULL;
    // 步长短按仍是切态，不是切步长。
    const uint8_t step_before = s_step_idx;
    tap_rect(&ctx, mode_btn);
    const bool short_is_mode = (s_step_idx == step_before) && (s_mode == 0u);
    // 步长进 param：mode=3、step=1 → 3 | (1<<2) = 7。
    s_mode = 3;
    s_step_idx = 1;
    tap_key(&ctx, 0); // PREV
    const bool step_in_param = (s_last_event == REMOTE_EV_PREV && s_last_param == 7u);
    check(step1 && step2 && step0 && short_is_mode && step_in_param &&
              strstr(g_log, "step -> 40 px") != NULL,
          "38j：模式键长按 80→40→20→80，短按仍切态，跳过 param 第 2..3 位（3|1<<2=7）");

    /* 38k · VOL 短按=方向（导航态）、长按=媒体音量（bit4），长按不补短按。 */
    reset_all();
    ctx.now_ms = 9000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 2;
    app_remote.on_enter(&ctx);
    tap_key(&ctx, 3); // VOL+ 短按
    const bool vol_short = (s_last_event == REMOTE_EV_VOL_UP && s_last_param == 2u);
    const int sends_before_hold = s_send_calls;
    hold_rect(&ctx, rm_key_rect(3)); // VOL+ 长按
    const bool vol_long = (s_last_event == REMOTE_EV_VOL_UP &&
                           s_last_param == (2u | RM_PARAM_MEDIA_OVERRIDE)) &&
                          (s_send_calls == sends_before_hold + 1) &&
                          strstr(g_log, "hold=vol") != NULL;
    // 0 态没有长按语义：按下即发、param=0。
    s_mode = 0;
    const int sends_before_media = s_send_calls;
    press_rect(&ctx, rm_key_rect(3));
    const bool media_direct = (s_last_event == REMOTE_EV_VOL_UP && s_last_param == 0u &&
                               s_send_calls == sends_before_media + 1);
    s_touch.touched = false;
    (void)app_remote.on_tick(&ctx);
    check(vol_short && vol_long && media_direct,
          "38k：VOL 短按=方向(param=2)、长按=媒体(param=2|16、只发一次)、0 态按下即发 param=0");

    /* 39a → 40a · 模式键四态循环 0→1→2→3→0；网格/鼠标文案与写回。 */
    reset_all();
    ctx.now_ms = 10000;
    s_mode_saved = 0;
    app_remote.on_enter(&ctx);
    bool cycle_ok = (s_mode == 0u);
    tap_rect(&ctx, mode_btn);
    cycle_ok = cycle_ok && s_mode == 1u;
    tap_rect(&ctx, mode_btn);
    cycle_ok = cycle_ok && s_mode == 2u && s_mode_saved == 2u;
    paint_page();
    const bool grid_text = strstr(g_paint, "模式：网格") != NULL &&
                           strstr(s_hint_buf, "翻页=确认") != NULL;
    tap_rect(&ctx, mode_btn);
    cycle_ok = cycle_ok && s_mode == 3u && s_mode_saved == 3u;
    paint_page();
    const bool mouse_text = strstr(g_paint, "模式：鼠标") != NULL &&
                            strstr(s_hint_buf, "翻页轻点") != NULL;
    tap_rect(&ctx, mode_btn);
    cycle_ok = cycle_ok && s_mode == 0u && s_mode_saved == 0u;
    paint_page();
    check(cycle_ok && grid_text && mouse_text && strstr(g_paint, "模式：视频") != NULL,
          "40a：模式键四态循环 0→1→2→3→0，网格/鼠标文案与 settings 写回在位");

    /* 35b · 倾斜帧的 param 必须是「当前模式」（阅读=1），不是常量 0。 */
    reset_all();
    ctx.now_ms = 11000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 1;
    app_remote.on_enter(&ctx);
    s_tilt_start_ok = true;
    ctx.acc = (void*)0x1;
    ctx.sensor_ready = true;
    tap_rect(&ctx, rm_tilt_rect()); // 开体感
    const bool cb_ready = (s_tilt_cb != NULL);
    if (cb_ready) s_tilt_cb(REMOTE_EV_TILT_L, 27.0f); // 模拟任务上下文回调（带角度）
    ctx.now_ms += 100;
    (void)app_remote.on_tick(&ctx); // 主循环消费回执
    check(cb_ready && s_last_event == REMOTE_EV_TILT_L && s_last_param == 1u &&
              strstr(s_hint_buf, "体感") && strstr(s_hint_buf, "阅读"),
          "35b：倾斜 event=10 带 param=1（当前模式），回执文案写明模式");
    // 35j：发帧日志必须带同源角度（现场判读竖屏零点用），且是带符号格式。
    check(strstr(g_log, "tilt event=10 sent=1 mode=1 ang=+27") != NULL,
          "35j：触发日志含 ang=+27（带符号、与发帧同一角度）");

    printf("app_remote_host_test: %d checks, %d red\n", s_checks, s_red);
    return s_red == 0 ? 0 : 1;
}
