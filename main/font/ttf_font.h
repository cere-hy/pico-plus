/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 可变 TTF 字形缓存：卡上字体或内置子集，按字重光栅化后画到 framebuffer。
 *
 * Variable TTF glyph cache: SD fonts or the built-in subset, rasterized
 * at the current weight onto the framebuffer.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "epdiy.h"
#include "esp_err.h"

#define TTF_SIZE_SMALL 0
#define TTF_SIZE_LARGE 1

#define TTF_FONT_MAX 24
#define TTF_FONT_NAME_MAX 64
#define TTF_FONT_PATH_MAX 160

typedef struct {
    char name[TTF_FONT_NAME_MAX];
    char path[TTF_FONT_PATH_MAX];
} ttf_font_item_t;

typedef struct {
    uint32_t glyphs;
    uint32_t hits;
    uint32_t misses;
    int64_t read_us;
    int64_t raster_us;
    int64_t total_us;

    /* ---- 49 批：字体链路观测位（全部 additive） ----------------------------
     * 只在 bench_on / probe 窗口内累加；窗口外恒为 0，执行路径不受影响。
     * 49-batch observability, additive only: counters stay zero outside a probe
     * window and never alter the drawing path.
     * ---------------------------------------------------------------------- */
    uint32_t raster_calls;      ///< 进入栅格化的次数 / rasterize entries
    /* 56 批：光栅口径证伪。累计本轮光栅字形的轮廓点数（简单字形 = 末控制点下标 +1，
     * 复合字形 = 各组件递归之和）。只读 glyf 头，不解析轮廓、不进 stb 调用，且在
     * ft 计时窗口**之外**累加，所以 pts 只增读数、不动被测值。
     * 56: rasterizer-denominator check. Total contour points of every glyph rasterized
     * in this window. Reads only the glyf header (no outline parse, no stb call) and
     * accumulates *outside* the ft timing window, so it adds a reading, not cost. */
    uint32_t raster_pts;
    int64_t raster_sd_us;       ///< 栅格化期间真正落在 SD read() 的时间
    int64_t raster_ft_us;       ///< 栅格化期间 stb 计算（扣掉 SD 与分配/描边）
    int64_t raster_alloc_us;    ///< 字形位图分配耗时
    int64_t raster_stroke_us;   ///< 描边滤波耗时（bionic/字重调整共用）
    uint32_t fio_calls;         ///< file_read_at 调用次数（含命中）
    uint32_t fio_map_calls;     ///< 整表映射/前缀命中（memcpy 路径）
    uint32_t fio_sd_calls;      ///< 真正下发 SD 的块读次数
    uint32_t fio_bytes;         ///< 累计取字节
    uint32_t fio_sd_bytes;      ///< 其中来自 SD 的字节
    int64_t fio_sd_us;          ///< SD read() 累计耗时
    int64_t fio_mem_us;         ///< 映射/块缓存 memcpy 累计耗时
    uint32_t blk_hit;           ///< 4KB 块命中次数
    uint32_t blk_miss;          ///< 4KB 块未命中次数
    /* ---- 51 批：读路径归因（additive） -------------------------------------
     * map  = io_from_map 整表命中，零 SD；
     * blk  = 4KB 块缓存（含预热批量装载）；
     * inner= 缓存未建立时的裸读（栅格化内部直读），映射必须一并覆盖它。
     * 51-batch read-path attribution; inner is the raw read the map has to absorb.
     * ---------------------------------------------------------------------- */
    uint32_t fio_src_map;       ///< 整表映射命中次数
    uint32_t fio_src_blk;       ///< 块缓存路径次数
    uint32_t fio_src_inner;     ///< 裸读（缓存外）次数
    uint32_t cache_store;       ///< 新字形入缓存条数
    uint32_t cache_evict;       ///< LRU 淘汰条数
    uint32_t cache_drop;        ///< 整缓存清空丢弃条数
    uint32_t cache_total_kb;    ///< 采点时刻全部槽占用（KB）
    uint32_t cache_limit_kb;    ///< 预算（KB）
    uint32_t fault_gid0;        ///< 缺字/gid=0/装载失败
    uint32_t fault_arena;       ///< 缓存命中
    uint32_t fault_raster;      ///< 走栅格化
    uint32_t raster_by_prep;    ///< 预排线程触发
    uint32_t raster_by_render;  ///< 前台绘制触发
    uint32_t raster_by_bionic;  ///< 触发时正处 bionic 加粗段
    uint32_t mem_internal_min_kb;  ///< 内部堆历史最低（bootbb 同源）
    uint32_t mem_internal_free_kb; ///< 采点内部堆可用
    uint32_t mem_psram_free_kb;    ///< PSRAM 可用
    uint32_t mem_psram_largest_kb; ///< PSRAM 最大连续块
    /* ---- 57 批：纯命中帧的取用账（additive） -------------------------------
     * 56 的盲区：只有命中、没有栅格时，dump 整段静默，124 ms 的命中次数只能
     * 借邻帧推。这里把命中次数与命中耗时单独记下来，纯命中帧也能出一行。
     * 57-batch: a pure-hit frame used to print nothing; count hits and hit time
     * so the frame can account for its own get_glyph cost.
     * ---------------------------------------------------------------------- */
    uint32_t hit_calls;            ///< 命中取用次数（本窗口）
    int64_t hit_us;                ///< 命中取用累计耗时（本窗口）
} ttf_bench_stats_t;

