/* SPDX-License-Identifier: Apache-2.0
 * 中文：35 批 —— 遥控页（app_remote）宿主用例，组 32 的固件半（32a/32b/32c）。
 *
 * 直接把产线文件 app_remote.c 编进来（#include），因此能看见它的静态量：九宫格
 * 事件表、提示行、链路态。push_sink / ui_kit / settings 全部是本文件的桩，桩只
 * 记录「被调用了几次、参数是什么」，不替被测代码做判断。
 *
 * 咬三件事：
 *  32a 退出提示文案在位且九宫格 Home/Back 仍发 9/8；本页不接管物理键、不改功能菜单
 *  32b 进页无链路 → push_sink_arm 被调用一次、状态区显示等待、按键走 not_ready 而非静默
 *  32c 链路 false→true → on_tick 自行刷新为「已连接」，无需退页重进
 *
 * 39 批续咬两件：37h 翻页键 param=模式（0/1/2）而其余八键恒 0——35g 的
 * 「PAGE 仍 param=0」旧断言就此作废；39a 模式键三态循环与网格态文案/写回。
 *
 * 32g（壁纸不上屏覆盖）是源码结构判据，见 tools/remote_wallpaper_yield_test.py。
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

/* ---- 日志捕获：esp_log.h 的桩是空函数，这里换成可读的实现 ---- */
static char g_log[4096];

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
    g_paint[0] = 0;
    g_log[0] = 0;
}

static void paint_page(void) {
    g_paint[0] = 0;
    app_remote.render(NULL, NULL);
}

