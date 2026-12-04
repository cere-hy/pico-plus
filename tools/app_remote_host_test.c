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
bool push_sink_remote_evt_send(uint8_t event) {
    s_send_calls++;
    s_last_event = event;
    snprintf(s_send_mode, sizeof s_send_mode, "%s", s_link_up ? "sent" : "not_ready");
    return s_link_up;
}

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
    s_send_mode[0] = 0;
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

    printf("app_remote_host_test: %d checks, %d red\n", s_checks, s_red);
    return s_red == 0 ? 0 : 1;
}