/* ---- 57 批：首屏贴图三点拆解 ---------------------------------------------
 * blit 窗口由 draw_reader 打开/关闭：mix = 字形像素混合（blit_glyph），
 * row = 排版循环本体（warm/取字之外的推进与行内收尾），glyph = get_glyph。
 * 三点都直接计时，不拿 ink 减出来兜底；clear 在 ink 窗口之外，单列。
 * 57-batch: three directly-timed blit counters plus the get_glyph account.
 * Nothing is derived by subtracting ink; clear sits outside the ink window.
 * ------------------------------------------------------------------------ */
typedef struct {
    int64_t mix_us;        ///< 字形逐像素混合
    int64_t row_us;        ///< 行循环本体（不含取字、混合与 warm）
    int64_t glyph_us;      ///< get_glyph（命中+栅格）
    int64_t hit_us;        ///< 其中命中取用耗时
    uint32_t glyph_calls;  ///< get_glyph 调用次数
    uint32_t hit_calls;    ///< 其中命中次数
    /* ---- 58：warm 拆桶 + 绘制期 IO 分账 -------------------------------- */
    int64_t warm_us;       ///< warm_runs()（每行一次，含块预读 flush）
    int64_t fio_sd_us;     ///< 绘制窗口内的 SD 读用时
    uint32_t fio_sd_calls; ///< 绘制窗口内的 SD 读次数
    uint32_t fio_hit;      ///< 块命中次数
    uint32_t fio_miss;     ///< 块未命中（实读）块数
    uint32_t fio_bytes;    ///< 实读字节
    /* 58b：warm 明细三列，与 fio(draw) 对表判合并率 */
    uint32_t warm_blocks;  ///< warm 实际装载的块数
    uint32_t warm_bytes;   ///< warm 实际读到的字节
    uint32_t warm_calls;   ///< warm 发起的读次数（合并后）
    int64_t pre_glyph_us;  ///< 本窗口清零前已累计的取字（measure 期份额）
    uint32_t raster_n;     ///< 绘制窗口内现栅格字形数（miss）
    int64_t raster_us;     ///< 绘制窗口内栅格累计耗时
} ttf_blit_stats_t;

void ttf_blit_probe_reset(void);
void ttf_blit_probe_read(ttf_blit_stats_t *out);
/// 锁外打印纯命中摘要：`glyph hit=N hit_us=Xus avg=Yus (probe)`。
/// Print the pure-hit summary outside the draw lock.
void ttf_blit_hit_log(uint32_t hit_calls, int64_t hit_us);

/* 58b：512 KB 顺序读带宽（MB/s），开书首次调用生效；整页 warm 立不立项只认这个数。 */
void ttf_io_bench_seq(void);


#define TTF_FONT_BUILTIN "builtin"

/// 同时驻留的字体数。0 号槽固定给系统字体，1..N 按需装载书籍内嵌字体。
/// Resident faces. Slot 0 is always the system face; slots 1..N hold embedded book faces.
#define TTF_FONT_SLOTS 4
#define TTF_FONT_SLOT_SYSTEM 0

/// 初始化全部槽位；可重复调用。/ Initialise every slot; idempotent.
void ttf_font_slots_init(void);
/// 把一块 TTF 内存装进空闲槽，返回槽号；槽满或字体无效返回 -1。
/// 引擎接管 data，装载失败或关闭槽位时释放，调用方之后不得再碰它。
/// Load a TTF image into a free slot; returns the slot, or -1 when full or invalid.
/// The engine takes ownership of data and frees it on failure or on slot close.
int ttf_font_open_mem(uint8_t* data, size_t len, const char* label);
/// 选定后续 ttf_* 调用作用在哪个槽；越界忽略。返回原槽号。
/// Pick the slot later ttf_* calls act on; out-of-range is ignored. Returns the previous slot.
int ttf_font_select(int slot);
int ttf_font_selected(void);
bool ttf_font_slot_ready(int slot);
/// 该槽的 cmap 是否覆盖 text 的每个字符；槽未就绪时返回 false。
/// Whether the slot's cmap covers every character of text; false when the slot is empty.
bool ttf_font_slot_has_text(int slot, const char* text);
/// 关闭 0 号以外的所有槽并释放其字节，游标回到系统字体。
/// Close every slot but 0, free its bytes, and put the cursor back on the system face.
void ttf_font_close_embedded(void);