int main(void) {
    app_ctx_t ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.now_ms = 1000;

    /* 32a · 退出提示在位；Home/Back 仍 9/8；本页不接管物理键。 */
    reset_all();
    paint_page();
    const bool hint_ok = strstr(g_paint, "物理下键") && strstr(g_paint, "功能菜单") &&
                         strstr(g_paint, "首页") && strstr(g_paint, "右下角箭头");
    const bool keys_ok = k_keys[4].ev == REMOTE_EV_HOME && k_keys[4].ev == 9u &&
                         k_keys[7].ev == REMOTE_EV_BACK && k_keys[7].ev == 8u;
    // 点一次「主页」与一次「返回」，确认发出去的仍是 9/8（不是新号）。
    const EpdRect rh = rm_key_rect(4), rb = rm_key_rect(7);
    cst836u_touch_t th = {.touched = true, .x = (uint16_t)(rh.x + rh.width / 2),
                          .y = (uint16_t)(rh.y + rh.height / 2)};
    cst836u_touch_t tb = {.touched = true, .x = (uint16_t)(rb.x + rb.width / 2),
                          .y = (uint16_t)(rb.y + rb.height / 2)};
    (void)app_remote.on_touch(&ctx, &th);
    const uint8_t ev_home = s_last_event;
    (void)app_remote.on_touch(&ctx, &tb);
    const uint8_t ev_back = s_last_event;
    const bool menu_untouched = !app_remote.owns_keys && app_remote.on_power_short == NULL;
    check(hint_ok && keys_ok && ev_home == 9u && ev_back == 8u && menu_untouched,
          "32a：退出提示（物理下键/功能菜单/首页/右下箭头）在位；Home/Back 仍发 9/8；不接管物理键");

    /* 32b · 进页无链路 → arm 一次 + 等待提示 + 按键 not_ready。 */
    reset_all();
    ctx.now_ms = 1000;
    app_remote.on_enter(&ctx);
    paint_page();
    const bool wait_shown = strstr(g_paint, "等待手机连接") != NULL;
    const EpdRect r0 = rm_key_rect(0);
    cst836u_touch_t t0 = {.touched = true, .x = (uint16_t)(r0.x + r0.width / 2),
                          .y = (uint16_t)(r0.y + r0.height / 2)};
    const app_redraw_t red0 = app_remote.on_touch(&ctx, &t0);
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
    cst836u_touch_t tt = {.touched = true, .x = (uint16_t)(rt.x + rt.width / 2),
                          .y = (uint16_t)(rt.y + rt.height / 2)};
    const app_redraw_t r_on = app_remote.on_touch(&ctx, &tt);
    paint_page();
    const bool on_ok = (r_on == APP_REDRAW_AREA) && s_tilt_start_calls == 1 &&
                       app_remote_tilt_running() && strstr(g_paint, "体感：开") != NULL;

    // 链路掉线：强制关
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    ctx.now_ms = 1200;
    (void)app_remote.on_tick(&ctx);
    s_link_up = false;
    s_state = PUSH_STATE_WINDOW;
    ctx.now_ms = 1400;
    (void)app_remote.on_tick(&ctx);
    const bool link_down_off = !app_remote_tilt_running() && s_tilt_stop_calls >= 1;

    // 再开一次，然后退页
    (void)app_remote.on_touch(&ctx, &tt);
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

    /* 37h · 翻页键 param=模式（35g 旧断言「PAGE 仍 param=0」作废），其余八键恒 0。
     *
     * 为什么旧断言必须作废：九宫格翻页键在 39 批成了「三态共用键」——视频/阅读下它
     * 仍是翻页（param 0/1，与 35 批逐字节同），网格下它是确认（param=2）。旧断言
     * 「恒 0」会把新语义判成回归，所以判据随批改，而不是让实现迁就旧判据。
     */
    reset_all();
    ctx.now_ms = 2000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 0;
    app_remote.on_enter(&ctx);
    const EpdRect rp = rm_key_rect(6);
    cst836u_touch_t tp = {.touched = true, .x = (uint16_t)(rp.x + rp.width / 2),
                          .y = (uint16_t)(rp.y + rp.height / 2)};
    bool page_param_ok = true;
    for (uint8_t m = 0; m < 3; m++) {
        s_mode = m;
        (void)app_remote.on_touch(&ctx, &tp);
        if (!(s_last_event == REMOTE_EV_PAGE && s_last_param == (uint32_t)m)) page_param_ok = false;
    }
    // 其余八键：任何模式下 param 都必须是 0（模式语义只属于翻页与倾斜）。
    bool others_zero = true;
    s_mode = 2;
    for (int i = 0; i < 9; i++) {
        if (i == 6) continue;
        const EpdRect r = rm_key_rect(i);
        cst836u_touch_t t = {.touched = true, .x = (uint16_t)(r.x + r.width / 2),
                             .y = (uint16_t)(r.y + r.height / 2)};
        (void)app_remote.on_touch(&ctx, &t);
        if (s_last_param != 0u || s_last_event != k_keys[i].ev) others_zero = false;
    }
    check(page_param_ok && others_zero,
          "37h：翻页键 param=模式(0/1/2)，其余八键 param 恒 0（35g 旧断言作废）");

    /* 39a · 模式键三态循环 0→1→2→0；网格态文案与写回都在。 */
    reset_all();
    ctx.now_ms = 4000;
    s_mode_saved = 0;
    app_remote.on_enter(&ctx);
    const EpdRect rm_btn = rm_mode_rect();
    cst836u_touch_t tm = {.touched = true, .x = (uint16_t)(rm_btn.x + rm_btn.width / 2),
                          .y = (uint16_t)(rm_btn.y + rm_btn.height / 2)};
    bool cycle_ok = (s_mode == 0u);
    (void)app_remote.on_touch(&ctx, &tm);
    cycle_ok = cycle_ok && s_mode == 1u;
    (void)app_remote.on_touch(&ctx, &tm);
    cycle_ok = cycle_ok && s_mode == 2u && s_mode_saved == 2u;
    paint_page();
    const bool grid_text = strstr(g_paint, "模式：网格") != NULL &&
                           strstr(s_hint_buf, "翻页=确认") != NULL;
    (void)app_remote.on_touch(&ctx, &tm);
    cycle_ok = cycle_ok && s_mode == 0u && s_mode_saved == 0u;
    paint_page();
    check(cycle_ok && grid_text && strstr(g_paint, "模式：视频") != NULL,
          "39a：模式键三态循环 0→1→2→0，网格态文案与 settings 写回在位");

    printf("app_remote_host_test: %d checks, %d red\n", s_checks, s_red);

    /* 35b · 倾斜帧的 param 必须是「当前模式」（阅读=1），不是常量 0。 */
    reset_all();
    ctx.now_ms = 3000;
    s_link_up = true;
    s_state = PUSH_STATE_CONNECTED;
    s_mode_saved = 1;
    app_remote.on_enter(&ctx);
    s_tilt_start_ok = true;
    ctx.acc = (void*)0x1;
    ctx.sensor_ready = true;
    const EpdRect rt_b = rm_tilt_rect();
    cst836u_touch_t ttb = {.touched = true, .x = (uint16_t)(rt_b.x + rt_b.width / 2),
                           .y = (uint16_t)(rt_b.y + rt_b.height / 2)};
    (void)app_remote.on_touch(&ctx, &ttb); // 开体感
    const bool cb_ready = (s_tilt_cb != NULL);
    if (cb_ready) s_tilt_cb(REMOTE_EV_TILT_L, 27.0f); // 模拟任务上下文回调（带角度）
    ctx.now_ms = 3100;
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
