/* 中文：调度测试替身。/ English: Scheduler test shim. */
#pragma once
#include "common.h"
#define UI_LONG_PRESS_MS 500
#define UI_SWIPE_MIN_PX 120
#define UI_TOUCH_SLOP_PX 24
#define UI_LOCK_WIDTH 684
#define UI_LOCK_HEIGHT 1216
EpdRect ui_content_refresh_area(void);
static inline void ui_text_set_system_scale(bool enabled) { (void)enabled; }
static inline void ui_text_set_system_font(bool enabled) { (void)enabled; }

#define UI_SETTLE_DU_MAX 6
#define UI_SETTLE_IDLE_MS 2000

// gen26.5 M2 Step9：ai_reader 版面用到的绘制原语声明。签名与真头逐字对齐
// （main/ui/ui_kit.h L128/L138/L148/L161/L164/L238/L304、main/ui/ui_nav.h L16），
// 实现由各宿主测试自备（app_loop 测试链对这几个符号零调用，加声明不产生引用）。
// gen26.5 M2 Step9: declarations for the drawing primitives ai_reader's layout
// uses. Signatures match the real headers verbatim; implementations are
// supplied by each host test (the app_loop test chain calls none of these, so
// adding declarations creates no references).
void ui_text(uint8_t* framebuffer, int x, int y_top, int px, const char* text,
             enum EpdFontFlags align, bool inverted);
// gen26.6.3：详解正文改走 ui_text_fixed（与词卡同族、不随阅读字号缩放）。
// gen26.6.3: the detail body now draws with ui_text_fixed (same family as the
// card, no reading-scale).
void ui_text_fixed(uint8_t* framebuffer, int x, int y_top, int px, const char* text,
                   enum EpdFontFlags align, bool inverted);
int ui_text_fixed_width_px(int px, const char* text);
void ui_text_fixed_vc(uint8_t* framebuffer, int x, int center_y, int px, const char* text,
                      enum EpdFontFlags align, bool inverted);
int ui_text_title_fit(char* text, int preferred_px, int width, const char* font_sample);
void ui_text_title_vc(uint8_t* fb, int x, int center_y, int px, const char* text,
                      const char* font_sample, enum EpdFontFlags align);

// gen26.6.5：阅读字体优先的正文绘制与同源度量（宿主侧由测试记录桩实现）。
// gen26.6.5: reader-face-first body drawing and its same-source metrics
// (implemented by the test's recording stubs).
void ui_text_reader(uint8_t* fb, int x, int y_top, int px, const char* text);
int ui_text_reader_advance_px(int px, uint32_t codepoint);
bool ui_text_reader_uses_ttf(const char* text);
int ui_text_reader_cap_px(int px);
void ui_hairline(uint8_t* framebuffer, int y, int x, int w, uint8_t color);
// M3-B：情景卡引用条的底色/竖条用它填充。/ M3-B: the quote strip's wash and bar.
void ui_fill_rect_fast(EpdRect rect, uint8_t gray, uint8_t* framebuffer);
void ui_clear_page(uint8_t* framebuffer);
void ui_nav_status(uint8_t* fb);

// 35 批：app_remote 宿主用例用到的版式常量与绘制原语。签名与 main/ui/ui_kit.h
// 逐字对齐；实现由 app_remote 用例自备（其它 harness 不引用，故只有声明）。
// 35th batch: layout constants and primitives used by the app_remote host test.
// Signatures match main/ui/ui_kit.h verbatim; the test supplies the bodies.
#define UI_MARGIN 40
#define UI_CONTENT_TOP 176
#define UI_PX_CAPTION 28
#define UI_PX_LABEL_SM 28
#define UI_PX_BTN 34
#define UI_BTN_RADIUS 14
// 逻辑屏固定竖版 684×1216（与 app_loop 用例的竖屏默认一致）。
static inline int ui_w(void) { return 684; }
static inline int ui_h(void) { return 1216; }
int ui_draw_header(uint8_t* framebuffer, const char* title, const char* subtitle);
void ui_draw_button(uint8_t* framebuffer, EpdRect rect, const char* label, bool on);
void ui_draw_choice_round_rect(uint8_t* framebuffer, EpdRect rect, int radius, bool on);
void ui_text_box(uint8_t* fb, EpdRect box, int px, const char* text,
                 enum EpdFontFlags align, bool inverted);
bool ui_rect_hit(EpdRect rect, uint16_t x, uint16_t y);

// 37 批：状态区局部刷新要先抹底再画字。签名与 main/ui/ui_kit.h 一致。
// 37th batch: the status band is cleared before repainting; same signature.
void ui_fill_round_rect(uint8_t* framebuffer, EpdRect rect, int radius, uint8_t color);