/// 灰阶覆盖率伽马统一到 ui_gray_lut.h 的 UI_GRAY_GAMMA，文字与图片共用同一条曲线。
/// Gray coverage gamma now lives in UI_GRAY_GAMMA (ui_gray_lut.h), shared by glyphs and images.

esp_err_t ttf_font_init(void);
esp_err_t ttf_font_open(const char* path);
esp_err_t ttf_font_open_builtin(void);
bool ttf_font_is_builtin(void);
bool ttf_font_path_is_builtin(const char* path);
void ttf_font_unload(void);
int ttf_font_scan(void);
int ttf_font_count(void);
const ttf_font_item_t* ttf_font_item(int index);
const char* ttf_font_path(void);
const char* ttf_font_display_name(void);
/// 已知随附字体的中文名称；未知名称原样返回。/ Chinese names for bundled fonts; unknown names pass through.
const char* ttf_font_localized_name(const char* stem);
bool ttf_font_ready(void);
/// 只检查当前字体的字符映射，不读卡、不生成字形或切换字体。
/// Check only the active cmap, without card reads, rasterization or font changes.
bool ttf_font_has_text(const char *text);
int ttf_ascender(int size);
int ttf_ascender_px(int pixel_height);
/// 将设计的 em 字号换算为活动字体的原生栅格高度，不缩放字形位图。
/// Convert a design em size to the active face's native raster height without bitmap scaling.
int ttf_em_height_px(int em_size);

#include "ttf_justify.h"
#include "ttf_kern.h"

void ttf_draw_text(
    uint8_t* framebuffer, int x, int y, int size, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
);

/// 返回绘制结束时的笔位（不是墨迹右缘）。度量与绘制同源由 `tools/typography_gate1.py`
/// 用这个返回值做**零差值**断言——改成 void 就等于把门 1 的眼睛蒙上。
/// Returns the pen position after the last glyph (not the ink edge). Gate 1 asserts
/// measure == this value with zero tolerance; making it void blinds that gate.
int ttf_draw_text_px(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
);
/// 将活动字体的原生字形写入有界覆盖率遮罩，复用现有字形缓存，不切换字库。
/// Rasterize the active native face into a bounded coverage mask, reusing its glyph cache.
bool ttf_text_mask_px(uint8_t *mask, unsigned width, unsigned height, int x,
                      int baseline, int pixel_height, const char *text);
/// 从左向右绘制，并在相邻字符之间加入固定像素间距。/ Draw left-aligned text with extra pixels between adjacent characters.
/// 同 `ttf_draw_text_px`，但相邻字之间加入固定间距；返回结束笔位。
/// Like `ttf_draw_text_px` with fixed inter-glyph tracking; returns the end pen position.
int ttf_draw_text_px_spaced(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    int tracking_px, uint8_t fg, uint8_t bg
);
/// 在汉字间均摊行尾余量；标点溢出时可小幅压缩字距。/ Distribute spare width across CJK gaps or slightly compress for hanging punctuation.
/// 在字间均摊行尾余量；返回结束笔位（对齐成功时应恰为 `x + target_width`）。
/// Spreads the line's slack between words; returns the end pen position, which must be
/// exactly `x + target_width` when the fit succeeds.
int ttf_draw_text_px_fitted(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    int tracking_px, int target_width, uint8_t fg, uint8_t bg
);
/// 仿生阅读：开启后，英文词首按 50% 做等宽伪加粗（右移 1 px 的等价并集落墨），
/// 字符前进宽度、字距、断行一律不变；CJK 与标点直通。/ Bionic reading: bold the
/// first 50% of each English word with an advance-preserving faux bold; tracking and
/// line breaking stay untouched.
void ttf_draw_set_bionic(bool on);
/// 清空本页加粗段计数（每页绘制前调用）。/ Reset the per-page bold-segment counter.
void ttf_bionic_reset(void);
/// 本页已加粗的英文词段数（取证暗号 seg=N）。/ Bold English word segments drawn this page.
int ttf_bionic_segments(void);
/// 覆盖率过半才落墨，像素只有 fg/bg。/ Ink only when coverage is over half; pixels are fg/bg only.
void ttf_draw_text_px_bw(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
);

/// 竖排：把每个字形在字身框内顺时针转 90° 后沿列向下排，返回推进的列高。
/// 字身框是 pixel_height 见方，(x, y) 是第一个字身框的左上角；拉丁字母、数字、括号和
/// 横向符号用它，汉字与假名保持正立由调用方直接绘制。
/// Vertical setting: turn each glyph 90° clockwise inside its em box and stack the boxes down a
/// column, returning the height consumed. The em box is pixel_height square and (x, y) is the
/// first box's top-left. Latin letters, digits, brackets and horizontal marks use it; ideographs
/// and kana stay upright and the caller draws them directly.
int ttf_draw_text_px_rotated(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    uint8_t fg, uint8_t bg
);

/// 竖排单列：从 (x, y) 的字身框起逐字向下，汉字与假名正立、全角句读抬到右上角、拉丁与括号
/// 转 90°；tracking_px 加在字与字之间，用来摊平列内余量。返回推进的列高。
/// One vertical column: glyphs run down from the em box at (x, y), with ideographs and kana
/// upright, fullwidth stops lifted to the top-right corner and Latin and brackets turned 90°.
/// tracking_px goes between glyphs and spreads a column's slack. Returns the height consumed.
/// 51 批：当前书的子集标签（8 位 hex）。置空则不启用子集装载。
/// 51-batch: subset tag for the current book; empty disables subset loading.
void ttf_font_set_book_tag(const char* tag);
/// 52 批：当前书路径，装载时据此找书旁 `.sdr/fontcache.ttf`。
/// 52-batch: the open book's path; the loader looks for `<book>.sdr/fontcache.ttf`.
void ttf_font_set_book_path(const char* path);
/// 本次装载是否用了副文件（日志与判据用）。
/// Whether the active face came from a sidecar (for logs and the gate).
bool ttf_font_sidecar_active(void);

/// 53 批：延迟映射。开书只分配，首屏 present 之后调 begin 才分片读；
/// 未就绪期间 io_from_map 不命中，翻页走块缓存。完成时打 `mapload end`。
/// 53: deferred glyf map. Allocate at open, `begin` after the first present, and only
/// answer from RAM once loaded. Turns still go through the block cache until then.
bool ttf_font_mapload_begin(void);
bool ttf_font_mapload_busy(void);
void ttf_font_mapload_wait(void);
/// 本页字形耗时（get_glyph 命中+栅格），供 draw 段拆分读取。
int64_t ttf_probe_glyph_us(void);
void ttf_probe_glyph_reset(void);

int ttf_draw_text_px_vertical(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    int tracking_px, uint8_t fg, uint8_t bg
);

/// 竖排下一列能放多少像素：ttf_draw_text_px_vertical 的返回值口径，供界面排版预留位置。
/// How many pixels a vertical column of this text takes; same measure ttf_draw_text_px_vertical
/// returns, so UI layout can reserve room for it.
int ttf_vertical_text_height_px(int pixel_height, const char* text, int tracking_px);

void ttf_measure_line(int size, const char* text, int* above, int* below);
void ttf_measure_line_px(int pixel_height, const char* text, int* above, int* below);
int ttf_text_width_px(int pixel_height, const char* text);

/// 单个码位的前进宽度（与 ttf_draw_text_px / ttf_text_width_px 同一把 scale 和取整）。
/// 只查 hmtx、不栅格化，供「按真实字宽装行」逐字累加；字体未覆盖该码位返回 0。
/// Advance of one code point, measured with the same scale and rounding as
/// ttf_draw_text_px / ttf_text_width_px. Reads hmtx only (no rasterization) so line
/// breaking can sum real advances; returns 0 when the face has no glyph for it.
int ttf_codepoint_advance_px(int pixel_height, uint32_t codepoint);

/// 字体是否覆盖该码位（不含 .notdef）。供「逐段回退」判断：缺字只让那几个字走
/// 点阵，而不是整行降级。
/// Whether the face covers this code point (excluding .notdef). Used for
/// per-run fallback: only the missing glyphs drop to the bitmap, not the line.
bool ttf_codepoint_covered(uint32_t codepoint);

/// 63 批：字体代次。装载、卸载、换字重各递增一次；缺字短路集随之整体作废。
/// Batch 63: font generation. Bumps on load, unload and weight change; the absent
/// short-circuit set is invalidated with it. Printed as `font gen=N` for field logs.
uint32_t ttf_font_generation(void);

/// 63 批：取走自上次调用以来的缺字短路命中数并清零（每页一行汇总用）。
/// Batch 63: take the absent short-circuit hit count since the last call and clear it,
/// for a one-line-per-page summary.
unsigned ttf_absent_flush(void);

/// 63c D：取走自上次调用以来「字形来自回退 face」的次数并清零（每页一行汇总用）。
/// 正文在英文字体下开中文书时，这个数应接近本页汉字数；0 且满屏方块 = 回退没生效。
/// Batch 63c: take the count of glyphs served by the fallback face since the last call
/// and clear it (one line per page). With a Latin face on a Chinese book it should be
/// close to the page's ideograph count; zero plus tofu means the fallback is not working.
unsigned ttf_fallback_flush(void);

/// 绘制期的字体切换点：从 offset 起改用 slot，直到下一个切换点。
/// A face switch while drawing: bytes from `offset` use `slot` until the next switch.
typedef struct {
    uint32_t offset; ///< text 内的字节偏移，首项必须为 0 / byte offset in text, first must be 0
    uint8_t slot; ///< 对应字体槽 / matching font slot
} ttf_run_t;

/// 指定下一次绘制按 run 换字体。runs 借用，须在整个绘制调用期间存活；
/// 传 NULL 或 0 恢复单字体。不改变行宽、字距与两端对齐的算法。
/// Set per-run faces for the next draw. runs are borrowed and must stay alive for the whole
/// call; NULL or 0 restores single-face drawing. Width, tracking and justification math is
/// unchanged.
void ttf_draw_set_runs(const ttf_run_t* runs, size_t count);
/// 首字符左侧留白，不生成位图；用于段首开标点的视觉对齐。
/// First-glyph left bearing without rasterizing; used for paragraph-opening punctuation alignment.
int ttf_text_left_bearing_px(int pixel_height, const char* text);
void ttf_set_weight(int wght);
/// Reader stroke adjustment -2..2, zero preserves native rasterization.
void ttf_set_stroke_adjust(int level);
int ttf_get_stroke_adjust(void);
/// 1/16像素笔画覆盖率微调，不改变字宽。/ Adjust stroke coverage in 1/16-pixel steps without changing advances.
void ttf_set_stroke_adjust_fine(int steps);
int ttf_get_stroke_adjust_fine(void);
/// 绘制时使用灰阶覆盖或二值边缘，复用同一份字形缓存，不改变字宽。/ Select gray coverage or binary edges while drawing, reusing glyphs without changing advances.
void ttf_set_antialias(bool enabled);
bool ttf_get_antialias(void);
int ttf_get_weight(void);

void ttf_font_cache_clear(void);
/// 清空所有槽的字形位图与分块缓冲并把占用还回去，字体本身保持装载；返回回收的字节数。
/// 开书前调用：系统字体的缓存是 PSRAM 里最容易腾的一块，书内字体要的正是这块地方。
/// Drop every slot's glyph bitmaps and block buffers and hand the memory back, keeping the
/// faces loaded; returns the bytes reclaimed. Call it before opening a book: the system face's
/// cache is the easiest PSRAM to reclaim and embedded faces need exactly that room.
size_t ttf_font_cache_clear_all(void);
void ttf_bench_begin(void);
void ttf_bench_end(ttf_bench_stats_t* out);

/* ---- 49 批：链路观测入口（additive，零行为改动） ---------------------------
 * begin/end 包住一次绘制窗口；dump 打一行四段读数（rasterize / fio / fault /
 * cache），窗口内无取字时自动静默。phase：0=前台绘制，1=预排/预热线程。
 * 49-batch probe: begin/end wrap one draw window; dump emits one compact line
 * with the four sections. Silent when the window touched no glyph. phase:
 * 0 = foreground render, 1 = prep/prewarm thread.
 * ------------------------------------------------------------------------ */
#define TTF_PROBE_PHASE_RENDER 0
#define TTF_PROBE_PHASE_PREP 1
void ttf_probe_begin(int phase);
void ttf_probe_end(ttf_bench_stats_t* out);
/// 打一行四段读数（窗口已闭合的副本）。锁外调用，避免 UART 进入测量区间。
/// Print one four-section line from a closed snapshot; call outside the draw lock.
void ttf_probe_log(const ttf_bench_stats_t* st, const char* tag);
void ttf_probe_dump(const char* tag);
/// 绘制循环在实际取字前标记该字是否落在 bionic 加粗段。/ Mark bionic state before a lookup.
void ttf_probe_note_bold(bool bold);
bool ttf_probe_active(void);
