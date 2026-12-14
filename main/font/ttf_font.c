/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 可变 TTF：卡上按需读扇区，glyf/gvar 能装下就整表进 PSRAM；字形按
 * codepoint/字号/字重缓存。内置字体是 Noto Sans SC Medium 子集。
 *
 * Variable TTF: sector I/O from the card; glyf/gvar map into PSRAM when
 * they fit. Glyphs are cached by codepoint, size and weight. The built-in
 * font is a Noto Sans SC Medium subset.
 * User revision: five reader stroke levels apply to static/variable/embedded faces,
 * preserving advances and proportions; normal is unchanged, with one bounded glyph scratch buffer.
 * 用户修订：标题复用当前字体的轮廓与缓存；覆盖检查只读现有 cmap，不切字体或另加载字库。
 * User revision: titles reuse the active outlines/cache; coverage checks read the existing cmap without switching or loading another face.
 */

#include "ttf_font.h"
#include "ttf_kern.h"
#include "typography_switch.h"
#include "ui_bionic.h"
#include "kern_pairs.h"
#include "ttf_stroke_filter.h"
#include "ui_gray_lut.h"

#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>

#include "settings.h"
#include "sidecar.h"
#include "font_subset.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

static void* ttf_malloc(size_t size, void* userdata) {
    (void)userdata;
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void ttf_free(void* ptr, void* userdata) {
    (void)userdata;
    heap_caps_free(ptr);
}

#define STBTT_malloc(x, u) ttf_malloc((x), (u))
#define STBTT_free(x, u) ttf_free((x), (u))
#define STBTT_assert(x) do { if (!(x)) ESP_LOGE("ttf", "assert %s", #x); } while (0)
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop

/* ---- 调参 / Tunables ---- */
// 光栅化位图 LRU 上限，PSRAM。/ Raster bitmap LRU cap, PSRAM.
// 字形缓存的总预算。TTF_CACHE_LIMIT 原来是每槽的，多槽之后那是 4 × 512 KB，而字体字节、
// loca 和字形表本身已经吃掉好几 MB；抽干 PSRAM 的症状不是文字出问题，而是插图解码拿不到
// 连续内存——翻几页之后图片就没了（诊断实测：图要 384 KB，只剩 269 KB）。
// 320 KB 够一页正文重新光栅化，代价只是翻页时多算几个字。
// One budget for all glyph caches. TTF_CACHE_LIMIT used to be per slot, which across four slots
// is 4 x 512 KB, on top of the face bytes, loca and the outline tables. Draining PSRAM does not
// show up as broken text but as illustration decoding that cannot get a contiguous block: images
// vanish after a few page turns (measured: an image wanted 384 KB with 269 KB left).
// 320 KB still re-rasterizes a page of body text; the cost is a few extra glyphs per turn.
#define TTF_CACHE_LIMIT (320 * 1024)
// 哈希桶数。/ Hash buckets.
#define TTF_CACHE_BUCKETS 256
// 两档字号的像素高，对齐 ui_kit 正文/标题。/ Small/large px, matches ui_kit body/title.
#define TTF_PIXEL_SMALL 43
#define TTF_PIXEL_LARGE 67
// 打开字体时顺读进 PSRAM 的 glyf 切片上限。/ Max glyf slice mapped into PSRAM at open.
#define TTF_GLYF_ARENA 131072
// 复合字形展开深度。/ Composite glyph walk limit.
#define TTF_TREE_MAX 48
// 简单轮廓点数；变体表多 4 个幻点。/ Simple-glyph points; gvar adds 4 phantom points.
#define TTF_MAX_PTS 512
#define TTF_MAX_VAR_PTS (TTF_MAX_PTS + 4)
// 单字形 gvar 切片缓冲。/ Per-glyph gvar slice buffer.
#define TTF_GVAR_SLICE_MAX 2048
// 可变字重轴的通用边界；静态内建字体忽略此轴。/ Generic variable-weight bounds; the static built-in font ignores this axis.
#define TTF_WGHT_MIN 300
#define TTF_WGHT_MAX 800
#define TTF_WGHT_DEF 300
// FatFs 扇区是 4KB。50 批把块槽从 32 提到 96：49 批实测单页 20~90 个新字形，
// 32 槽装不下整页，预取刚装完就被自己挤掉，绘制期又逐字回读（blk 命中 56%、
// 每字实读 4.4KB）。96×4KB=384KB 全在 PSRAM，按最大连续块降档，绝不回落内部堆。
// FatFs sectors are 4KB. 50-batch lifts the slot count 32 -> 96: the 49 log showed
// 20-90 fresh glyphs per page, so a 32-slot cache evicted its own prefetch and the
// draw fell back to per-glyph reads (56% block hit). 96x4KB = 384KB, PSRAM only,
// stepped down by the largest free block, never onto the internal heap.
#ifndef TTF_IO_BLOCK
#define TTF_IO_BLOCK 4096
#endif
#define TTF_IO_SLOTS 96
// 预取时合并的连续块上限。/ Max contiguous blocks merged in one prefetch read.
#define TTF_IO_RUN_MAX 16
// 块缓存分配后给系统留的 PSRAM 余量（不参与分配）。/ PSRAM headroom kept after the block cache.
#define TTF_IO_PSRAM_RESERVE (256u * 1024u)
#define TTF_PREFETCH_MAX 160
#define TTF_GATHER_MAX 160
// glyf+gvar 整表映射的预留与硬顶。/ Reserve and hard cap for whole-table glyf+gvar maps.
// 51 批：子集件 1.5~2.0MB，2.5MB 余量会把 3.3MB 的 largest 直接挡在门外；
// 降到 1MB 后仍给系统留住一整页余量，映射失败照旧退回块缓存。
// 51: a 2.5 MB reserve rejected a 1.9 MB subset against a 3.3 MB largest; 1 MB
// keeps a page of headroom and still falls back to the block cache on refusal.
#define TTF_MAP_RESERVE (1024u * 1024u)
#define TTF_MAP_MAX (5u * 1024u * 1024u)

static const char* TAG = "ttf_font";

static const char* const k_font_dirs[] = {
    "/sdcard/assets/fonts",
    NULL,
};

typedef struct glyph_entry {
    uint32_t codepoint;
    uint8_t size;
    uint16_t weight;
    int8_t stroke;
    int16_t width;
    int16_t height;
    int16_t left;
    int16_t top;
    int16_t advance_x;
    // 63c D：这个字形是不是回退 face 给的。只用于观测与「跨 face 不记 kern」，
    // 放在 advance_x 之后的原有对齐空隙里，glyph_entry_t 体积不变。
    // 63c D: whether this glyph came from the fallback face. Observability and
    // "no kern across faces" only; it fills the existing padding after advance_x, so
    // sizeof(glyph_entry_t) is unchanged.
    uint8_t from_fallback;
    uint8_t* bitmap;
    size_t bitmap_bytes;
    struct glyph_entry* hash_next;
    struct glyph_entry* lru_prev;
    struct glyph_entry* lru_next;
} glyph_entry_t;

typedef struct {
    float scale;
    int ascent;
} ttf_size_metrics_t;

typedef struct {
    char tag[4];
    uint32_t offset;
    uint32_t length;
} sfnt_table_t;

/* ---- SD 分块 IO / SD block I/O ---- */
// 字形/gvar 仍按需从文件取。FatFs 扇区是 4KB，但每个新字往往落在不同扇区，
// 1-bit SD 上一次随机读就要好几毫秒。这里用 32 个 4KB 槽把最近扇区留在
// PSRAM；画一行字之前按文件偏移把用到的块排序合并再读。glyf/gvar 若装得
// 下，打开字体时顺读进 PSRAM，之后冷启动不再碰卡。
// Glyphs/gvar are still fetched on demand. FatFs sectors are 4KB, but each
// new glyph usually sits on a different sector; a random 1-bit SD read costs
// several milliseconds. 32×4KB PSRAM slots keep recent sectors. Before a
// line is drawn, needed blocks are sorted and merged. If glyf/gvar fit,
// they are streamed into PSRAM at open so a cold start does not touch the card.
extern const uint8_t builtin_ttf_start[] asm("_binary_builtin_ttf_start");
extern const uint8_t builtin_ttf_end[] asm("_binary_builtin_ttf_end");
typedef struct {
    uint8_t slice[TTF_GVAR_SLICE_MAX];
    int16_t x[TTF_MAX_PTS];
    int16_t y[TTF_MAX_PTS];
    int16_t endpts[64];
    uint8_t on[TTF_MAX_PTS];
    uint8_t flags[TTF_MAX_PTS];
    float dx[TTF_MAX_PTS];
    float dy[TTF_MAX_PTS];
    float tdx[TTF_MAX_PTS];
    float tdy[TTF_MAX_PTS];
    uint8_t setx[TTF_MAX_PTS];
    uint8_t sety[TTF_MAX_PTS];
    int16_t xdel[TTF_MAX_VAR_PTS];
    int16_t ydel[TTF_MAX_VAR_PTS];
    uint16_t pts[TTF_MAX_VAR_PTS];
    uint16_t shared_pts[TTF_MAX_VAR_PTS];
} ttf_work_t;

// 每套字体一份的状态。字段一律加 f_ 前缀，是刻意的：下面那组同名宏把旧的全局名映射到
// “当前槽”，字段若与宏同名，`s->name` 与 struct 内的字段声明都会被展开成语法错误。
// Per-face state. The f_ prefix is deliberate: the same-name macros below map the old
// globals onto the current slot, so a same-named field would be macro-expanded both in
// `s->name` accesses and inside this struct body.
typedef struct {
    int f_fd;
    const uint8_t* f_mem;
    uint32_t f_mem_len;
    bool f_mem_owned;      ///< f_mem 在堆上、关闭槽位时释放 / f_mem is heap, freed on close
    uint32_t f_file_pos;
    char f_path[TTF_FONT_PATH_MAX];
    int f_packed_root;
    int f_packed_weight;
    uint32_t f_file_glyf_off;
    uint32_t f_file_glyf_len;
    uint8_t* f_file_loca;
    uint32_t f_file_loca_len;
    bool f_loca_long;
    int f_num_glyphs;
    uint8_t* f_glyf_ram;
    uint32_t f_glyf_ram_off;
    uint32_t f_glyf_ram_len;
    bool f_glyf_ready;     ///< 53：延迟映射是否已读完 / deferred glyf map fully loaded
    char f_load_path[TTF_FONT_PATH_MAX];  ///< 实际打开的文件（可能是副文件）/ file actually opened
    uint8_t* f_gvar_ram;
    uint32_t f_gvar_ram_off;
    uint32_t f_gvar_ram_len;
    uint8_t* f_io_data;
    uint8_t* f_io_run_buf;
    uint16_t f_io_slots;               ///< 实际拿到的块槽数（<= TTF_IO_SLOTS）/ slots actually allocated
    uint32_t f_io_base[TTF_IO_SLOTS];
    uint16_t f_io_fill[TTF_IO_SLOTS];
    uint16_t f_io_age[TTF_IO_SLOTS];
    uint16_t f_io_clock;
    uint32_t f_touch_blocks[TTF_PREFETCH_MAX];
    int f_touch_n;
    uint8_t* f_font_data;
    uint32_t f_work_loca_off;
    uint32_t f_work_glyf_off;
    stbtt_fontinfo f_font_info;
    bool f_ready;
    // CFF/OpenType（OTTO）没有 glyf/loca：字形由 stb 直接从 CFF 表取，"工作字体"那套
    // 拼装和分块预读都用不上，字体字节也直接借用不复制。
    // A CFF/OpenType (OTTO) face has no glyf/loca: stb reads outlines straight from the CFF
    // table, so the working-font assembly and block prefetch do not apply, and the face bytes
    // are borrowed rather than copied.
    bool f_cff;
    bool f_data_borrowed;
    ttf_size_metrics_t f_size_metrics[2];
    int f_raw_ascent_units;
    int f_weight;
    int f_wght_min;
    int f_wght_def;
    int f_wght_max;
    uint32_t f_file_gvar_off;
    uint32_t f_file_gvar_len;
    uint32_t f_gvar_data_array_off;
    uint32_t* f_gvar_glyph_off;
    int16_t f_shared_tuple[8];
    int f_shared_tuple_count;
    int f_gvar_axis_count;
    bool f_gvar_ready;
    glyph_entry_t* f_cache_buckets[TTF_CACHE_BUCKETS];
    glyph_entry_t* f_lru_head;
    glyph_entry_t* f_lru_tail;
    size_t f_cache_bytes;
    bool f_used;           ///< 槽位已被占用 / the slot is in use
} ttf_slot_t;

static ttf_slot_t s_slots[TTF_FONT_SLOTS];
static ttf_slot_t* s_cur = &s_slots[TTF_FONT_SLOT_SYSTEM];
static int s_cur_index = TTF_FONT_SLOT_SYSTEM;

// 下面这组宏让 2000 多行现有函数体一行不改地作用在“当前槽”上。新增代码请直接写
// `s_cur->f_xxx`，不要用宏名，免得以后再加字段时又撞上。
// These macros keep the existing function bodies acting on the current slot with no
// source change. New code should use `s_cur->f_xxx` directly, not the macro names.
#define font_fd (s_cur->f_fd)
#define font_mem (s_cur->f_mem)
#define font_mem_len (s_cur->f_mem_len)
#define font_mem_owned (s_cur->f_mem_owned)
#define font_file_pos (s_cur->f_file_pos)
#define font_path (s_cur->f_path)
#define packed_root (s_cur->f_packed_root)
#define packed_weight (s_cur->f_packed_weight)
#define file_glyf_off (s_cur->f_file_glyf_off)
#define file_glyf_len (s_cur->f_file_glyf_len)
#define file_loca (s_cur->f_file_loca)
#define file_loca_len (s_cur->f_file_loca_len)
#define loca_long (s_cur->f_loca_long)
#define num_glyphs (s_cur->f_num_glyphs)
#define glyf_ram (s_cur->f_glyf_ram)
#define glyf_ram_off (s_cur->f_glyf_ram_off)
#define glyf_ram_len (s_cur->f_glyf_ram_len)
#define glyf_ready (s_cur->f_glyf_ready)
#define gvar_ram (s_cur->f_gvar_ram)
#define gvar_ram_off (s_cur->f_gvar_ram_off)
#define gvar_ram_len (s_cur->f_gvar_ram_len)
#define io_slots (s_cur->f_io_slots)
#define io_data (s_cur->f_io_data)
#define io_run_buf (s_cur->f_io_run_buf)
#define io_base (s_cur->f_io_base)
#define io_fill (s_cur->f_io_fill)
#define io_age (s_cur->f_io_age)
#define io_clock (s_cur->f_io_clock)
#define touch_blocks (s_cur->f_touch_blocks)
#define touch_n (s_cur->f_touch_n)
#define font_data (s_cur->f_font_data)
#define work_loca_off (s_cur->f_work_loca_off)
#define work_glyf_off (s_cur->f_work_glyf_off)
#define font_info (s_cur->f_font_info)
#define font_ready (s_cur->f_ready)
#define cff_outline (s_cur->f_cff)
#define font_data_borrowed (s_cur->f_data_borrowed)
#define size_metrics (s_cur->f_size_metrics)
#define raw_ascent_units (s_cur->f_raw_ascent_units)
#define current_weight (s_cur->f_weight)
#define wght_min (s_cur->f_wght_min)
#define wght_def (s_cur->f_wght_def)
#define wght_max (s_cur->f_wght_max)
#define file_gvar_off (s_cur->f_file_gvar_off)
#define file_gvar_len (s_cur->f_file_gvar_len)
#define gvar_data_array_off (s_cur->f_gvar_data_array_off)
#define gvar_glyph_off (s_cur->f_gvar_glyph_off)
#define shared_tuple_f2dot14 (s_cur->f_shared_tuple)
#define shared_tuple_count (s_cur->f_shared_tuple_count)
#define gvar_axis_count (s_cur->f_gvar_axis_count)
#define gvar_ready (s_cur->f_gvar_ready)
#define cache_buckets (s_cur->f_cache_buckets)
#define lru_head (s_cur->f_lru_head)
#define lru_tail (s_cur->f_lru_tail)
#define cache_bytes (s_cur->f_cache_bytes)

// gvar 的暂存缓冲不进槽：一次只光栅化一个字，共享安全，也省下每槽十几 KB。
// The gvar scratch does not move into a slot: one glyph is rasterized at a time, so it
// is safe to share and saves a dozen KB per slot.
static ttf_work_t* work;
/* 50 批量具：窗口按相位各自一份，且只认开窗的任务。
 * 49 批用一份全局 bench + memset 式 begin：prep 与 paint 一旦同时开窗（排版任务不在
 * 绘制锁里时就会），后者会把前者的累计清零，读数里出现「paint n=1 却带 33 次 fio」
 * 这种混样。现在每相位一份、非属主任务不记账，两个窗口互不覆盖。
 * 50-batch instrument: one stats block per phase, and only the task that opened the
 * window may write it. 49 used a single global block with a memset-style begin, so a
 * concurrent prep window could wipe the paint window's numbers (the `paint n=1` sample
 * carrying 33 fio calls). Per-phase blocks plus an owner check remove that mixing. */
/* 51 批：本页字形耗时（get_glyph 命中+栅格）。draw 段拆分只用它，
 * 贴图与清屏留在 other，传输在 display 段，不混进这里。 */
static int64_t s_glyph_us;

/* 57 批：首屏贴图三点。窗口由 draw_reader 打开，绘制锁保证预排任务不会串进来。
 * 全部直接计时；mix 在 blit_glyph 内、glyph 在 get_glyph 内、row 在排版循环内。 */
static bool s_blit_probe;
static int64_t s_blit_mix_us;
static int64_t s_blit_row_us;
static int64_t s_blit_glyph_us;
static int64_t s_blit_hit_us;
static uint32_t s_blit_glyph_calls;
static uint32_t s_blit_hit_calls;
// 只有落墨循环里的取字才算 blit 账；断行/量宽也会取字形，那些属于 measure。
static int s_text_draw_depth;
/* 58：warm 拆桶。三个绘制函数入口置位，覆盖 warm_runs 与落墨循环——
 * 57 的 depth 门在循环前才 ++，抓不到 warm；这里另开一层调用深度。
 * 绘制期 IO 也按这一层记账，与 prep 窗口的 fio 完全分开。 */
static int s_draw_call_depth;
static int64_t s_blit_warm_us;
static int64_t s_blit_fio_sd_us;
static uint32_t s_blit_fio_sd_calls;
static uint32_t s_blit_fio_hit;
static uint32_t s_blit_fio_miss;
static uint32_t s_blit_fio_bytes;
static uint32_t s_blit_raster_n;
static int64_t s_blit_raster_us;
/* 58b：warm 明细。s_warm_active 只在 warm_runs() 前后为真，绘制期栅格读不算 warm。 */
static uint32_t s_blit_warm_blocks;
static uint32_t s_blit_warm_bytes;
static uint32_t s_blit_warm_calls;
static bool s_warm_active;
/* 58b：窗口清零前先把已累计的取字存下来——那是 measure 期（断行/量宽）的份额，
 * present 的 glyph 与绘制窗口 gd 之间的差就是它。 */
static int64_t s_blit_pre_glyph_us;
#define BLIT_DRAW_ON (s_blit_probe && s_draw_call_depth > 0)

void ttf_blit_probe_reset(void) {
    s_blit_mix_us = s_blit_row_us = s_blit_glyph_us = s_blit_hit_us = 0;
    s_blit_glyph_calls = s_blit_hit_calls = 0;
    s_blit_warm_us = s_blit_fio_sd_us = s_blit_raster_us = 0;
    s_blit_fio_sd_calls = s_blit_fio_hit = s_blit_fio_miss = 0;
    s_blit_fio_bytes = s_blit_raster_n = 0;
    s_blit_warm_blocks = s_blit_warm_bytes = s_blit_warm_calls = 0;
    s_warm_active = false;
    s_draw_call_depth = 0;
    /* 58b 修 3：s_glyph_us 原本只在 probe_open() 清零，blit 窗口读它读到的是上帧残留。
     * 这里跟着窗口一起清零，present 的 glyph 与 gd 才同源可比；清零前的值留给 pre。 */
    s_blit_pre_glyph_us = s_glyph_us;
    s_glyph_us = 0;
    s_blit_probe = true;
}

void ttf_blit_probe_read(ttf_blit_stats_t *out) {
    s_blit_probe = false;
    if (out == NULL) return;
    out->mix_us = s_blit_mix_us;
    out->row_us = s_blit_row_us;
    out->glyph_us = s_blit_glyph_us;
    out->hit_us = s_blit_hit_us;
    out->glyph_calls = s_blit_glyph_calls;
    out->hit_calls = s_blit_hit_calls;
    out->warm_us = s_blit_warm_us;
    out->fio_sd_us = s_blit_fio_sd_us;
    out->fio_sd_calls = s_blit_fio_sd_calls;
    out->fio_hit = s_blit_fio_hit;
    out->fio_miss = s_blit_fio_miss;
    out->fio_bytes = s_blit_fio_bytes;
    out->raster_n = s_blit_raster_n;
    out->raster_us = s_blit_raster_us;
    out->warm_blocks = s_blit_warm_blocks;
    out->warm_bytes = s_blit_warm_bytes;
    out->warm_calls = s_blit_warm_calls;
    out->pre_glyph_us = s_blit_pre_glyph_us;
}

// 锁外调用：UART 不进测量窗口。
void ttf_blit_hit_log(uint32_t hit_calls, int64_t hit_us) {
    if (hit_calls == 0) return;
    ESP_LOGI(TAG, "glyph hit=%u hit_us=%lldus avg=%lldus (probe)",
             (unsigned)hit_calls, (long long)hit_us,
             (long long)(hit_us / (int64_t)hit_calls));
}

// 行循环计时的三个小宏：TICK 开窗，ADD 结账并续窗，SKIP 只续窗不结账
// （取字与混合由各自函数记账，不能在 row 里重复计）。
#define BLIT_ROW_TICK() int64_t _blit_row_t0 = s_blit_probe ? esp_timer_get_time() : 0
#define BLIT_ROW_ADD() do { \
    if (s_blit_probe) { \
        const int64_t _blit_now = esp_timer_get_time(); \
        s_blit_row_us += _blit_now - _blit_row_t0; \
        _blit_row_t0 = _blit_now; \
    } \
} while (0)
#define BLIT_ROW_SKIP() do { \
    if (s_blit_probe) _blit_row_t0 = esp_timer_get_time(); \
} while (0)


static TaskHandle_t s_phase_owner[2];
static ttf_bench_stats_t s_bench[2];
static int64_t bench_start_us[2];

static inline int probe_slot(void) {
    TaskHandle_t me = xTaskGetCurrentTaskHandle();
    if (s_phase_owner[TTF_PROBE_PHASE_RENDER] == me) return TTF_PROBE_PHASE_RENDER;
    if (s_phase_owner[TTF_PROBE_PHASE_PREP] == me) return TTF_PROBE_PHASE_PREP;
    return -1;
}

#define bench_on (probe_slot() >= 0)
#define bench (s_bench[probe_slot() == TTF_PROBE_PHASE_PREP ? TTF_PROBE_PHASE_PREP : TTF_PROBE_PHASE_RENDER])
/* 当前取字是否落在 bionic 词首加粗段（绘制循环在查表前赋值）。
 * Whether the glyph about to be looked up sits in a bionic bold prefix. */
static bool s_bold_now;

// 每字一次的行内标记：窗口外是一次空判断，窗口内是一次 store。
// Per-glyph inline marker: a cheap test outside a window, one store inside.
static inline void probe_note_bold(bool bold) {
    if (bench_on) s_bold_now = bold;
}

/* ---- 字节序与文件读 / Endian and file I/O ---- */
static uint16_t be16(const uint8_t* p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
        | ((uint32_t)p[2] << 8) | p[3];
}

static void put_be16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put_be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static bool io_read_raw(uint32_t offset, void* dst, size_t n) {
    if (font_mem != NULL) {
        if ((uint64_t)offset + n > font_mem_len) return false;
        memcpy(dst, font_mem + offset, n);
        return true;
    }
    if (font_fd < 0) return false;
    int64_t t0 = bench_on ? esp_timer_get_time() : 0;
    bool ok = false;
    do {
        if (font_file_pos != offset) {
            if (lseek(font_fd, (off_t)offset, SEEK_SET) < 0) {
                font_file_pos = UINT32_MAX;
                break;
            }
            font_file_pos = offset;
        }
        uint8_t* out = dst;
        size_t done = 0;
        while (done < n) {
            size_t chunk = n - done;
            if (chunk > 16384) chunk = 16384;
            ssize_t got = read(font_fd, out + done, chunk);
            if (got <= 0) {
                font_file_pos = UINT32_MAX;
                break;
            }
            done += (size_t)got;
            font_file_pos = offset + (uint32_t)done;
        }
        ok = done == n;
    } while (0);
    if (bench_on) {
        int64_t dt = esp_timer_get_time() - t0;
        bench.read_us += dt;
        bench.fio_sd_us += dt;
        bench.fio_sd_calls++;
        bench.fio_sd_bytes += (uint32_t)n;
    }
    return ok;
}

static void io_reset(void) {
    for (int i = 0; i < TTF_IO_SLOTS; i++) {
        io_base[i] = UINT32_MAX;
        io_fill[i] = 0;
        io_age[i] = 0;
    }
    io_clock = 0;
    touch_n = 0;
}
/* ---- 53 批：映射装载（首屏后、分片、完成才生效） ----
 * 52 批在开书路径里同步读整张 glyf，正是 50 批 draw=1145 ms 的翻版。
 * 53 批把它挪到首屏 present 之后：先分配、后分片读，读完才把 ready 置起来；
 * 未就绪时 io_from_map 不命中，翻页照走块缓存，不阻塞任何一次翻页。
 * Deferred glyf mapping: allocate at open, stream after the first present, and only
 * let io_from_map answer once the whole table is in place. */
static TaskHandle_t s_mapload_task;
static volatile bool s_mapload_cancel;
static struct {
    ttf_slot_t* slot;
    uint32_t off;
    uint32_t len;
} s_mapload_job;

static bool mapload_read_at(int fd, uint32_t off, uint8_t* dst, uint32_t len) {
    if (lseek(fd, (off_t)off, SEEK_SET) < 0) return false;
    while (len) {
        ssize_t n = read(fd, dst, len);
        if (n <= 0) return false;
        dst += n;
        len -= (uint32_t)n;
    }
    return true;
}

static void mapload_task(void* arg) {
    (void)arg;
    ttf_slot_t* slot = s_mapload_job.slot;
    uint8_t* dst = slot ? slot->f_glyf_ram : NULL;
    const uint32_t off = s_mapload_job.off;
    const uint32_t len = s_mapload_job.len;
    int fd = (slot && slot->f_load_path[0]) ? open(slot->f_load_path, O_RDONLY) : -1;
    const int64_t t0 = esp_timer_get_time();
    uint32_t done = 0;
    bool ok = fd >= 0 && dst != NULL && len > 0;
    ESP_LOGI(TAG, "mapload begin %u KB", (unsigned)(len / 1024));
    while (ok && done < len) {
        if (s_mapload_cancel) { ok = false; break; }
        uint32_t n = len - done;
        if (n > 65536u) n = 65536u;
        if (!mapload_read_at(fd, off + done, dst + done, n)) { ok = false; break; }
        done += n;
        // 每 64 KB 让出一次：翻页请求永远排在前面。
        vTaskDelay(1);
    }
    if (fd >= 0) close(fd);
    if (ok && done == len && slot == s_cur && !s_mapload_cancel) {
        slot->f_glyf_ready = true;
        ESP_LOGI(TAG, "mapload end %u KB in %dms", (unsigned)(len / 1024),
                 (int)((esp_timer_get_time() - t0) / 1000));
    } else {
        ESP_LOGW(TAG, "mapload abort %u/%u KB", (unsigned)(done / 1024),
                 (unsigned)(len / 1024));
    }
    s_mapload_task = NULL;
    vTaskDeleteWithCaps(NULL);
}

bool ttf_font_mapload_begin(void) {
    if (s_mapload_task != NULL || s_cur->f_glyf_ready || s_cur->f_glyf_ram_len == 0) return false;
    if (s_cur->f_glyf_ram == NULL) {
        const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (largest < (size_t)s_cur->f_glyf_ram_len + TTF_MAP_RESERVE) {
            ESP_LOGW(TAG, "mapload skip: largest %u KB < need %u KB",
                     (unsigned)(largest / 1024),
                     (unsigned)((s_cur->f_glyf_ram_len + TTF_MAP_RESERVE) / 1024));
            return false;
        }
        uint8_t* p = heap_caps_malloc(s_cur->f_glyf_ram_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p == NULL) {
            ESP_LOGW(TAG, "mapload skip: alloc %u KB failed", (unsigned)(s_cur->f_glyf_ram_len / 1024));
            return false;
        }
        s_cur->f_glyf_ram = p;
    }
    s_mapload_job.slot = s_cur;
    s_mapload_job.off = s_cur->f_glyf_ram_off;
    s_mapload_job.len = s_cur->f_glyf_ram_len;
    s_mapload_cancel = false;
    if (xTaskCreateWithCaps(mapload_task, "glyf_map", 3072, NULL, 2, &s_mapload_task,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_mapload_task = NULL;
        return false;
    }
    return true;
}

bool ttf_font_mapload_busy(void) { return s_mapload_task != NULL; }

void ttf_font_mapload_wait(void) {
    if (s_mapload_task == NULL) return;
    s_mapload_cancel = true;
    for (int i = 0; i < 300 && s_mapload_task != NULL; ++i) vTaskDelay(1);
}

static void io_unmap(void) {
    // 装载任务正在写 glyf_ram，先让它退出再释放。
    ttf_font_mapload_wait();
    heap_caps_free(glyf_ram);
    glyf_ram = NULL;
    glyf_ram_off = 0;
    glyf_ram_len = 0;
    glyf_ready = false;
    heap_caps_free(gvar_ram);
    gvar_ram = NULL;
    gvar_ram_off = 0;
    gvar_ram_len = 0;
}

// 块缓存只从 PSRAM 拿，且必须先看最大连续块够不够。内部堆 49 批实测 min_free
// 只有 10936 B（贴 10.9KB 线），任何一次块分配落到内部堆都会直接压穿护栏。
// 拿不到就按 96→64→32 降档，仍不够就不建（宁可少缓存，也不借内部堆）。
// Block cache comes from PSRAM only, gated on the largest free block. The 49 log put
// internal min_free at 10936 B, i.e. on the line; one block allocation on the internal
// heap would break the guard. Step 96 -> 64 -> 32, and build nothing rather than borrow.
static bool io_alloc_slots(int n) {
    size_t need = (size_t)n * TTF_IO_BLOCK;
    size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (largest < need + TTF_IO_PSRAM_RESERVE) return false;
    uint8_t* p = heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == NULL) return false;
    io_data = p;
    io_slots = (uint16_t)n;
    io_reset();
    return true;
}

static bool io_ensure(void) {
    if (io_data == NULL) {
        static const int steps[] = { TTF_IO_SLOTS, 64, 32 };
        bool ok = false;
        for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
            if (io_alloc_slots(steps[i])) { ok = true; break; }
        }
        if (!ok) return false;
    }
    if (io_run_buf == NULL) {
        io_run_buf = heap_caps_malloc(
            (size_t)TTF_IO_RUN_MAX * TTF_IO_BLOCK,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
        );
    }
    return true;
}

static bool io_from_map(uint32_t off, size_t n, void* dst) {
    if (glyf_ready && glyf_ram != NULL && off >= glyf_ram_off
        && off + n <= glyf_ram_off + glyf_ram_len) {
        int64_t t0 = bench_on ? esp_timer_get_time() : 0;
        memcpy(dst, glyf_ram + (off - glyf_ram_off), n);
        if (bench_on) {
            bench.fio_map_calls++;
            bench.fio_mem_us += esp_timer_get_time() - t0;
        }
        return true;
    }
    if (gvar_ram != NULL && off >= gvar_ram_off
        && off + n <= gvar_ram_off + gvar_ram_len) {
        int64_t t0 = bench_on ? esp_timer_get_time() : 0;
        memcpy(dst, gvar_ram + (off - gvar_ram_off), n);
        if (bench_on) {
            bench.fio_map_calls++;
            bench.fio_mem_us += esp_timer_get_time() - t0;
        }
        return true;
    }
    return false;
}

static bool io_mapped_covers(uint32_t off, uint32_t len) {
    if (len == 0) return true;
    if (glyf_ready && glyf_ram != NULL && off >= glyf_ram_off
        && off + len <= glyf_ram_off + glyf_ram_len) {
        return true;
    }
    if (gvar_ram != NULL && off >= gvar_ram_off
        && off + len <= gvar_ram_off + gvar_ram_len) {
        return true;
    }
    return false;
}

static int io_find(uint32_t base) {
    int n = io_slots ? io_slots : TTF_IO_SLOTS;
    for (int i = 0; i < n; i++) {
        if (io_base[i] == base) {
            io_age[i] = ++io_clock;
            return i;
        }
    }
    return -1;
}

static int io_victim(void) {
    int empty = -1;
    int best = 0;
    int n = io_slots ? io_slots : TTF_IO_SLOTS;
    for (int i = 0; i < n; i++) {
        if (io_base[i] == UINT32_MAX) {
            empty = i;
            break;
        }
        if (io_age[i] < io_age[best]) best = i;
    }
    return empty >= 0 ? empty : best;
}

static bool io_load_block(uint32_t base) {
    if (io_find(base) >= 0) {
        if (bench_on) bench.blk_hit++;
        if (BLIT_DRAW_ON) s_blit_fio_hit++;
        return true;
    }
    if (io_data == NULL && !io_ensure()) return false;
    int slot = io_victim();
    uint8_t* dst = io_data + (size_t)slot * TTF_IO_BLOCK;
    const bool dfio = BLIT_DRAW_ON;
    int64_t t0 = (bench_on || dfio) ? esp_timer_get_time() : 0;
    if (lseek(font_fd, (off_t)base, SEEK_SET) < 0) {
        font_file_pos = UINT32_MAX;
        if (bench_on) bench.read_us += esp_timer_get_time() - t0;
        return false;
    }
    ssize_t got = read(font_fd, dst, TTF_IO_BLOCK);
    if (bench_on || dfio) {
        int64_t dt = esp_timer_get_time() - t0;
        if (bench_on) {
            bench.read_us += dt;
            bench.fio_sd_us += dt;
            bench.fio_sd_calls++;
            bench.blk_miss++;
            if (got > 0) bench.fio_sd_bytes += (uint32_t)got;
        }
        if (dfio) {
            s_blit_fio_sd_us += dt;
            s_blit_fio_sd_calls++;
            s_blit_fio_miss++;
            if (got > 0) s_blit_fio_bytes += (uint32_t)got;
            if (s_warm_active) {
                s_blit_warm_calls++;
                s_blit_warm_blocks++;
                if (got > 0) s_blit_warm_bytes += (uint32_t)got;
            }
        }
    }
    if (got <= 0) {
        font_file_pos = UINT32_MAX;
        return false;
    }
    font_file_pos = base + (uint32_t)got;
    io_base[slot] = base;
    io_fill[slot] = (uint16_t)got;
    io_age[slot] = ++io_clock;
    return true;
}

static bool file_read_at(uint32_t offset, void* dst, size_t n) {
    if (n == 0) return true;
    if (bench_on) {
        bench.fio_calls++;
        bench.fio_bytes += (uint32_t)n;
    }
    if (font_mem != NULL) {
        if (io_from_map(offset, n, dst)) {
            if (bench_on) bench.fio_src_map++;
            return true;
        }
        if (bench_on) bench.fio_src_inner++;
        return io_read_raw(offset, dst, n);
    }
    if (font_fd < 0) return false;
    if (io_from_map(offset, n, dst)) {
        if (bench_on) bench.fio_src_map++;
        return true;
    }
    if (io_data == NULL && !io_ensure()) {
        if (bench_on) bench.fio_src_inner++;
        return io_read_raw(offset, dst, n);
    }
    if (bench_on) bench.fio_src_blk++;

    int64_t m0 = bench_on ? esp_timer_get_time() : 0;
    uint8_t* out = dst;
    uint32_t pos = offset;
    size_t left = n;
    while (left > 0) {
        uint32_t base = pos & ~(uint32_t)(TTF_IO_BLOCK - 1);
        uint32_t skip = pos - base;
        if (!io_load_block(base)) return false;
        int slot = io_find(base);
        if (slot < 0 || skip >= io_fill[slot]) return false;
        size_t take = (size_t)io_fill[slot] - skip;
        if (take > left) take = left;
        memcpy(out, io_data + (size_t)slot * TTF_IO_BLOCK + skip, take);
        out += take;
        pos += (uint32_t)take;
        left -= take;
    }
    if (bench_on) bench.fio_mem_us += esp_timer_get_time() - m0;
    return true;
}

static void io_touch(uint32_t off, uint32_t len) {
    if (len == 0 || io_mapped_covers(off, len)) return;
    uint32_t a = off & ~(uint32_t)(TTF_IO_BLOCK - 1);
    uint32_t end = off + len;
    while (a < end && touch_n < TTF_PREFETCH_MAX) {
        touch_blocks[touch_n++] = a;
        a += TTF_IO_BLOCK;
    }
}

static int u32_cmp(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a;
    uint32_t y = *(const uint32_t*)b;
    if (x < y) return -1;
    if (x > y) return 1;
    return 0;
}

static bool io_load_run(uint32_t base, int blocks) {
    if (blocks <= 1) return io_load_block(base);
    if (blocks > TTF_IO_RUN_MAX) blocks = TTF_IO_RUN_MAX;
    if (io_run_buf == NULL) return io_load_block(base);
    // 预热批量装载同样算块路径：它进的也是 4KB 块缓存。
    // A warm-run load is still a block-path load: it fills the same 4 KB cache.
    if (bench_on) bench.fio_src_blk++;
    const bool dfio = BLIT_DRAW_ON;
    int64_t d0 = dfio ? esp_timer_get_time() : 0;
    if (!io_read_raw(base, io_run_buf, (size_t)blocks * TTF_IO_BLOCK)) {
        bool ok = true;
        for (int i = 0; i < blocks; i++) {
            if (!io_load_block(base + (uint32_t)i * TTF_IO_BLOCK)) ok = false;
        }
        return ok;
    }
    if (dfio) {
        s_blit_fio_sd_us += esp_timer_get_time() - d0;
        s_blit_fio_sd_calls++;
        s_blit_fio_miss += (uint32_t)blocks;
        s_blit_fio_bytes += (uint32_t)blocks * TTF_IO_BLOCK;
        if (s_warm_active) {
            s_blit_warm_calls++;
            s_blit_warm_blocks += (uint32_t)blocks;
            s_blit_warm_bytes += (uint32_t)blocks * TTF_IO_BLOCK;
        }
    }
    for (int i = 0; i < blocks; i++) {
        uint32_t b = base + (uint32_t)i * TTF_IO_BLOCK;
        if (io_find(b) >= 0) continue;
        int slot = io_victim();
        memcpy(
            io_data + (size_t)slot * TTF_IO_BLOCK,
            io_run_buf + (size_t)i * TTF_IO_BLOCK,
            TTF_IO_BLOCK
        );
        io_base[slot] = b;
        io_fill[slot] = TTF_IO_BLOCK;
        io_age[slot] = ++io_clock;
    }
    return true;
}

static void io_flush_touches(void) {
    if (touch_n <= 0) return;
    if (io_data == NULL && !io_ensure()) {
        touch_n = 0;
        return;
    }
    qsort(touch_blocks, (size_t)touch_n, sizeof(touch_blocks[0]), u32_cmp);
    int w = 1;
    for (int i = 1; i < touch_n; i++) {
        if (touch_blocks[i] != touch_blocks[w - 1]) {
            touch_blocks[w++] = touch_blocks[i];
        }
    }
    int i = 0;
    while (i < w) {
        int j = i + 1;
        while (j < w && j - i < TTF_IO_RUN_MAX
               && touch_blocks[j] == touch_blocks[j - 1] + TTF_IO_BLOCK) {
            j++;
        }
        io_load_run(touch_blocks[i], j - i);
        i = j;
    }
    touch_n = 0;
}

/* 58b：SD 顺序读分母。整页 warm 立不立项只认这个数：≈2.5 MB/s 说明 207 ms 是带宽地板、
 * 合并没有收益；≥8 MB/s 才有 100 ms 以上的空间。只跑一次，读进 run 缓冲，不进块缓存。 */
void ttf_io_bench_seq(void) {
    static bool s_seq_done;
    if (s_seq_done) return;
    s_seq_done = true;
    if (font_mem != NULL || font_fd < 0 || io_run_buf == NULL) return;
    const uint32_t chunk = (uint32_t)TTF_IO_RUN_MAX * TTF_IO_BLOCK;
    const uint32_t total = 512u * 1024u;
    const int64_t t0 = esp_timer_get_time();
    uint32_t done = 0;
    while (done < total) {
        uint32_t n = total - done;
        if (n > chunk) n = chunk;
        if (!io_read_raw(done, io_run_buf, n)) break;
        done += n;
    }
    const int64_t dt = esp_timer_get_time() - t0;
    font_file_pos = UINT32_MAX;  // 顺序读把位置推走了，让下一次走 lseek。
    if (done == 0 || dt <= 0) {
        ESP_LOGW(TAG, "fio: seq failed bytes=%u (probe)", (unsigned)done);
        return;
    }
    const double mbps = ((double)done / 1048576.0) * 1e6 / (double)dt;
    ESP_LOGI(TAG, "fio: seq %uK dt=%lldus mbps=%.2f (probe)",
             (unsigned)(done / 1024), (long long)dt, mbps);
}

static bool try_map_table_ex(
    uint32_t off, uint32_t len, uint8_t** ram, uint32_t* ram_off,
    uint32_t* ram_len, const char* name, bool defer_read
) {
    if (*ram != NULL) return true;
    // 拒绝也必须留痕：`map: reject <原因>` 是下一轮日志的第一判据。
    // A refusal must leave a trace: `map: reject <why>` is the first thing read next round.
    if (len < 4096) {
        ESP_LOGI(TAG, "map: reject %s tiny (%u B)", name, (unsigned)len);
        return false;
    }
    if (len > TTF_MAP_MAX) {
        ESP_LOGI(
            TAG, "map: reject %s over %u MB (len %u KB)",
            name, (unsigned)(TTF_MAP_MAX / (1024 * 1024)), (unsigned)(len / 1024)
        );
        return false;
    }
    size_t largest = heap_caps_get_largest_free_block(
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );
    if (!defer_read && largest < (size_t)len + TTF_MAP_RESERVE) {
        ESP_LOGI(
            TAG, "map: reject %s largest %u KB < need %u KB (%u + reserve %u)",
            name, (unsigned)(largest / 1024),
            (unsigned)((len + TTF_MAP_RESERVE) / 1024),
            (unsigned)(len / 1024), (unsigned)(TTF_MAP_RESERVE / 1024)
        );
        return false;
    }
    if (defer_read) {
        // 连分配也放到首屏后：开书时 PSRAM 正被排版占着，1.8 s 后 largest 通常更大。
        // Even the allocation waits: right after open the PSRAM is busy with layout.
        *ram_off = off;
        *ram_len = len;
        ESP_LOGI(TAG, "map: defer %s %u KB (loaded after first screen)", name, (unsigned)(len / 1024));
        return true;
    }
    uint8_t* p = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == NULL) {
        ESP_LOGI(TAG, "map: reject %s alloc failed (%u KB)", name, (unsigned)(len / 1024));
        return false;
    }
    int64_t t0 = esp_timer_get_time();
    if (!io_read_raw(off, p, len)) {
        heap_caps_free(p);
        ESP_LOGI(TAG, "map: reject %s read failed", name);
        return false;
    }
    *ram = p;
    *ram_off = off;
    *ram_len = len;
    ESP_LOGI(
        TAG, "map: %s %u MB ok (%s, %dms)",
        name, (unsigned)((len + 512 * 1024 - 1) / (1024 * 1024)), font_path,
        (int)((esp_timer_get_time() - t0) / 1000)
    );
    return true;
}

static bool try_map_table(
    uint32_t off, uint32_t len, uint8_t** ram, uint32_t* ram_off,
    uint32_t* ram_len, const char* name
) {
    return try_map_table_ex(off, len, ram, ram_off, ram_len, name, false);
}

static const char* font_basename(const char* path) {
    const char* slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

// Finder 拷到 FAT 会留下 ._xxx.ttf（AppleDouble）和 .DS_Store，不是真字体。
static bool is_junk_name(const char* name) {
    return name[0] == '.' || strncmp(name, "._", 2) == 0;
}

static bool is_ttf_name(const char* name) {
    if (is_junk_name(name)) return false;
    size_t len = strlen(name);
    return len >= 4 && strcasecmp(name + len - 4, ".ttf") == 0;
}

static void font_stem(const char* path, char* out, size_t n) {
    const char* slash = strrchr(path, '/');
    const char* name = slash != NULL ? slash + 1 : path;
    strlcpy(out, name, n);
    size_t len = strlen(out);
    if (len >= 4 && strcasecmp(out + len - 4, ".ttf") == 0) {
        out[len - 4] = '\0';
    }
}

static int font_item_cmp(const void* a, const void* b) {
    return strcasecmp(
        ((const ttf_font_item_t*)a)->name, ((const ttf_font_item_t*)b)->name
    );
}

static bool catalog_has_name(
    const ttf_font_item_t* items, int n, const char* name
) {
    for (int i = 0; i < n; i++) {
        if (strcasecmp(items[i].name, name) == 0) return true;
    }
    return false;
}

// 字体目录放 PSRAM，理由同文件列表。
// The font catalogue lives in PSRAM for the same reason as the file list.
static ttf_font_item_t *s_catalog;

static bool catalog_alloc(void) {
    if (!s_catalog)
        s_catalog = heap_caps_calloc(TTF_FONT_MAX, sizeof(ttf_font_item_t),
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_catalog != NULL;
}
static int s_catalog_n;

int ttf_font_scan(void) {
    if (!catalog_alloc()) return 0;
    s_catalog_n = 0;
    for (size_t d = 0; d < sizeof(k_font_dirs) / sizeof(k_font_dirs[0]); d++) {
        const char* font_dir = k_font_dirs[d] ? k_font_dirs[d] : app_settings_fonts_dir();
        DIR* dir = opendir(font_dir);
        if (dir == NULL) continue;
        struct dirent* ent;
        while ((ent = readdir(dir)) != NULL && s_catalog_n < TTF_FONT_MAX) {
            if (ent->d_name[0] == '.') continue; // Ignore macOS ._ font sidecars.
            if (!is_ttf_name(ent->d_name)) continue;
            char name[TTF_FONT_NAME_MAX];
            font_stem(ent->d_name, name, sizeof(name));
            if (name[0] == '\0' || catalog_has_name(s_catalog, s_catalog_n, name)) {
                continue;
            }
            snprintf(
                s_catalog[s_catalog_n].path, sizeof(s_catalog[s_catalog_n].path),
                "%s/%s", font_dir, ent->d_name
            );
            strlcpy(s_catalog[s_catalog_n].name, name, sizeof(s_catalog[0].name));
            s_catalog_n++;
        }
        closedir(dir);
    }
    if (s_catalog_n > 1) {
        qsort(s_catalog, (size_t)s_catalog_n, sizeof(s_catalog[0]), font_item_cmp);
    }
    return s_catalog_n;
}

int ttf_font_count(void) {
    return s_catalog_n;
}

const ttf_font_item_t* ttf_font_item(int index) {
    if (index < 0 || index >= s_catalog_n) return NULL;
    return &s_catalog[index];
}

static int try_open_path(const char* path) {
    int fd = open(path, O_RDONLY);
    if (fd >= 0) {
        strlcpy(font_path, path, sizeof(font_path));
        strlcpy(s_cur->f_load_path, path, sizeof(s_cur->f_load_path));
        ESP_LOGI(TAG, "using %s", path);
    }
    return fd;
}

/* 51 批：子集件优先。命名约定 `<dir>/subset-<字体stem>-<书tag>.ttf`；
 * 找不到就原路装主字体，行为与 50 批完全一致（双层结构的下层）。
 * 51: subset first by the `subset-<stem>-<tag>.ttf` convention; otherwise the
 * original face loads exactly as in batch 50 - that is the fallback layer. */
static char s_book_tag[24];
/* 52 批：当前书的路径，用来找书旁 `.sdr/fontcache.ttf`。只由阅读页在开书后设置。
 * 52: the open book's path, used to find `<book>.sdr/fontcache.ttf`. Set by the reader. */
static char s_book_path[TTF_FONT_PATH_MAX];
static bool s_sidecar_loaded;

void ttf_font_set_book_tag(const char* tag) {
    strlcpy(s_book_tag, tag != NULL ? tag : "", sizeof(s_book_tag));
}

void ttf_font_set_book_path(const char* path) {
    strlcpy(s_book_path, path != NULL ? path : "", sizeof(s_book_path));
}

bool ttf_font_sidecar_active(void) { return s_sidecar_loaded; }

static int fd_reader(void* ctx, uint32_t off, void* dst, uint32_t len) {
    int fd = *(int*)ctx;
    if (lseek(fd, (off_t)off, SEEK_SET) < 0) return -1;
    uint8_t* p = (uint8_t*)dst;
    uint32_t left = len;
    while (left) {
        ssize_t n = read(fd, p, left);
        if (n <= 0) return -1;
        p += n;
        left -= (uint32_t)n;
    }
    return 0;
}


/* ---- 53 批：副文件内容抽验 ----
 * 指纹（size^mtime^path）挡不住“同 size、同 2 秒桶内被覆盖”的字体。真正会出事的是
 * 供错字形，所以装载前从源字体的 loca 里抽 16 个字形，比对偏移与长度；任一失配即弃用
 * 副文件。成本是 16 次小读 + 一张 loca 表的目录解析，远低于对 18 MB 做 SHA-256。
 * The fingerprint cannot catch a same-size, same-2s-bucket overwrite. What actually
 * hurts is wrong glyphs, so 16 source loca entries are compared before the sidecar is
 * trusted. Cheaper than hashing 18 MB, and it catches the failure that matters. */
static bool read_font_loca_info(int fd, uint32_t* loca_off, bool* long_fmt, int* ng_out) {
    uint8_t hdr[12];
    if (lseek(fd, 0, SEEK_SET) < 0 || read(fd, hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr)) return false;
    if (memcmp(hdr, "\x00\x01\x00\x00", 4) != 0 && memcmp(hdr, "true", 4) != 0) return false;
    const int n = (int)((hdr[4] << 8) | hdr[5]);
    if (n <= 0 || n > 64) return false;
    uint8_t dir[64 * 16];
    if (read(fd, dir, (size_t)n * 16) != (ssize_t)((size_t)n * 16)) return false;
    uint32_t loca = 0, loca_len = 0, head = 0, maxp = 0;
    for (int i = 0; i < n; ++i) {
        const uint8_t* q = dir + (size_t)i * 16;
        const uint32_t off = ((uint32_t)q[8] << 24) | ((uint32_t)q[9] << 16) | ((uint32_t)q[10] << 8) | q[11];
        const uint32_t len = ((uint32_t)q[12] << 24) | ((uint32_t)q[13] << 16) | ((uint32_t)q[14] << 8) | q[15];
        if (memcmp(q, "loca", 4) == 0) { loca = off; loca_len = len; }
        else if (memcmp(q, "head", 4) == 0) { head = off; }
        else if (memcmp(q, "maxp", 4) == 0) { maxp = off; }
    }
    if (loca == 0 || head == 0 || maxp == 0) return false;
    uint8_t b[4];
    if (lseek(fd, (off_t)(head + 50), SEEK_SET) < 0 || read(fd, b, 2) != 2) return false;
    *long_fmt = ((b[0] << 8) | b[1]) != 0;
    if (lseek(fd, (off_t)(maxp + 4), SEEK_SET) < 0 || read(fd, b, 2) != 2) return false;
    *ng_out = (b[0] << 8) | b[1];
    if (*ng_out <= 0 || loca_len == 0) return false;
    *loca_off = loca;
    return true;
}

static bool sample_loca_ok(int fd, uint32_t loca_off, bool long_fmt, int ng,
                           const font_subset_sample_t* sm) {
    if (sm->old_gid + 1 >= ng) return false;
    uint8_t b[8];
    uint32_t a, c;
    if (long_fmt) {
        if (lseek(fd, (off_t)(loca_off + (uint32_t)sm->old_gid * 4u), SEEK_SET) < 0) return false;
        if (read(fd, b, 8) != 8) return false;
        a = ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
        c = ((uint32_t)b[4] << 24) | ((uint32_t)b[5] << 16) | ((uint32_t)b[6] << 8) | b[7];
    } else {
        if (lseek(fd, (off_t)(loca_off + (uint32_t)sm->old_gid * 2u), SEEK_SET) < 0) return false;
        if (read(fd, b, 4) != 4) return false;
        a = (uint32_t)(((b[0] << 8) | b[1]) * 2);
        c = (uint32_t)(((b[2] << 8) | b[3]) * 2);
    }
    return a == sm->offset && (uint32_t)(c - a) == (uint32_t)sm->len;
}

static bool sidecar_samples_ok(const char* source) {
    char path[TTF_FONT_PATH_MAX];
    if (!s_book_path[0] || !sidecar_book_file(s_book_path, SIDECAR_FONTCACHE, path, sizeof(path))) return true;
    int fd_sc = open(path, O_RDONLY);
    if (fd_sc < 0) return true;
    int ctx = fd_sc;
    const font_subset_io_t io = { fd_reader, NULL, NULL, &ctx };
    font_subset_sample_t sm[FONT_SUBSET_SAMPLES];
    const int n = font_subset_read_samples(&io, sm);
    close(fd_sc);
    if (n <= 0) return true;  // v1 副文件没有样本，交给指纹与像素门
    int fd = open(source, O_RDONLY);
    if (fd < 0) return false;
    uint32_t loca_off = 0;
    bool long_fmt = false;
    int num = 0;
    bool ok = read_font_loca_info(fd, &loca_off, &long_fmt, &num);
    int bad = 0;
    if (ok) {
        for (int i = 0; i < n; ++i) {
            if (!sample_loca_ok(fd, loca_off, long_fmt, num, &sm[i])) { ++bad; break; }
        }
    }
    close(fd);
    if (!ok || bad) {
        ESP_LOGW(TAG, "subset: fingerprint stale (%d/%d samples mismatched)", bad, n);
        return false;
    }
    ESP_LOGI(TAG, "subset: fingerprint content ok (%d samples)", n);
    return true;
}

/* 副文件优先：PICO 表里的字体指纹与书 tag 都对上才用，否则静默回原字体。
 * Sidecar first only when both the face fingerprint and the book tag match. */
static int open_sidecar_for(const char* preferred) {
    if (s_book_path[0] == '\0' || ttf_font_path_is_builtin(preferred)) return -1;
    char path[TTF_FONT_PATH_MAX];
    if (!sidecar_book_file(s_book_path, SIDECAR_FONTCACHE, path, sizeof(path))) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int fd_ctx = fd;
    const font_subset_io_t io = { fd_reader, NULL, NULL, &fd_ctx };
    font_subset_meta_t meta;
    const uint32_t fp = sidecar_font_fp(preferred);
    if (!font_subset_read_meta(&io, &meta)) {
        ESP_LOGI(TAG, "sidecar: reject %s (no PICO)", path);
        close(fd);
        return -1;
    }
    if (meta.font_fp != fp || meta.book_tag != (uint32_t)strtoul(s_book_tag, NULL, 16)
        || !sidecar_samples_ok(preferred)) {
        ESP_LOGI(TAG, "sidecar: reject %s (fp %08x/%08x tag %08x/%s)",
                 path, (unsigned)meta.font_fp, (unsigned)fp,
                 (unsigned)meta.book_tag, s_book_tag[0] ? s_book_tag : "-");
        close(fd);
        return -1;
    }
    s_sidecar_loaded = true;
    // font_path 是源字体身份（设置页/日志认它）；f_load_path 才是真正打开的文件。
    // mapload 的独立 fd 必须读 f_load_path，否则会用源字体的文件配副文件的偏移。
    strlcpy(font_path, preferred, sizeof(font_path));
    strlcpy(s_cur->f_load_path, path, sizeof(s_cur->f_load_path));
    ESP_LOGI(TAG, "sidecar: hit %s (%u glyphs, src %u KB) face=%s",
             path, (unsigned)meta.glyphs, (unsigned)(meta.source_bytes / 1024), preferred);
    return fd;
}

static int open_subset_for(const char* preferred) {
    if (s_book_tag[0] == '\0') return -1;
    const char* base = font_basename(preferred);
    if (base == NULL || base[0] == '\0' || strncmp(base, "subset-", 7) == 0) return -1;
    char stem[TTF_FONT_NAME_MAX];
    strlcpy(stem, base, sizeof(stem));
    char* dot = strrchr(stem, '.');
    if (dot != NULL) *dot = '\0';
    const char* slash = strrchr(preferred, '/');
    const size_t dir = slash != NULL ? (size_t)(slash - preferred + 1) : 0;
    char path[TTF_FONT_PATH_MAX];
    const int n = snprintf(
        path, sizeof(path), "%.*ssubset-%s-%s.ttf",
        (int)dir, preferred, stem, s_book_tag
    );
    if (n <= 0 || (size_t)n >= sizeof(path)) return -1;
    const int fd = try_open_path(path);
    if (fd >= 0) {
        ESP_LOGI(TAG, "subset: hit tag=%s", s_book_tag);
    }
    return fd;
}

static int open_font_file(const char* preferred) {
    if (preferred == NULL || ttf_font_path_is_builtin(preferred)
        || is_junk_name(font_basename(preferred))) {
        return -1;
    }
    s_sidecar_loaded = false;
    const int side = open_sidecar_for(preferred);
    if (side >= 0) return side;
    // 51 批的 `subset-<stem>-<tag>.ttf` 仍是第二层；52 批不删它，便于回退对照。
    const int sub = open_subset_for(preferred);
    if (sub >= 0) return sub;
    return try_open_path(preferred);
}

const char* ttf_font_path(void) {
    // 系统字体的路径永远取自 0 号槽：内嵌字体可能占着游标，设置页问的仍是系统字体。
    // The system path always comes from slot 0: an embedded face may own the cursor,
    // but the settings page is still asking about the system face.
    return s_slots[TTF_FONT_SLOT_SYSTEM].f_path;
}

bool ttf_font_path_is_builtin(const char* path) {
    return path == NULL || path[0] == '\0' || strcmp(path, TTF_FONT_BUILTIN) == 0;
}

bool ttf_font_is_builtin(void) {
    const ttf_slot_t* sys = &s_slots[TTF_FONT_SLOT_SYSTEM];
    return sys->f_ready && sys->f_mem != NULL;
}

const char* ttf_font_display_name(void) {
    static char name[TTF_FONT_NAME_MAX];
    const char* path = s_slots[TTF_FONT_SLOT_SYSTEM].f_path;
    if (ttf_font_is_builtin() || ttf_font_path_is_builtin(path)) return "思源黑体（内建）";
    if (path[0] == '\0') return "";
    font_stem(path, name, sizeof(name));
    return ttf_font_localized_name(name);
}

const char* ttf_font_localized_name(const char* stem) {
    if (!stem) return "";
    if (!strcasecmp(stem, "Song")) return "思源宋体";
    if (!strcasecmp(stem, "Hei")) return "思源黑体";
    if (!strcasecmp(stem, "Kai")) return "思源楷体";
    if (!strcasecmp(stem, "FangSong")) return "思源仿宋";
    if (!strcasecmp(stem, "WenKai")) return "文楷";
    if (!strcasecmp(stem, "KingHwa")) return "京华老宋";
    if (!strcasecmp(stem, "ChillKai")) return "寒蝉正楷";
    if (!strcasecmp(stem, "CangErYunHei05")) return "仓耳云黑05";
    return stem;
}

static bool find_sfnt_table(
    const uint8_t* header, size_t header_len, const char* tag,
    uint32_t* offset, uint32_t* length
) {
    if (header_len < 12) return false;
    uint16_t count = be16(header + 4);
    for (uint16_t i = 0; i < count; i++) {
        size_t rec = 12 + (size_t)i * 16;
        if (rec + 16 > header_len) return false;
        if (memcmp(header + rec, tag, 4) == 0) {
            *offset = be32(header + rec + 8);
            *length = be32(header + rec + 12);
            return true;
        }
    }
    return false;
}

static uint32_t file_glyph_off(int gid) {
    if (gid < 0 || gid > num_glyphs) return 0;
    if (loca_long) return be32(file_loca + (size_t)gid * 4);
    return (uint32_t)be16(file_loca + (size_t)gid * 2) * 2u;
}

static uint32_t file_glyph_len(int gid) {
    if (gid < 0 || gid >= num_glyphs) return 0;
    uint32_t a = file_glyph_off(gid);
    uint32_t b = file_glyph_off(gid + 1);
    return b > a ? b - a : 0;
}

static void set_work_loca(int gid, uint32_t off) {
    uint8_t* loca = font_data + work_loca_off;
    if (loca_long) {
        put_be32(loca + (size_t)gid * 4, off);
    } else {
        put_be16(loca + (size_t)gid * 2, (uint16_t)(off / 2));
    }
}

static bool enqueue_composite_children(
    const uint8_t* blob, uint32_t blob_len, int* tree, int* tree_n
) {
    if (blob_len < 10) return true;
    if ((int16_t)be16(blob) >= 0) return true;

    size_t p = 10;
    while (p + 4 <= blob_len) {
        uint16_t flags = be16(blob + p);
        int gidx = (int)be16(blob + p + 2);
        p += 4;
        if (flags & 1) {
            if (p + 4 > blob_len) break;
            p += 4;
        } else {
            if (p + 2 > blob_len) break;
            p += 2;
        }
        if (flags & (1 << 3)) p += 2;
        else if (flags & (1 << 6)) p += 4;
        else if (flags & (1 << 7)) p += 8;
        if (gidx >= 0 && gidx < num_glyphs) {
            bool seen = false;
            for (int i = 0; i < *tree_n; i++) {
                if (tree[i] == gidx) {
                    seen = true;
                    break;
                }
            }
            if (!seen) {
                if (*tree_n >= TTF_TREE_MAX) return false;
                tree[(*tree_n)++] = gidx;
            }
        }
        if ((flags & (1 << 5)) == 0) break;
    }
    return true;
}

/* ---- gvar 变体 / gvar variation ---- */
static int s_stroke_adjust;

static int clamp_weight(int wght) {
    if (wght < wght_min) return wght_min;
    if (wght > wght_max) return wght_max;
    return wght;
}

static float f2dot14(int16_t v) {
    return (float)v / 16384.0f;
}

static float norm_wght(void) {
    int w = current_weight;
    if (w == wght_def) return 0.0f;
    if (w < wght_def) {
        if (wght_def == wght_min) return 0.0f;
        return (float)(w - wght_def) / (float)(wght_def - wght_min);
    }
    if (wght_max == wght_def) return 0.0f;
    return (float)(w - wght_def) / (float)(wght_max - wght_def);
}

static float tuple_scalar(float peak, float start, float end, bool intermediate) {
    float n = norm_wght();
    if (intermediate) {
        if (n < start || n > end) return 0.0f;
        if (n == peak) return 1.0f;
        if (n < peak) {
            if (peak == start) return 1.0f;
            return (n - start) / (peak - start);
        }
        if (peak == end) return 1.0f;
        return (end - n) / (end - peak);
    }
    if (peak == 0.0f) return 1.0f;
    if (n == peak) return 1.0f;
    if (peak > 0.0f && (n < 0.0f || n > peak)) return 0.0f;
    if (peak < 0.0f && (n > 0.0f || n < peak)) return 0.0f;
    return n / peak;
}

static bool read_packed_points(
    const uint8_t** pp, const uint8_t* end, uint16_t* pts, int* n_out
) {
    if (*pp >= end) return false;
    uint8_t b = *(*pp)++;
    if (b == 0) {
        *n_out = -1;
        return true;
    }
    int count = b;
    if (b & 0x80) {
        if (*pp >= end) return false;
        count = ((b & 0x7F) << 8) | *(*pp)++;
    }
    if (count > TTF_MAX_VAR_PTS) return false;
    int n = 0;
    uint16_t last = 0;
    while (n < count) {
        if (*pp >= end) return false;
        uint8_t ctrl = *(*pp)++;
        int words = ctrl & 0x80;
        int run = (ctrl & 0x7F) + 1;
        for (int i = 0; i < run && n < count; i++) {
            uint16_t delta;
            if (words) {
                if (*pp + 2 > end) return false;
                delta = (uint16_t)(((*pp)[0] << 8) | (*pp)[1]);
                *pp += 2;
            } else {
                if (*pp >= end) return false;
                delta = *(*pp)++;
            }
            last = (uint16_t)(last + delta);
            pts[n++] = last;
        }
    }
    *n_out = n;
    return true;
}

static bool read_packed_deltas(
    const uint8_t** pp, const uint8_t* end, int count, int16_t* out
) {
    int n = 0;
    while (n < count) {
        if (*pp >= end) return false;
        uint8_t ctrl = *(*pp)++;
        int run = (ctrl & 0x3F) + 1;
        if (ctrl & 0x80) {
            for (int i = 0; i < run && n < count; i++) out[n++] = 0;
        } else if (ctrl & 0x40) {
            for (int i = 0; i < run && n < count; i++) {
                if (*pp + 2 > end) return false;
                out[n++] = (int16_t)(((*pp)[0] << 8) | (*pp)[1]);
                *pp += 2;
            }
        } else {
            for (int i = 0; i < run && n < count; i++) {
                if (*pp >= end) return false;
                out[n++] = (int8_t)(*(*pp)++);
            }
        }
    }
    return true;
}

// TrueType IUP：按原坐标在两个已赋值点之间插值未赋值点。
static void iup_contour(float* delta, const int16_t* org, int begin, int end) {
    int n = end - begin + 1;
    if (n <= 0) return;
    int first = -1;
    for (int i = 0; i < n; i++) {
        if (!isnan(delta[begin + i])) {
            first = i;
            break;
        }
    }
    if (first < 0) {
        for (int i = 0; i < n; i++) delta[begin + i] = 0.0f;
        return;
    }
    int touched = 0;
    for (int i = 0; i < n; i++) {
        if (!isnan(delta[begin + i])) touched++;
    }
    if (touched == 1) {
        float v = delta[begin + first];
        for (int i = 0; i < n; i++) delta[begin + i] = v;
        return;
    }

    int prev = first;
    for (int step = 1; step <= n; step++) {
        int i = (first + step) % n;
        if (isnan(delta[begin + i]) && step < n) continue;
        int next = i;
        if (step == n) next = first;
        int ia = begin + prev;
        int ib = begin + next;
        int16_t ca = org[ia];
        int16_t cb = org[ib];
        float da = delta[ia];
        float db = delta[ib];
        int j = (prev + 1) % n;
        while (j != next) {
            int ij = begin + j;
            int16_t c = org[ij];
            if (ca == cb) {
                delta[ij] = da;
            } else if ((c <= ca && c <= cb) || (c >= ca && c >= cb)) {
                int16_t da_abs = c >= ca ? (int16_t)(c - ca) : (int16_t)(ca - c);
                int16_t db_abs = c >= cb ? (int16_t)(c - cb) : (int16_t)(cb - c);
                delta[ij] = da_abs <= db_abs ? da : db;
            } else {
                delta[ij] = da + (db - da) * (float)(c - ca) / (float)(cb - ca);
            }
            j = (j + 1) % n;
        }
        prev = next;
        if (step == n) break;
    }
}

static void iup_axis(
    float* delta, const int16_t* org, int n_pts, const int16_t* endpts, int n_contours
) {
    int start = 0;
    for (int c = 0; c < n_contours; c++) {
        int last = endpts[c];
        if (last >= n_pts) last = n_pts - 1;
        if (last >= start) iup_contour(delta, org, start, last);
        start = last + 1;
    }
    for (int i = 0; i < n_pts; i++) {
        if (isnan(delta[i])) delta[i] = 0.0f;
    }
}

static bool decode_simple_xy(
    const uint8_t* blob, uint32_t len,
    int16_t* x, int16_t* y, uint8_t* on, int16_t* endpts,
    int* n_pts, int* n_contours, const uint8_t** ins, uint16_t* ins_len
) {
    if (len < 10) return false;
    int16_t contours = (int16_t)be16(blob);
    if (contours <= 0 || contours > 64) return false;
    if ((uint32_t)(10 + contours * 2 + 2) > len) return false;
    for (int i = 0; i < contours; i++) endpts[i] = (int16_t)be16(blob + 10 + i * 2);
    int n = endpts[contours - 1] + 1;
    if (n <= 0 || n > TTF_MAX_PTS) return false;
    uint16_t ilen = be16(blob + 10 + contours * 2);
    size_t p = (size_t)(12 + contours * 2 + ilen);
    if (p > len) return false;
    *ins = blob + 12 + contours * 2;
    *ins_len = ilen;

    uint8_t* flags = work->flags;
    int i = 0;
    while (i < n) {
        if (p >= len) return false;
        uint8_t f = blob[p++];
        flags[i] = f;
        i++;
        if (f & 0x08) {
            if (p >= len) return false;
            int rep = blob[p++];
            while (rep-- > 0 && i < n) flags[i++] = f;
        }
    }
    int16_t acc = 0;
    for (i = 0; i < n; i++) {
        uint8_t f = flags[i];
        if (f & 0x02) {
            if (p >= len) return false;
            int16_t d = blob[p++];
            acc = (int16_t)(acc + ((f & 0x10) ? d : -d));
        } else if (!(f & 0x10)) {
            if (p + 2 > len) return false;
            acc = (int16_t)(acc + (int16_t)be16(blob + p));
            p += 2;
        }
        x[i] = acc;
        on[i] = (uint8_t)(f & 0x01);
    }
    acc = 0;
    for (i = 0; i < n; i++) {
        uint8_t f = flags[i];
        if (f & 0x04) {
            if (p >= len) return false;
            int16_t d = blob[p++];
            acc = (int16_t)(acc + ((f & 0x20) ? d : -d));
        } else if (!(f & 0x20)) {
            if (p + 2 > len) return false;
            acc = (int16_t)(acc + (int16_t)be16(blob + p));
            p += 2;
        }
        y[i] = acc;
    }
    *n_pts = n;
    *n_contours = contours;
    return true;
}

static uint32_t encode_simple_xy(
    uint8_t* out, uint32_t cap,
    const int16_t* x, const int16_t* y, const uint8_t* on,
    const int16_t* endpts, int n_pts, int n_contours,
    const uint8_t* ins, uint16_t ins_len
) {
    uint32_t need = (uint32_t)(10 + n_contours * 2 + 2 + ins_len + n_pts * 5);
    if (need > cap) return 0;
    put_be16(out, (uint16_t)n_contours);
    int16_t xmin = x[0], xmax = x[0], ymin = y[0], ymax = y[0];
    for (int i = 1; i < n_pts; i++) {
        if (x[i] < xmin) xmin = x[i];
        if (x[i] > xmax) xmax = x[i];
        if (y[i] < ymin) ymin = y[i];
        if (y[i] > ymax) ymax = y[i];
    }
    put_be16(out + 2, (uint16_t)xmin);
    put_be16(out + 4, (uint16_t)ymin);
    put_be16(out + 6, (uint16_t)xmax);
    put_be16(out + 8, (uint16_t)ymax);
    for (int i = 0; i < n_contours; i++) {
        put_be16(out + 10 + i * 2, (uint16_t)endpts[i]);
    }
    put_be16(out + 10 + n_contours * 2, ins_len);
    size_t p = (size_t)(12 + n_contours * 2);
    if (ins_len > 0) memcpy(out + p, ins, ins_len);
    p += ins_len;
    for (int i = 0; i < n_pts; i++) out[p++] = (uint8_t)(on[i] ? 0x01 : 0x00);
    int16_t prev = 0;
    for (int i = 0; i < n_pts; i++) {
        int16_t d = (int16_t)(x[i] - prev);
        if (d == 0) {
            out[12 + n_contours * 2 + ins_len + i] |= 0x10;
        } else {
            put_be16(out + p, (uint16_t)d);
            p += 2;
        }
        prev = x[i];
    }
    prev = 0;
    for (int i = 0; i < n_pts; i++) {
        int16_t d = (int16_t)(y[i] - prev);
        if (d == 0) {
            out[12 + n_contours * 2 + ins_len + i] |= 0x20;
        } else {
            put_be16(out + p, (uint16_t)d);
            p += 2;
        }
        prev = y[i];
    }
    return (uint32_t)p;
}

static bool apply_gvar_deltas(
    float* dx, float* dy, const int16_t* ox, const int16_t* oy,
    int n_outline, int n_var, const int16_t* endpts, int n_contours,
    const uint8_t* data, uint32_t data_len
) {
    if (data_len < 4) return false;
    uint16_t tvc = be16(data);
    int tuple_n = tvc & 0x0FFF;
    bool share_pts = (tvc & 0x8000) != 0;
    uint16_t data_off = be16(data + 2);
    if (data_off > data_len) return false;

    const uint8_t* hp = data + 4;
    const uint8_t* end = data + data_len;
    const uint8_t* sp = data + data_off;
    uint16_t* shared_pts = work->shared_pts;
    int shared_n = -2;
    if (share_pts) {
        if (!read_packed_points(&sp, end, shared_pts, &shared_n)) return false;
    }

    int16_t* xdel = work->xdel;
    int16_t* ydel = work->ydel;
    uint16_t* pts = work->pts;

    for (int t = 0; t < tuple_n; t++) {
        if (hp + 4 > end) return false;
        uint16_t ti = be16(hp + 2);
        hp += 4;
        float peak = 0.0f, start = 0.0f, endc = 0.0f;
        bool intermediate = (ti & 0x4000) != 0;
        if (ti & 0x8000) {
            if (hp + 2 > end) return false;
            peak = f2dot14((int16_t)be16(hp));
            hp += 2;
        } else {
            int idx = ti & 0x0FFF;
            if (idx >= shared_tuple_count) return false;
            peak = f2dot14(shared_tuple_f2dot14[idx]);
        }
        if (intermediate) {
            if (hp + 4 > end) return false;
            start = f2dot14((int16_t)be16(hp));
            endc = f2dot14((int16_t)be16(hp + 2));
            hp += 4;
        }
        float scalar = tuple_scalar(peak, start, endc, intermediate);
        int pn = -1;
        if (ti & 0x2000) {
            if (!read_packed_points(&sp, end, pts, &pn)) return false;
        } else if (share_pts) {
            pn = shared_n;
            if (pn > 0) memcpy(pts, shared_pts, (size_t)pn * sizeof(pts[0]));
        }
        int delta_n = (pn < 0) ? n_var : pn;
        if (delta_n > TTF_MAX_VAR_PTS) return false;
        if (!read_packed_deltas(&sp, end, delta_n, xdel)) return false;
        if (!read_packed_deltas(&sp, end, delta_n, ydel)) return false;
        if (scalar == 0.0f) continue;

        float* tdx = work->tdx;
        float* tdy = work->tdy;
        uint8_t* setx = work->setx;
        uint8_t* sety = work->sety;
        memset(setx, 0, (size_t)n_outline);
        memset(sety, 0, (size_t)n_outline);
        memset(tdx, 0, sizeof(work->tdx));
        memset(tdy, 0, sizeof(work->tdy));
        if (pn < 0) {
            for (int i = 0; i < n_outline && i < delta_n; i++) {
                tdx[i] = (float)xdel[i] * scalar;
                tdy[i] = (float)ydel[i] * scalar;
                setx[i] = 1;
                sety[i] = 1;
            }
        } else {
            for (int i = 0; i < pn; i++) {
                int pi = pts[i];
                if (pi < n_outline) {
                    tdx[pi] = (float)xdel[i] * scalar;
                    tdy[pi] = (float)ydel[i] * scalar;
                    setx[pi] = 1;
                    sety[pi] = 1;
                }
            }
            for (int i = 0; i < n_outline; i++) {
                if (!setx[i]) tdx[i] = NAN;
                if (!sety[i]) tdy[i] = NAN;
            }
            iup_axis(tdx, ox, n_outline, endpts, n_contours);
            iup_axis(tdy, oy, n_outline, endpts, n_contours);
        }
        for (int i = 0; i < n_outline; i++) {
            dx[i] += tdx[i];
            dy[i] += tdy[i];
        }
        (void)n_var;
    }
    return true;
}

static bool apply_gvar_simple(uint8_t* blob, uint32_t* len, uint32_t cap, int gid) {
    uint32_t a = gvar_glyph_off[gid];
    uint32_t b = gvar_glyph_off[gid + 1];
    if (b <= a || b - a > TTF_GVAR_SLICE_MAX) return true;
    uint8_t* slice = work->slice;
    if (!file_read_at(file_gvar_off + gvar_data_array_off + a, slice, b - a)) {
        return false;
    }

    int16_t* x = work->x;
    int16_t* y = work->y;
    int16_t* endpts = work->endpts;
    uint8_t* on = work->on;
    int n_pts = 0, n_contours = 0;
    const uint8_t* ins = NULL;
    uint16_t ins_len = 0;
    if (!decode_simple_xy(blob, *len, x, y, on, endpts, &n_pts, &n_contours, &ins, &ins_len)) {
        return true;
    }
    int n_var = n_pts + 4;
    float* dx = work->dx;
    float* dy = work->dy;
    memset(dx, 0, sizeof(work->dx));
    memset(dy, 0, sizeof(work->dy));
    if (!apply_gvar_deltas(
            dx, dy, x, y, n_pts, n_var, endpts, n_contours, slice, b - a
        )) {
        return true;
    }
    for (int i = 0; i < n_pts; i++) {
        x[i] = (int16_t)lroundf((float)x[i] + dx[i]);
        y[i] = (int16_t)lroundf((float)y[i] + dy[i]);
    }
    uint32_t encoded = encode_simple_xy(
        blob, cap, x, y, on, endpts, n_pts, n_contours, ins, ins_len
    );
    if (encoded == 0) return false;
    *len = encoded;
    return true;
}

static bool apply_gvar_composite(uint8_t* blob, uint32_t len, int gid) {
    uint32_t a = gvar_glyph_off[gid];
    uint32_t b = gvar_glyph_off[gid + 1];
    if (b <= a || b - a > TTF_GVAR_SLICE_MAX) return true;
    uint8_t* slice = work->slice;
    if (!file_read_at(file_gvar_off + gvar_data_array_off + a, slice, b - a)) {
        return false;
    }

    typedef struct {
        size_t arg_off;
        bool words;
        int16_t x;
        int16_t y;
    } comp_t;
    comp_t comps[16];
    int ncomp = 0;
    size_t p = 10;
    while (p + 4 <= len && ncomp < 16) {
        uint16_t flags = be16(blob + p);
        p += 4;
        comps[ncomp].arg_off = p;
        comps[ncomp].words = (flags & 1) != 0;
        if (flags & 1) {
            if (p + 4 > len) break;
            comps[ncomp].x = (int16_t)be16(blob + p);
            comps[ncomp].y = (int16_t)be16(blob + p + 2);
            p += 4;
        } else {
            if (p + 2 > len) break;
            comps[ncomp].x = (int8_t)blob[p];
            comps[ncomp].y = (int8_t)blob[p + 1];
            p += 2;
        }
        if (flags & (1 << 3)) p += 2;
        else if (flags & (1 << 6)) p += 4;
        else if (flags & (1 << 7)) p += 8;
        ncomp++;
        if ((flags & (1 << 5)) == 0) break;
    }
    if (ncomp == 0) return true;

    // 复合 gvar 点序：4 个幻影点 + 每分量 4 点，前两个是原点 x/y。
    int n_var = 4 + 4 * ncomp;
    const uint8_t* data = slice;
    uint32_t data_len = b - a;
    if (data_len < 4) return true;
    uint16_t tvc = be16(data);
    int tuple_n = tvc & 0x0FFF;
    bool share_pts = (tvc & 0x8000) != 0;
    uint16_t data_off = be16(data + 2);
    if (data_off > data_len) return true;
    const uint8_t* hp = data + 4;
    const uint8_t* end = data + data_len;
    const uint8_t* sp = data + data_off;
    uint16_t* shared_pts = work->shared_pts;
    int shared_n = -2;
    if (share_pts && !read_packed_points(&sp, end, shared_pts, &shared_n)) return true;

    int16_t* xdel = work->xdel;
    int16_t* ydel = work->ydel;
    uint16_t* pts = work->pts;
    float cdx[16] = {0};
    float cdy[16] = {0};

    for (int t = 0; t < tuple_n; t++) {
        if (hp + 4 > end) break;
        uint16_t ti = be16(hp + 2);
        hp += 4;
        float peak = 0.0f, start = 0.0f, endc = 0.0f;
        bool intermediate = (ti & 0x4000) != 0;
        if (ti & 0x8000) {
            if (hp + 2 > end) break;
            peak = f2dot14((int16_t)be16(hp));
            hp += 2;
        } else {
            int idx = ti & 0x0FFF;
            if (idx >= shared_tuple_count) break;
            peak = f2dot14(shared_tuple_f2dot14[idx]);
        }
        if (intermediate) {
            if (hp + 4 > end) break;
            start = f2dot14((int16_t)be16(hp));
            endc = f2dot14((int16_t)be16(hp + 2));
            hp += 4;
        }
        float scalar = tuple_scalar(peak, start, endc, intermediate);
        int pn = -1;
        if (ti & 0x2000) {
            if (!read_packed_points(&sp, end, pts, &pn)) break;
        } else if (share_pts) {
            pn = shared_n;
            if (pn > 0) memcpy(pts, shared_pts, (size_t)pn * sizeof(pts[0]));
        }
        int delta_n = (pn < 0) ? n_var : pn;
        if (delta_n > TTF_MAX_VAR_PTS) break;
        if (!read_packed_deltas(&sp, end, delta_n, xdel)) break;
        if (!read_packed_deltas(&sp, end, delta_n, ydel)) break;
        if (scalar == 0.0f) continue;

        if (pn < 0) {
            for (int i = 0; i < ncomp; i++) {
                int pi = 4 + 4 * i;
                if (pi < delta_n) cdx[i] += (float)xdel[pi] * scalar;
                if (pi + 1 < delta_n) cdy[i] += (float)ydel[pi] * scalar;
            }
        } else {
            for (int i = 0; i < pn; i++) {
                int pi = pts[i];
                if (pi < 4) continue;
                int ci = (pi - 4) / 4;
                int which = (pi - 4) % 4;
                if (ci < 0 || ci >= ncomp) continue;
                if (which == 0) cdx[ci] += (float)xdel[i] * scalar;
                if (which == 1) cdy[ci] += (float)ydel[i] * scalar;
            }
        }
    }

    for (int i = 0; i < ncomp; i++) {
        int16_t nx = (int16_t)lroundf((float)comps[i].x + cdx[i]);
        int16_t ny = (int16_t)lroundf((float)comps[i].y + cdy[i]);
        uint8_t* arg = blob + comps[i].arg_off;
        if (comps[i].words) {
            put_be16(arg, (uint16_t)nx);
            put_be16(arg + 2, (uint16_t)ny);
        } else {
            if (nx < -128) nx = -128;
            if (nx > 127) nx = 127;
            if (ny < -128) ny = -128;
            if (ny > 127) ny = 127;
            arg[0] = (uint8_t)nx;
            arg[1] = (uint8_t)ny;
        }
    }
    return true;
}

static bool ensure_work(void) {
    if (work != NULL) return true;
    work = heap_caps_calloc(1, sizeof(ttf_work_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return work != NULL;
}

static bool apply_gvar_to_blob(uint8_t* blob, uint32_t* len, uint32_t cap, int gid) {
    if (!gvar_ready || current_weight == wght_def || gid < 0 || gid >= num_glyphs) {
        return true;
    }
    if (!ensure_work()) return false;
    if (*len < 2) return true;
    int16_t contours = (int16_t)be16(blob);
    if (contours > 0) return apply_gvar_simple(blob, len, cap, gid);
    if (contours < 0) return apply_gvar_composite(blob, *len, gid);
    return true;
}

static void reset_variation(void) {
    gvar_ready = false;
    heap_caps_free(gvar_glyph_off);
    gvar_glyph_off = NULL;
    file_gvar_off = 0;
    file_gvar_len = 0;
    gvar_data_array_off = 0;
    shared_tuple_count = 0;
    gvar_axis_count = 0;
    wght_min = TTF_WGHT_MIN;
    wght_def = TTF_WGHT_DEF;
    wght_max = TTF_WGHT_MAX;
    current_weight = TTF_WGHT_DEF;
}

static bool load_variation(const uint8_t* header, size_t header_len) {
    reset_variation();
    uint32_t fvar_off = 0, fvar_len = 0;
    uint32_t gvar_off = 0, gvar_len = 0;
    if (!find_sfnt_table(header, header_len, "fvar", &fvar_off, &fvar_len)
        || !find_sfnt_table(header, header_len, "gvar", &gvar_off, &gvar_len)) {
        ESP_LOGW(TAG, "no fvar/gvar, weight locked to default");
        return false;
    }
    file_gvar_len = gvar_len;
    uint8_t fvar[32];
    if (!file_read_at(fvar_off, fvar, sizeof(fvar))) return false;
    uint16_t axis_off = be16(fvar + 4);
    uint16_t axis_n = be16(fvar + 8);
    uint16_t axis_sz = be16(fvar + 10);
    if (axis_n < 1 || axis_sz < 20) return false;
    uint8_t axis[20];
    if (!file_read_at(fvar_off + axis_off, axis, 20)) return false;
    if (memcmp(axis, "wght", 4) != 0) {
        ESP_LOGW(TAG, "first axis is not wght");
    }
    wght_min = (int)lroundf((float)((int32_t)be32(axis + 4)) / 65536.0f);
    wght_def = (int)lroundf((float)((int32_t)be32(axis + 8)) / 65536.0f);
    wght_max = (int)lroundf((float)((int32_t)be32(axis + 12)) / 65536.0f);

    uint8_t gh[20];
    if (!file_read_at(gvar_off, gh, sizeof(gh))) return false;
    gvar_axis_count = be16(gh + 4);
    shared_tuple_count = be16(gh + 6);
    uint32_t shared_off = be32(gh + 8);
    uint16_t gc = be16(gh + 12);
    uint16_t flags = be16(gh + 14);
    gvar_data_array_off = be32(gh + 16);
    const bool gvar_long = (flags & 1u) != 0;
    if (gc != (uint16_t)num_glyphs || gvar_axis_count < 1) {
        ESP_LOGW(TAG, "gvar header mismatch gc=%u flags=%u", gc, flags);
        return false;
    }
    if (shared_tuple_count > 8) shared_tuple_count = 8;
    if (shared_tuple_count > 0) {
        uint8_t st[16];
        if (!file_read_at(gvar_off + shared_off, st, (size_t)shared_tuple_count * 2)) {
            return false;
        }
        for (int i = 0; i < shared_tuple_count; i++) {
            shared_tuple_f2dot14[i] = (int16_t)be16(st + i * 2);
        }
    }
    gvar_glyph_off = heap_caps_malloc(
        (size_t)(num_glyphs + 1) * 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );
    if (gvar_glyph_off == NULL) return false;
    // 短偏移是 16 位字偏移（×2）；子集 TTF 常走短格式，源 VF 是长格式。
    const size_t off_bytes = (size_t)(num_glyphs + 1) * (gvar_long ? 4u : 2u);
    if (!file_read_at(gvar_off + 20, gvar_glyph_off, off_bytes)) {
        heap_caps_free(gvar_glyph_off);
        gvar_glyph_off = NULL;
        return false;
    }
    uint8_t* raw = (uint8_t*)gvar_glyph_off;
    if (gvar_long) {
        for (int i = 0; i <= num_glyphs; i++) {
            gvar_glyph_off[i] = be32(raw + (size_t)i * 4);
        }
    } else {
        for (int i = num_glyphs; i >= 0; i--) {
            gvar_glyph_off[i] = (uint32_t)be16(raw + (size_t)i * 2) * 2u;
        }
    }
    file_gvar_off = gvar_off;
    gvar_ready = true;
    current_weight = 400;
    ESP_LOGI(
        TAG, "gvar wght %d..%d def %d, %d shared tuples",
        wght_min, wght_max, wght_def, shared_tuple_count
    );
    return true;
}

// 把当前字形及其复合引用从 SD 填进工作字体的 glyf 窗口，并改写 loca。
static bool pack_glyph_tree(int root_gid) {
    // CFF 字形由 stb 直接从 CFF 表取，没有 glyf 可打包。
    // CFF outlines come straight out of the CFF table, so there is no glyf run to pack.
    if (cff_outline) return true;
    if (root_gid == packed_root && current_weight == packed_weight) {
        return true;
    }
    if (root_gid < 0 || root_gid >= num_glyphs) return true;

    int tree[TTF_TREE_MAX];
    int tree_n = 0;
    tree[tree_n++] = root_gid;

    uint8_t* arena = font_data + work_glyf_off;
    uint32_t packed = 0;
    for (int i = 0; i < tree_n; i++) {
        int gid = tree[i];
        uint32_t len = file_glyph_len(gid);
        if (packed + len > TTF_GLYF_ARENA) {
            ESP_LOGE(TAG, "glyf arena overflow gid=%d len=%u", gid, (unsigned)len);
            return false;
        }
        uint8_t* blob = arena + packed;
        if (len > 0
            && !file_read_at(file_glyf_off + file_glyph_off(gid), blob, len)) {
            return false;
        }
        uint32_t used = len;
        if (len > 0) {
            uint32_t varied = len;
            if (apply_gvar_to_blob(
                    blob, &varied, TTF_GLYF_ARENA - packed, gid
                )) {
                used = varied;
            }
        }
        set_work_loca(gid, packed);
        packed += used;
        packed = (packed + 3u) & ~3u;
        if (packed > TTF_GLYF_ARENA) return false;
        set_work_loca(gid + 1, packed);
        if (used >= 2 && !enqueue_composite_children(blob, used, tree, &tree_n)) {
            return false;
        }
    }
    packed_root = root_gid;
    packed_weight = current_weight;
    return true;
}

static uint32_t align4(uint32_t v) {
    return (v + 3u) & ~3u;
}

static bool copy_table(
    uint8_t* dst, uint32_t dst_off, uint32_t file_off, uint32_t length
) {
    return file_read_at(file_off, dst + dst_off, length);
}

static uint8_t* build_working_font(const uint8_t* header, size_t header_len) {
    // OTTO 是 CFF/OpenType：没有 glyf/loca，拼"工作字体"无从谈起。stb 自己会读 CFF 表，
    // 所以整份原始字体就是字体数据；字节已在 PSRAM，借用不复制。文件型字体（SD 上的
    // 系统字体）不支持这条路径，得先把整份读进内存才有意义。
    // OTTO means CFF/OpenType: there is no glyf/loca, so there is nothing to assemble. stb
    // reads the CFF table itself, so the original bytes are the font data; they are already in
    // PSRAM and are borrowed rather than copied. A file-backed face (a system font on the card)
    // is not supported here, since it would have to be read in full first.
    if (header_len >= 4 && memcmp(header, "OTTO", 4) == 0) {
        if (font_mem == NULL) {
            ESP_LOGW(TAG, "CFF face is file-backed; only in-memory CFF is supported");
            return NULL;
        }
        uint32_t maxp_off = 0, maxp_len = 0;
        if (!find_sfnt_table(header, header_len, "maxp", &maxp_off, &maxp_len) ||
            maxp_len < 6 || (size_t)maxp_off + 6 > font_mem_len) {
            ESP_LOGW(TAG, "CFF face has no usable maxp table");
            return NULL;
        }
        s_cur->f_cff = true;
        s_cur->f_data_borrowed = true;
        num_glyphs = be16(font_mem + maxp_off + 4);
        file_glyf_off = 0;
        file_glyf_len = 0;
        file_loca = NULL;
        file_loca_len = 0;
        work_loca_off = 0;
        work_glyf_off = 0;
        return (uint8_t*)font_mem;
    }

    const char* tags[] = { "cmap", "glyf", "head", "hhea", "hmtx", "loca", "maxp" };
    sfnt_table_t src[7];
    for (int i = 0; i < 7; i++) {
        memcpy(src[i].tag, tags[i], 4);
        if (memcmp(tags[i], "glyf", 4) == 0) {
            uint32_t glyf_len = 0;
            if (!find_sfnt_table(header, header_len, "glyf", &file_glyf_off, &glyf_len)) {
                // OTTO（CFF/OpenType）没有 glyf/loca，这套引擎只做 TrueType 轮廓；这里以前
                // 静默返回，装载失败时看不出是字体格式不对还是文件坏了。
                // An OTTO (CFF/OpenType) face has no glyf/loca and this engine only handles
                // TrueType outlines. This used to return silently, leaving a failed load
                // indistinguishable from a corrupt file.
                ESP_LOGW(TAG, "no glyf table: CFF/OpenType face unsupported");
                return NULL;
            }
            file_glyf_len = glyf_len;
            src[i].offset = 0;
            src[i].length = TTF_GLYF_ARENA;
            continue;
        }
        if (!find_sfnt_table(
                header, header_len, tags[i], &src[i].offset, &src[i].length
            )) {
            ESP_LOGE(TAG, "missing table %.4s", tags[i]);
            return NULL;
        }
    }

    uint32_t cursor = 12 + 7 * 16;
    uint32_t dst_off[7];
    uint32_t total = cursor;
    for (int i = 0; i < 7; i++) {
        dst_off[i] = total;
        total = align4(total + src[i].length);
    }

    uint8_t* data = heap_caps_calloc(1, total, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (data == NULL) return NULL;

    put_be32(data, 0x00010000);
    put_be16(data + 4, 7);
    put_be16(data + 6, 64);
    put_be16(data + 8, 2);
    put_be16(data + 10, 32);

    for (int i = 0; i < 7; i++) {
        uint8_t* rec = data + 12 + i * 16;
        memcpy(rec, src[i].tag, 4);
        put_be32(rec + 8, dst_off[i]);
        put_be32(rec + 12, src[i].length);
        if (memcmp(src[i].tag, "glyf", 4) == 0) continue;
        if (!copy_table(data, dst_off[i], src[i].offset, src[i].length)) {
            heap_caps_free(data);
            return NULL;
        }
    }

    work_loca_off = dst_off[5];
    work_glyf_off = dst_off[1];
    file_loca_len = src[5].length;
    file_loca = heap_caps_malloc(file_loca_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (file_loca == NULL) {
        heap_caps_free(data);
        return NULL;
    }
    memcpy(file_loca, data + work_loca_off, file_loca_len);

    uint8_t* head = data + dst_off[2];
    loca_long = be16(head + 50) != 0;
    uint8_t* maxp = data + dst_off[6];
    num_glyphs = be16(maxp + 4);
    return data;
}

static uint32_t decode_utf8(const char** cursor) {
    const uint8_t* p = (const uint8_t*)*cursor;
    if (p[0] == 0) return 0;
    if (p[0] < 0x80) {
        *cursor += 1;
        return p[0];
    }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *cursor += 2;
        return ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 && (p[2] & 0xC0) == 0x80) {
        *cursor += 3;
        return ((uint32_t)(p[0] & 0x0F) << 12)
            | ((uint32_t)(p[1] & 0x3F) << 6)
            | (p[2] & 0x3F);
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80
        && (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *cursor += 4;
        return ((uint32_t)(p[0] & 0x07) << 18)
            | ((uint32_t)(p[1] & 0x3F) << 12)
            | ((uint32_t)(p[2] & 0x3F) << 6)
            | (p[3] & 0x3F);
    }
    *cursor += 1;
    return 0xFFFD;
}

static int clamp_size(int size) {
    return size == TTF_SIZE_LARGE ? TTF_SIZE_LARGE : TTF_SIZE_SMALL;
}

static int size_to_px(int size) {
    return clamp_size(size) == TTF_SIZE_LARGE ? TTF_PIXEL_LARGE : TTF_PIXEL_SMALL;
}

static int clamp_px(int pixel_height) {
    if (pixel_height < 12) return 12;
    // 锁屏91em需要更高的原生栅格高度；仍小于8位缓存键上限。
    // The 91em lock count needs a taller native raster; stay below the byte-sized cache key limit.
    if (pixel_height > 160) return 160;
    return pixel_height;
}

/* ---- 63c D：正文缺字回退 face / fallback face for body text ----
 * 正文（book_layout）只走 `ttf_draw_text_px*`，没有翻译页那条「逐字判覆盖→回退」链；
 * 用户把阅读字体选成 DejaVuSans（cmap 不含中文）后，每个汉字命中 `.notdef`（有真实
 * 轮廓的方框），整页 tofu。翻译页正常，是因为 `ui_text_reader` 自带回退。
 *
 * 修法在引擎层：以 `builtin_ttf_start`（flash 里的只读数据，不复制）单独 InitFont 一份
 * 回退 face。取字形、量宽、逐字 advance **三处同源**地先问当前 face，缺字再问回退
 * face——量宽与实际落墨用的是同一把尺子，断行不会错位；中文走 builtin 的**矢量**
 * 轮廓（63 批建立的「不糊」不倒退）；英文仍是用户选的字体。
 *
 * 回退 face 直接在 flash 上做 CFF/glyf 读取，不进当前字体的工作字形区（那是另一套
 * loca/arena，混用会写坏）；builtin 是静态 CFF，没有 gvar，也不需要打包。
 *
 * Body text only goes through ttf_draw_text_px*, with none of the per-glyph fallback the
 * AI page has. Under DejaVuSans (no CJK cmap) every ideograph hits .notdef, a real box
 * outline, hence full-page tofu. The fix lives in the engine: a separate fallback face
 * InitFont'ed straight on the read-only builtin bytes in flash. Glyph fetch, width
 * measurement and per-glyph advance all ask the current face first and the fallback face
 * on a miss - one ruler for layout and ink, so line breaks stay put; Chinese renders from
 * builtin's vector outlines (the 63-batch "no blur" win is kept); Latin stays the user's
 * face. The fallback reads flash in place and never touches the current face's working
 * glyf arena (a different loca/arena; mixing them corrupts it). */
static stbtt_fontinfo* s_fb_info;  ///< PSRAM 里的回退 face（见下：不占 .bss 大块）
static int s_fb_state;            ///< 0 = 未尝试 / 1 = 就绪 / -1 = 失败
static unsigned s_fb_glyphs;      ///< 自上次 flush 起回退取字形的次数 / fallback picks since flush

/* 为什么 fontinfo 放 PSRAM 而不是 .bss：本工程对 .bss 极度敏感（`.bss` 排在堆前面，
 * 每大 1 B 堆基址就挪 1 B，装箱非线性——26.9.22 一次 +2,064 B 让 largest 塌了 6,144）。
 * 一个 stbtt_fontinfo 约 120 B，直接放进 .bss 等于拿 120 B 去赌 DMA floor。放进 PSRAM
 * 只留一个指针，静态开销压到 12 B（指针 + 状态 + 计数）。读出走 stb 自己的 memcpy，
 * PSRAM 与 flash 一视同仁。
 * Why PSRAM: this project is extremely sensitive to .bss (.bss sits before the heap, so
 * every byte moves the heap base, and packing is non-linear - 26.9.22's +2,064 B cost
 * 6,144 B of largest). A stbtt_fontinfo is ~120 B; putting it in .bss would gamble the DMA
 * floor on 120 bytes. In PSRAM only a pointer remains, cutting the static cost to 12 B.
 * stb reads through its own memcpy, so PSRAM behaves like flash here. */
static bool fallback_face_ready(void) {
    if (s_fb_state == 0) {
        if (s_fb_info == NULL) {
            s_fb_info = heap_caps_calloc(1, sizeof(*s_fb_info),
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        }
        const int off = stbtt_GetFontOffsetForIndex(builtin_ttf_start, 0);
        if (s_fb_info != NULL && off >= 0 && stbtt_InitFont(s_fb_info, builtin_ttf_start, off)) {
            s_fb_state = 1;
            ESP_LOGI(TAG, "font fallback face ready (%u KB, %d glyphs)",
                     (unsigned)((builtin_ttf_end - builtin_ttf_start) / 1024),
                     s_fb_info->numGlyphs);
        } else {
            s_fb_state = -1;
            // 回退面起不来就保持旧行为（画 .notdef），不阻塞任何绘制。
            // If the fallback cannot come up, keep the old behaviour (.notdef); never block a draw.
            ESP_LOGW(TAG, "font fallback face failed");
        }
    }
    return s_fb_state > 0;
}

typedef struct {
    const stbtt_fontinfo* face;
    int gid;
    bool fallback;
} face_pick_t;

/* 当前 face 优先，缺字再问回退 face。三处（栅格化/量宽/advance）都必须走这里，
 * 否则「装行算的」与「画出来的」不是同一把尺子——63 批 B-6 咬的就是这一条。 */
/* Current face first, fallback face on a miss. All three consumers (rasterize, measure,
 * advance) must come through here, or line breaking and ink disagree - 63-batch B-6. */
static face_pick_t face_pick(uint32_t codepoint) {
    face_pick_t pick = { &font_info, 0, false };
    pick.gid = stbtt_FindGlyphIndex(&font_info, (int)codepoint);
    if (pick.gid != 0) return pick;
    if (fallback_face_ready()) {
        const int fg = stbtt_FindGlyphIndex(s_fb_info, (int)codepoint);
        if (fg != 0) {
            pick.face = s_fb_info;
            pick.gid = fg;
            pick.fallback = true;
        }
    }
    return pick;
}

static inline float face_scale(const stbtt_fontinfo* face, int pixel_height) {
    return stbtt_ScaleForPixelHeight(face, (float)clamp_px(pixel_height));
}

/* 每页一行汇总用：取走「自上次调用以来」的回退字形数并清零。 */
/* Per-page summary: take the fallback-pick count since the last call and clear it. */
unsigned ttf_fallback_flush(void) {
    const unsigned n = s_fb_glyphs;
    s_fb_glyphs = 0;
    return n;
}

/* ---- 字形缓存 / Glyph cache ---- */
static unsigned cache_bucket(uint32_t codepoint, int size) {
    return (unsigned)((codepoint * 33u + (uint32_t)size) % TTF_CACHE_BUCKETS);
}

// 新条目 calloc 后 prev/next 都是 NULL，但并不在链表里。若把「prev==NULL」
// 当成「我就是头」，会把整条 LRU 掐掉，只剩刚插入的那一个；unload / 超限
// 淘汰都只走 LRU，于是旧字形永远留在哈希桶里，换字体后还会被命中。
static void lru_detach(glyph_entry_t* entry) {
    if (entry->lru_prev != NULL) {
        entry->lru_prev->lru_next = entry->lru_next;
    } else if (lru_head == entry) {
        lru_head = entry->lru_next;
    }
    if (entry->lru_next != NULL) {
        entry->lru_next->lru_prev = entry->lru_prev;
    } else if (lru_tail == entry) {
        lru_tail = entry->lru_prev;
    }
    entry->lru_prev = NULL;
    entry->lru_next = NULL;
}

static void lru_touch(glyph_entry_t* entry) {
    if (lru_head == entry) return;
    lru_detach(entry);
    entry->lru_next = lru_head;
    if (lru_head != NULL) lru_head->lru_prev = entry;
    lru_head = entry;
    if (lru_tail == NULL) lru_tail = entry;
}

// 字形缓存的总预算。TTF_CACHE_LIMIT 原来是每槽的，多槽之后那是 4 × 512 KB，而字体字节、
// loca 和字形表本身已经吃掉好几 MB；抽干 PSRAM 的症状不是文字出问题，而是插图解码拿不到
// 连续内存——翻几页之后图片就没了。所以这里按所有槽合起来算。
// One budget for all glyph caches. TTF_CACHE_LIMIT used to be per slot, which across four slots
// is 4 x 512 KB, on top of the face bytes, loca and the outline tables. Draining PSRAM does not
// show up as broken text but as illustration decoding that cannot get a contiguous block:
// images disappear after a few page turns. So the budget is now shared.
static size_t s_cache_total;

static void cache_reset(void) {
    size_t n = 0;
    for (unsigned i = 0; i < TTF_CACHE_BUCKETS; i++) {
        glyph_entry_t* entry = cache_buckets[i];
        cache_buckets[i] = NULL;
        while (entry != NULL) {
            glyph_entry_t* next = entry->hash_next;
            heap_caps_free(entry->bitmap);
            heap_caps_free(entry);
            entry = next;
            n++;
        }
    }
    lru_head = NULL;
    lru_tail = NULL;
    s_cache_total -= cache_bytes;
    cache_bytes = 0;
    if (bench_on) bench.cache_drop += (uint32_t)n;
    if (n > 0) {
        ESP_LOGI(TAG, "glyph cache dropped %u entries", (unsigned)n);
    }
}

// 本槽已经淘汰干净还是超预算，说明份额被别的槽占着；整体清一次。
// 让缓存反复回填，好过让整页插图解码失败。
// This slot is empty and we are still over budget, so another slot is holding it: drop them
// all. Refilling caches beats a page of illustrations that cannot be decoded.
static void cache_clear_all(void) {
    int keep = s_cur_index;
    for (int i = 0; i < TTF_FONT_SLOTS; i++) {
        if (!s_slots[i].f_ready || i == keep) continue;
        s_cur_index = i;
        s_cur = &s_slots[i];
        cache_reset();
    }
    s_cur_index = keep;
    s_cur = &s_slots[keep];
}

static void cache_evict_one(void) {
    glyph_entry_t* victim = lru_tail;
    if (victim == NULL) return;
    lru_detach(victim);

    unsigned bucket = cache_bucket(victim->codepoint, victim->size);
    glyph_entry_t** slot = &cache_buckets[bucket];
    while (*slot != NULL) {
        if (*slot == victim) {
            *slot = victim->hash_next;
            break;
        }
        slot = &(*slot)->hash_next;
    }

    cache_bytes -= victim->bitmap_bytes + sizeof(*victim);
    s_cache_total -= victim->bitmap_bytes + sizeof(*victim);
    if (bench_on) bench.cache_evict++;
    heap_caps_free(victim->bitmap);
    heap_caps_free(victim);
}

static void cache_reserve(size_t extra) {
    while (lru_tail != NULL && s_cache_total + extra > TTF_CACHE_LIMIT) {
        cache_evict_one();
    }
    if (s_cache_total + extra > TTF_CACHE_LIMIT) cache_clear_all();
}

static glyph_entry_t* cache_lookup(uint32_t codepoint, int size) {
    unsigned bucket = cache_bucket(codepoint, size);
    for (glyph_entry_t* entry = cache_buckets[bucket]; entry != NULL; entry = entry->hash_next) {
        if (entry->codepoint == codepoint && entry->size == (uint8_t)size
            && entry->weight == (uint16_t)current_weight && entry->stroke == s_stroke_adjust) {
            lru_touch(entry);
            return entry;
        }
    }
    return NULL;
}

/* 49 批：一次栅格化内部分项耗时，由包装层读走。仅供观测，不参与控制流。
 * 49-batch: per-phase timings of one rasterize call, read by the wrapper. Observability only. */
static int64_t s_probe_alloc_us;
static int64_t s_probe_stroke_us;

static glyph_entry_t* rasterize_glyph_body(uint32_t codepoint, int pixel_height) {
    // 63c D：缺字回退与其余两处共用 face_pick——同一个码点在「量宽」和「落墨」时
    // 必须落到同一张 face 上，否则行宽与字形各说各话。
    // 63c D: the same face_pick as measure/advance, so a codepoint resolves to one face
    // for both measurement and ink.
    const face_pick_t pick = face_pick(codepoint);
    const int gid = pick.gid;
    const stbtt_fontinfo* face = pick.face;
    if (pick.fallback) {
        ++s_fb_glyphs;
    } else if (!pack_glyph_tree(gid)) {
        // 只有当前 face 走工作字形区；回退 face 直接在 flash 上读，见本段顶部注释。
        // Only the current face uses the working glyf arena; the fallback reads flash in
        // place - see the note at the top of this block.
        return NULL;
    }

    float scale = face_scale(face, pixel_height);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBox(face, gid, scale, scale, &x0, &y0, &x1, &y1);

    int width = x1 - x0;
    int height = y1 - y0;
    if (width < 0) width = 0;
    if (height < 0) height = 0;

    if (width > 1024 || height > 1024 || (size_t)width * height > TTF_CACHE_LIMIT / 2) return NULL;
    size_t bitmap_bytes = (size_t)width * (size_t)height;
    cache_reserve(bitmap_bytes + sizeof(glyph_entry_t));

    int64_t a0 = bench_on ? esp_timer_get_time() : 0;
    glyph_entry_t* entry = heap_caps_calloc(
        1, sizeof(*entry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
    );
    if (entry == NULL) return NULL;

    if (bitmap_bytes > 0) {
        entry->bitmap = heap_caps_malloc(
            bitmap_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT
        );
        if (entry->bitmap == NULL) {
            heap_caps_free(entry);
            return NULL;
        }
        if (bench_on) s_probe_alloc_us = esp_timer_get_time() - a0;
        stbtt_MakeGlyphBitmap(
            face, entry->bitmap, width, height, width, scale, scale, gid
        );
    } else if (bench_on) {
        s_probe_alloc_us = esp_timer_get_time() - a0;
    }

    if (bitmap_bytes && s_stroke_adjust) {
        int pad=((s_stroke_adjust<0?-s_stroke_adjust:s_stroke_adjust)+15)/16;
        size_t adjusted_bytes = (size_t)(width + 2*pad) * (height + 2*pad);
        uint8_t *adjusted = heap_caps_malloc(adjusted_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!adjusted) {
            heap_caps_free(entry->bitmap);
            heap_caps_free(entry);
            return NULL;
        }
        int64_t w0 = bench_on ? esp_timer_get_time() : 0;
        ttf_stroke_filter_fine(adjusted, entry->bitmap, width, height, pixel_height, s_stroke_adjust);
        if (bench_on) s_probe_stroke_us += esp_timer_get_time() - w0;
        heap_caps_free(entry->bitmap);
        entry->bitmap = adjusted;
        width += 2*pad; height += 2*pad; x0 -= pad; y0 -= pad;
        bitmap_bytes = adjusted_bytes;
        cache_reserve(bitmap_bytes + sizeof(*entry));
    }
    int advance = 0;
    int lsb = 0;
    stbtt_GetGlyphHMetrics(face, gid, &advance, &lsb);

    entry->codepoint = codepoint;
    entry->size = (uint8_t)pixel_height;
    entry->weight = (uint16_t)current_weight;
    entry->stroke = (int8_t)s_stroke_adjust;
    entry->width = (int16_t)width;
    entry->height = (int16_t)height;
    entry->left = (int16_t)x0;
    entry->top = (int16_t)(-y0);
    entry->advance_x = (int16_t)lroundf(advance * scale);
    entry->bitmap_bytes = bitmap_bytes;
    entry->from_fallback = pick.fallback ? 1u : 0u;

    unsigned bucket = cache_bucket(codepoint, pixel_height);
    entry->hash_next = cache_buckets[bucket];
    cache_buckets[bucket] = entry;
    cache_bytes += bitmap_bytes + sizeof(*entry);
    s_cache_total += bitmap_bytes + sizeof(*entry);
    if (bench_on) bench.cache_store++;
    lru_touch(entry);
    return entry;
}

/* 56 批：光栅口径证伪用的轮廓点数。只读 glyf 头的 numberOfContours 与
 * endPtsOfContours 末项，不解析轮廓、不调 stb——落点选在 ft 计时窗口之外，
 * 所以这个读数只增加分母，不改变被测的 ft 时间。
 * 简单字形：点数 = 末控制点下标 + 1。
 * 复合字形：numberOfContours < 0，沿组件链递归累加（最多 4 层、每层 64 个组件）。
 * 56: contour-point denominator. Reads only numberOfContours and the last
 * endPtsOfContours entry from the glyf header - no outline parse, no stb call -
 * and runs outside the ft timing window so it adds a denominator, not cost. */
static int glyph_point_count(const stbtt_fontinfo* info, int gid, int depth) {
    if (info == NULL || info->data == NULL || depth > 4) return 0;
    const int g = stbtt__GetGlyfOffset(info, gid);
    if (g < 0) return 0;
    const unsigned char* d = info->data + g;
    const int n = (int)(short)(((unsigned)d[0] << 8) | d[1]);
    if (n == 0) return 0;
    if (n > 0) {
        if (n > 0x4000) return 0;                       // 结构自洽性护栏
        const int last = (int)(short)(((unsigned)d[10 + (n - 1) * 2] << 8) |
                                      d[10 + (n - 1) * 2 + 1]);
        return last >= 0 ? last + 1 : 0;
    }
    int total = 0;
    int p = 10;
    for (int k = 0; k < 64; ++k) {
        const unsigned flags = ((unsigned)d[p] << 8) | d[p + 1];
        const int idx = ((int)d[p + 2] << 8) | d[p + 3];
        total += glyph_point_count(info, idx, depth + 1);
        p += 4;
        p += (flags & 0x0001) ? 4 : 2;                  // ARG_1_AND_2_ARE_WORDS
        if (flags & 0x0008) p += 2;                     // WE_HAVE_A_SCALE
        else if (flags & 0x0040) p += 4;                // WE_HAVE_AN_X_AND_Y_SCALE
        else if (flags & 0x0080) p += 8;                // WE_HAVE_A_TWO_BY_TWO
        if (!(flags & 0x0020)) break;                   // MORE_COMPONENTS
    }
    return total;
}

// 49 批包装：只在窗口内计时，窗口外原样直通，控制流与返回指针完全相同。
// 49-batch wrapper: timing only inside a probe window; outside it is a straight
// pass-through with identical control flow and return value.
static glyph_entry_t* rasterize_glyph(uint32_t codepoint, int pixel_height) {
    if (!bench_on) return rasterize_glyph_body(codepoint, pixel_height);
    int64_t t0 = esp_timer_get_time();
    int64_t sd0 = bench.fio_sd_us;
    s_probe_alloc_us = 0;
    s_probe_stroke_us = 0;
    glyph_entry_t* entry = rasterize_glyph_body(codepoint, pixel_height);
    int64_t dt = esp_timer_get_time() - t0;
    int64_t sd = bench.fio_sd_us - sd0;
    if (sd < 0) sd = 0;
    bench.raster_calls++;
    bench.raster_sd_us += sd;
    bench.raster_alloc_us += s_probe_alloc_us;
    bench.raster_stroke_us += s_probe_stroke_us;
    int64_t ft = dt - sd - s_probe_alloc_us - s_probe_stroke_us;
    if (ft < 0) ft = 0;
    bench.raster_ft_us += ft;
    if (probe_slot() == TTF_PROBE_PHASE_PREP) bench.raster_by_prep++;
    else bench.raster_by_render++;
    if (s_bold_now) bench.raster_by_bionic++;
    // 56 批：点数在 ft 窗口之外累计（上面 dt/ft 已定型），只做分母。
    // 56: points accumulate after the ft window closed; denominator only.
    bench.raster_pts += (uint32_t)glyph_point_count(
        &font_info, stbtt_FindGlyphIndex(&font_info, (int)codepoint), 0);
    if (entry == NULL) bench.fault_gid0++;
    return entry;
}

static const glyph_entry_t* get_glyph(uint32_t codepoint, int pixel_height) {
    if (!font_ready) return NULL;
    const int64_t g0 = bench_on ? esp_timer_get_time() : 0;
    // 57：同一把尺也给 blit 探针，取用耗时不再靠 present 的累计值反推。
    // 量宽/断行也会调到这里，只有绘制循环内（depth>0）才记账。
    const bool bp = s_blit_probe && s_text_draw_depth > 0;
    const int64_t b0 = bp ? esp_timer_get_time() : 0;
    pixel_height = clamp_px(pixel_height);
    if (bench_on) bench.glyphs++;
    glyph_entry_t* entry = cache_lookup(codepoint, pixel_height);
    if (entry != NULL) {
        if (bench_on) {
            bench.hits++;
            bench.fault_arena++;
            const int64_t dt = esp_timer_get_time() - g0;
            s_glyph_us += dt;
            bench.hit_us += dt;
            bench.hit_calls++;
        }
        if (bp) {
            const int64_t dt = esp_timer_get_time() - b0;
            s_blit_glyph_us += dt;
            s_blit_hit_us += dt;
            s_blit_glyph_calls++;
            s_blit_hit_calls++;
        }
        return entry;
    }
    if (bench_on) {
        bench.misses++;
        bench.fault_raster++;
    }
    int64_t t0 = bench_on ? esp_timer_get_time() : 0;
    // 58：绘制窗口内的 miss 单独记账——首次落墨时的现栅格是首屏 glyph 的全部。
    const int64_t r0 = bp ? esp_timer_get_time() : 0;
    entry = rasterize_glyph(codepoint, pixel_height);
    if (bench_on) {
        bench.raster_us += esp_timer_get_time() - t0;
        s_glyph_us += esp_timer_get_time() - g0;
    }
    if (bp) {
        const int64_t r1 = esp_timer_get_time();
        s_blit_glyph_us += r1 - b0;
        s_blit_glyph_calls++;
        s_blit_raster_us += r1 - r0;
        s_blit_raster_n++;
    }
    return entry;
}

int64_t ttf_probe_glyph_us(void) { return s_glyph_us; }
void ttf_probe_glyph_reset(void) { s_glyph_us = 0; }

/* ---- 绘制期的字体切换 / Faces during a draw ---- */

// 一行里可能混着几种字体：正文用书内字体，行内数字/引文用另一种。调用方在绘制前
// 交出这一行的切换点，绘制循环走到哪个字节就换哪套字体；行宽、字距、两端对齐的
// 算法一个字都不动，只有取字形的槽跟着变。
// A line may mix faces: body text in a book face, inline digits or quotes in another. The
// caller hands over this line's switch points before drawing; the glyph loop follows them.
// Line width, tracking and justification math are untouched -- only the slot changes.
static const ttf_run_t* s_draw_runs;
static size_t s_draw_run_count;

void ttf_draw_set_runs(const ttf_run_t* runs, size_t count) {
    s_draw_runs = (runs != NULL && count > 0) ? runs : NULL;
    s_draw_run_count = s_draw_runs != NULL ? count : 0;
    // 先站到首段的字体上：各绘制函数开头的 font_ready 判断看的就是当前槽。首段没装载
    // 就留在原地，绘制循环自己会按段跳过它。
    // Stand on the first run's face: the font_ready test at the top of each draw entry
    // checks the current slot. An unloaded first run is left alone and skipped by the loop.
    if (s_draw_runs != NULL && ttf_font_slot_ready(s_draw_runs[0].slot)) {
        ttf_font_select(s_draw_runs[0].slot);
    }
}

// 一行里的 run 很少（通常只有一个），线性看过去比二分更快也更好读。
// A line has few runs, usually one, so a linear walk beats a binary search.
static uint8_t run_slot_at(size_t offset) {
    uint8_t slot = s_draw_runs[0].slot;
    for (size_t i = 1; i < s_draw_run_count; ++i) {
        if (s_draw_runs[i].offset > offset) break;
        slot = s_draw_runs[i].slot;
    }
    return slot;
}

// 绘制循环每个字都调用，所以只在真的换槽时才动游标。没有 run 表时什么都不做，
// 保持单字体调用方的行为完全不变。
// Called once per glyph, so the cursor only moves on a real change. With no run table it
// does nothing, leaving single-face callers exactly as they were.
static inline void run_apply(size_t offset) {
    if (s_draw_runs == NULL) return;
    uint8_t slot = run_slot_at(offset);
    // 没装载成功的槽一律不选：否则循环会拿一张空字体去取字形。
    // Never select an unloaded slot, or the loop would look glyphs up in an empty face.
    if (slot != (uint8_t)s_cur_index && ttf_font_slot_ready(slot)) ttf_font_select(slot);
}

static void warm_text_io(int pixel_height, const char* text, const char* end);

// 按 run 分段预热分块 IO：不同字体的块缓存是分开的，混在一起 flush 会串槽。
// Warm block IO per run: each face keeps its own block cache, and flushing them together
// would mix slots.
static void warm_runs(int pixel_height, const char* text) {
    const char* end = text + strlen(text);
    if (s_draw_runs == NULL) {
        warm_text_io(pixel_height, text, end);
        return;
    }
    for (size_t i = 0; i < s_draw_run_count; ++i) {
        const char* from = text + s_draw_runs[i].offset;
        const char* to = i + 1 < s_draw_run_count ? text + s_draw_runs[i + 1].offset : end;
        if (from >= end || to <= from) continue;
        if (to > end) to = end;
        ttf_font_select(s_draw_runs[i].slot);
        warm_text_io(pixel_height, from, to);
    }
}

static void warm_text_io(int pixel_height, const char* text, const char* end) {
    // CFF 没有 glyf 分块可预读：`file_loca` 是空的，照旧走下去会取到空表。
    // There are no glyf blocks to prefetch for CFF: `file_loca` is empty and the walk below
    // would index a null table.
    if (text == NULL || glyf_ram != NULL || cff_outline) return;
    touch_n = 0;
    const char* cursor = text;
    uint32_t cps[TTF_GATHER_MAX];
    int seen = 0;
    pixel_height = clamp_px(pixel_height);
    while (cursor < end && *cursor != '\0' && seen < TTF_GATHER_MAX) {
        uint32_t cp = decode_utf8(&cursor);
        if (cp == 0) break;
        bool dup = false;
        for (int i = 0; i < seen; i++) {
            if (cps[i] == cp) {
                dup = true;
                break;
            }
        }
        if (dup) continue;
        cps[seen++] = cp;
        if (cache_lookup(cp, pixel_height) != NULL) continue;
        int gid = stbtt_FindGlyphIndex(&font_info, (int)cp);
        if (gid < 0 || gid >= num_glyphs) continue;
        uint32_t goff = file_glyf_off + file_glyph_off(gid);
        // 已在块缓存的就不再进 touch 队列：49 批的队列上限 96 常被重复块占满，
        // 真正没装的块反而排不进去。预检后队列只装缺块，一页的块一次就能排完。
        // Skip blocks already resident: the 49 queue cap was regularly filled by
        // duplicates, leaving genuinely missing blocks unqueued.
        if (io_find(goff & ~(uint32_t)(TTF_IO_BLOCK - 1)) < 0) {
            io_touch(goff, file_glyph_len(gid));
        }
        if (gvar_ready && current_weight != wght_def && gvar_glyph_off != NULL) {
            uint32_t a = gvar_glyph_off[gid];
            uint32_t b = gvar_glyph_off[gid + 1];
            if (b > a) {
                io_touch(file_gvar_off + gvar_data_array_off + a, b - a);
            }
        }
    }
    io_flush_touches();
}

// 相邻字形对的额外推进。**三端共用**：度量、绘制、布局累加。
// 表是离线展平的（tools/gen_kern_table.py），键是内置字体的字形 id——所以非内置字体
// 一律返回 0（静默无 kern，[124] 细则 1），绝不能让别的字体按错的 id 去调字距。
// One kern function for measure, draw and layout. The table is keyed by the builtin
// face's glyph ids, hence any other face returns 0 (silent no-kern, [124] rule 1).
// 63c D：回退字形不参与 kern——它的 gid 在当前 face 里是 0，下面 `left_gid <= 0` 的
// 早退已经保证跨 face 对 0 字距；这里**不许**改成用 face_pick 的 gid 查表，那等于拿
// 回退 face 的字形 id 去索引内置字体的 kern 表，会凭空造出字距（63cD3 咬这一条）。
// 63c D: fallback glyphs never kern - their gid in the current face is 0, and the
// `left_gid <= 0` early return below already yields zero across faces. Do NOT switch
// these lookups to face_pick gids: that would index the builtin kern table with the
// fallback face's ids and invent tracking (what 63cD3 pins down).
int ttf_kern_px(int pixel_height, uint32_t left_cp, uint32_t right_cp) {
    // 开关关掉 = 三端同时无字距：这是「同尺」的另一半——不是把绘制侧关掉、度量侧留着。
    // Switch off means no kerning on all three consumers at once, not on one side only.
    if (!app_typography_enhanced()) return 0;
    if (!font_ready || left_cp == 0 || right_cp == 0) return 0;
    if (!ttf_font_path_is_builtin(font_path)) return 0;
    const int left_gid = stbtt_FindGlyphIndex(&font_info, (int)left_cp);
    const int right_gid = stbtt_FindGlyphIndex(&font_info, (int)right_cp);
    if (left_gid <= 0 || right_gid <= 0) return 0;
    const uint32_t key = ((uint32_t)left_gid << KERN_GID_BITS) | (uint32_t)right_gid;
    int lo = 0, hi = KERN_PAIR_COUNT - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) >> 1;
        const uint32_t k = kern_pair_keys[mid];
        if (k == key) {
            const float scale =
                stbtt_ScaleForPixelHeight(&font_info, (float)clamp_px(pixel_height));
            return (int)lroundf((float)kern_pair_values[mid] * scale);
        }
        if (k < key) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

static int measure_width(int pixel_height, const char* text) {
    int width = 0;
    uint32_t prev_cp = 0;
    int prev_slot = s_cur_index;
    const char* cursor = text;
    while (*cursor != '\0') {
        // 63 批 B-6：run 把游标搬到另一张字体上时，两件账必须一起归零。
        // 1) scale 与 font_info 同源——旧版在循环外算一次，切槽后仍拿旧字体的
        //    缩放去乘新字体的 advance，量出来的行宽与画出来的不是一把尺子；
        // 2) prev_cp 归零——跨字体的 kerning 对没有意义，会凭空多出字距。
        // 量宽与绘制因此共用同一把尺子，断行位置才与落墨处一致。
        // Batch 63 B-6: when a run moves the cursor to another face, two ledgers reset.
        // 1) scale must match font_info - the old code computed it once outside the loop and
        //    kept using the previous face's scale on the new face's advance, so measured and
        //    painted widths disagreed; 2) prev_cp resets - kerning across faces is meaningless
        //    and invents tracking. Measure and paint now share one ruler, so line breaks land
        //    on the ink.
        run_apply((size_t)(cursor - text));
        if (s_cur_index != prev_slot) {
            prev_cp = 0;
            prev_slot = s_cur_index;
        }
        uint32_t cp = decode_utf8(&cursor);
        if (prev_cp != 0) width += ttf_kern_px(pixel_height, prev_cp, cp);
        prev_cp = cp;
        const glyph_entry_t* glyph = cache_lookup(cp, pixel_height);
        if (glyph != NULL) {
            width += glyph->advance_x;
        } else {
            // 排版只需字宽；实际绘制时才读取轮廓并生成位图。/ Layout needs advances only; drawing loads outlines and rasterizes.
            // 63c D：与栅格化同源（face_pick + 同一 scale），回退字形的宽度在这里也非零。
            // 63c D: same source as rasterization (face_pick + one scale); fallback glyphs
            // also contribute a non-zero advance here.
            const face_pick_t pick = face_pick(cp);
            int advance = 0, lsb = 0;
            stbtt_GetGlyphHMetrics(pick.face, pick.gid, &advance, &lsb);
            width += (int)lroundf(advance * face_scale(pick.face, pixel_height));
        }
    }
    return width;
}

// 单码位前进宽度。与 measure_width 共用 scale/取整，保证「装行算的」就是
// 「画出来的」；字体没有该码位时返回 0，调用方据此回退到内建点阵。
// **63c D 刻意不改这里**：`ui_text_reader_advance_px` 用「>0 才用 TTF、否则切点阵」
// 来给翻译页分段。若这里对缺字返回回退 face 的宽度，翻译页的点阵 run 会按矢量宽度
// 累加、却按点阵宽度落墨，逐字漂移——「翻译页零改动」的红线就破了。正文（book_layout）
// 走的是 measure_width 与 entry->advance_x，那两处已经是回退后的非零宽度。
// Single code-point advance. Shares measure_width's scale and rounding so the
// width used for line breaking is the width actually painted; returns 0 when the
// face has no glyph, which lets the caller fall back to the built-in bitmap.
// **63c D deliberately leaves this alone**: ui_text_reader_advance_px uses ">0 means TTF,
// else switch to the bitmap" to split AI-page runs. Returning a fallback width here would
// make bitmap runs advance by vector metrics while inking at bitmap metrics - per-glyph
// drift, breaking the "translation page untouched" red line. Body text (book_layout) uses
// measure_width and entry->advance_x, both of which already carry the fallback advance.
int ttf_codepoint_advance_px(int pixel_height, uint32_t codepoint) {
    if (!font_ready) return 0;
    int gid = stbtt_FindGlyphIndex(&font_info, (int)codepoint);
    if (gid == 0) return 0; // .notdef：视为未覆盖 / .notdef counts as uncovered
    float scale = stbtt_ScaleForPixelHeight(&font_info, (float)clamp_px(pixel_height));
    int advance = 0, lsb = 0;
    stbtt_GetGlyphHMetrics(&font_info, gid, &advance, &lsb);
    return (int)lroundf(advance * scale);
}

/* ---- 63 批：缺字短路集与字体代次 / absent-set and font generation ----
 * AI 释义页一屏几百个码点，缺字每遇到一次就要走 stbtt_FindGlyphIndex 的 cmap 二分。
 * 翻页时同一批缺字会被反复查——EEGO 文档里的「缺字多的页面超线性重复栅格化」。
 * 这里给每个字体槽一张 BMP 位图（65,536 位 = 8 KB，4 槽共 32 KB PSRAM）：查过缺的
 * 码点打上位，第二次直接命中，不再进 cmap。位图按槽分开，run 在两种字体间切换也不会
 * 串账（系统字体缺的字，书籍字体未必缺）。
 * 代次（generation）在装载、卸载、换字重时递增；位图随之整体作废，旧字体的缺字记录
 * 绝不会污染新字体。判读用 `font gen=N` 对齐。
 * Batch 63: an AI page holds hundreds of codepoints, and every miss runs the cmap binary
 * search in stbtt_FindGlyphIndex. Page turns re-query the same misses - the "superlinear
 * re-rasterization on miss-heavy pages" from the EEGO notes. Each face slot gets a BMP
 * bitset (65,536 bits = 8 KB, 32 KB total for 4 slots): a missed codepoint is marked and
 * short-circuits next time. The bitset is per slot, so a run alternating between two faces
 * cannot cross-contaminate (the system face may miss a glyph the book face has). The
 * generation bumps on load, unload and weight change and invalidates every bitset, so an
 * old face's misses never leak into a new one; `font gen=N` lines the log up. */
#define TTF_ABSENT_BYTES 8192u
static uint8_t* s_absent[TTF_FONT_SLOTS];
static unsigned s_absent_hits;
static uint32_t s_generation = 1;

uint32_t ttf_font_generation(void) { return s_generation; }

static void absent_clear_all(void) {
    for (int i = 0; i < TTF_FONT_SLOTS; ++i)
        if (s_absent[i]) memset(s_absent[i], 0, TTF_ABSENT_BYTES);
    s_absent_hits = 0;
}

static void generation_bump(void) {
    ++s_generation;
    absent_clear_all();
}

/* 取走「自上次调用以来」的短路命中数并清零；供每页一行汇总。 */
/* Take the short-circuit hit count since the last call and clear it; one line per page. */
unsigned ttf_absent_flush(void) {
    const unsigned n = s_absent_hits;
    s_absent_hits = 0;
    return n;
}

static bool absent_test(uint32_t cp) {
    if (cp > 0xFFFFu || s_cur_index < 0 || s_cur_index >= TTF_FONT_SLOTS) return false;
    const uint8_t* bits = s_absent[s_cur_index];
    return bits != NULL && ((bits[cp >> 3] >> (cp & 7u)) & 1u) != 0;
}

static void absent_mark(uint32_t cp) {
    if (cp > 0xFFFFu || s_cur_index < 0 || s_cur_index >= TTF_FONT_SLOTS) return;
    if (s_absent[s_cur_index] == NULL)
        s_absent[s_cur_index] = heap_caps_calloc(TTF_ABSENT_BYTES, 1,
                                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_absent[s_cur_index])
        s_absent[s_cur_index][cp >> 3] |= (uint8_t)(1u << (cp & 7u));
}

bool ttf_codepoint_covered(uint32_t codepoint) {
    if (!font_ready) return false;
    if (absent_test(codepoint)) { ++s_absent_hits; return false; }
    if (stbtt_FindGlyphIndex(&font_info, (int)codepoint) != 0) return true;
    absent_mark(codepoint);
    return false;
}

// 这两个查询问的是“系统字体”：主循环、设置页和书架都靠它们判断当前字体能否排这本书。
// 内嵌字体把游标借走时，这里必须仍然看 0 号槽。
// These two answer for the system face: the loop, settings and shelf ask whether the
// active face can set this book. While an embedded face owns the cursor, slot 0 is
// still the answer.
bool ttf_font_ready(void) {
    return s_slots[TTF_FONT_SLOT_SYSTEM].f_ready;
}

bool ttf_font_has_text(const char *text) {
    const ttf_slot_t* sys = &s_slots[TTF_FONT_SLOT_SYSTEM];
    if (!sys->f_ready || !text) return false;
    while (*text) {
        if (!stbtt_FindGlyphIndex(&sys->f_font_info, (int)decode_utf8(&text))) return false;
    }
    return true;
}

// 字重是用户级设置，对每一套驻留字体都成立；写在当前槽上会让内嵌字体漏掉。
// Weight is a user-level setting that holds for every resident face; writing it on the
// current slot alone would miss the embedded ones.
void ttf_set_weight(int wght) {
    int w = clamp_weight(wght);
    // 63 批：字重变了字形就变了，缺字结论也可能变（可变字体在细字重下仍缺同样码点，
    // 但代次必须如实反映「字体状态变了」）。未变则不动代次，避免无谓清位图。
    // Batch 63: a weight change alters the outlines, so the generation must reflect it.
    // Unchanged weight leaves the generation alone to avoid needless bitset clears.
    const bool changed = w != s_slots[TTF_FONT_SLOT_SYSTEM].f_weight;
    for (int i = 0; i < TTF_FONT_SLOTS; i++) {
        s_slots[i].f_weight = w;
    }
    if (changed) generation_bump();
}

// Coverage adjustment also works for static TTF/CFF faces and embedded font slots.
// No extra face or full-page buffer is loaded; the shared glyph cache remains bounded.
void ttf_set_stroke_adjust_fine(int steps) {
    if(steps < -32)steps=-32;
    if(steps > 32)steps=32;
    if(s_stroke_adjust==steps)return;
    s_stroke_adjust=steps;cache_clear_all();
}
int ttf_get_stroke_adjust_fine(void) {return s_stroke_adjust;}
void ttf_set_stroke_adjust(int level) {
    if(level < -2)level=-2;
    if(level > 2)level=2;
    ttf_set_stroke_adjust_fine(level*16);
}
int ttf_get_stroke_adjust(void) {return s_stroke_adjust/16;}

int ttf_get_weight(void) {
    return s_slots[TTF_FONT_SLOT_SYSTEM].f_weight;
}

int ttf_ascender(int size) {
    return ttf_ascender_px(size_to_px(size));
}

int ttf_ascender_px(int pixel_height) {
    if (!font_ready) return 0;
    pixel_height = clamp_px(pixel_height);
    return (int)lroundf(
        raw_ascent_units * stbtt_ScaleForPixelHeight(&font_info, (float)pixel_height)
    );
}

int ttf_em_height_px(int em_size) {
    if (!font_ready) return clamp_px(em_size);
    if (em_size < 1) em_size = 1;
    if (em_size > 120) em_size = 120;
    float scale = stbtt_ScaleForPixelHeight(&font_info, 1.f);
    float em = stbtt_ScaleForMappingEmToPixels(&font_info, (float)em_size);
    return scale > 0 && isfinite(em / scale) ? clamp_px((int)lroundf(em / scale)) : clamp_px(em_size);
}

void ttf_font_cache_clear(void) {
    cache_reset();
    packed_root = -1;
    packed_weight = -1;
    io_reset();
}

static void probe_open(int phase) {
    s_glyph_us = 0;
    int slot = (phase == TTF_PROBE_PHASE_PREP)
        ? TTF_PROBE_PHASE_PREP : TTF_PROBE_PHASE_RENDER;
    memset(&s_bench[slot], 0, sizeof(s_bench[slot]));
    s_phase_owner[slot] = xTaskGetCurrentTaskHandle();
    s_bold_now = false;
    bench_start_us[slot] = esp_timer_get_time();
}

void ttf_bench_begin(void) {
    probe_open(TTF_PROBE_PHASE_RENDER);
}

void ttf_bench_end(ttf_bench_stats_t* out) {
    int slot = probe_slot();
    if (slot < 0) slot = TTF_PROBE_PHASE_RENDER;
    s_phase_owner[slot] = NULL;
    ttf_bench_stats_t* b = &s_bench[slot];
    b->total_us = esp_timer_get_time() - bench_start_us[slot];
    b->cache_total_kb = (uint32_t)(s_cache_total / 1024);
    b->cache_limit_kb = (uint32_t)(TTF_CACHE_LIMIT / 1024);
#ifdef ESP_PLATFORM
    b->mem_internal_min_kb =
        (uint32_t)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024);
    b->mem_internal_free_kb =
        (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024);
    b->mem_psram_free_kb =
        (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024);
    b->mem_psram_largest_kb =
        (uint32_t)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024);
#endif
    if (out != NULL) *out = *b;
}

/* ---- 49 批：链路观测入口 ---------------------------------------------------- */
void ttf_probe_begin(int phase) {
    probe_open(phase);
}

bool ttf_probe_active(void) { return bench_on; }

void ttf_probe_note_bold(bool bold) { s_bold_now = bold; }

void ttf_probe_end(ttf_bench_stats_t* out) { ttf_bench_end(out); }

// 四段一行一条：rasterize / fio / fault / cache。窗口内没有取字也没有缓存动作时
// 整段静默，避免空闲帧刷日志。所有时间戳都在窗口闭合之后才打，UART 开销不进入测量。
// One line per section. Silent when the window touched neither glyphs nor cache, so
// idle frames do not spam. All printing happens after the window closes: UART cost
// never lands inside a measured interval.
void ttf_probe_log(const ttf_bench_stats_t* st, const char* tag) {
    if (st == NULL) return;
    const char* t = (tag != NULL) ? tag : "?";
    if (st->raster_calls > 0) {
        ESP_LOGI(TAG,
                 "rasterize=%lldus sd=%lldus ft=%lldus alloc=%lldus stroke=%lldus n=%u pts=%u (%s)",
                 (long long)st->raster_us, (long long)st->raster_sd_us,
                 (long long)st->raster_ft_us, (long long)st->raster_alloc_us,
                 (long long)st->raster_stroke_us, (unsigned)st->raster_calls,
                 (unsigned)st->raster_pts, t);
    }
    if (st->fio_calls > 0) {
        ESP_LOGI(TAG,
                 "fio: map=%lldus sd=%lldus calls=%u sd_calls=%u bytes=%u sdb=%u blk_hit=%u blk_miss=%u"
                 " src_map=%u src_blk=%u src_inner=%u (%s)",
                 (long long)st->fio_mem_us, (long long)st->fio_sd_us,
                 (unsigned)st->fio_calls, (unsigned)st->fio_sd_calls,
                 (unsigned)st->fio_bytes, (unsigned)st->fio_sd_bytes,
                 (unsigned)st->blk_hit, (unsigned)st->blk_miss,
                 (unsigned)st->fio_src_map, (unsigned)st->fio_src_blk,
                 (unsigned)st->fio_src_inner, t);
    }
    ESP_LOGI(TAG,
             "fault: face=%u arena=%u raster=%u; by=prep:%u/render:%u/bionic:%u (%s)",
             (unsigned)st->fault_gid0, (unsigned)st->fault_arena,
             (unsigned)st->fault_raster, (unsigned)st->raster_by_prep,
             (unsigned)st->raster_by_render, (unsigned)st->raster_by_bionic, t);
    ESP_LOGI(TAG,
             "cache: store=%u hit=%u evict=%u drop=%u occ=%uK/%uK (%s)",
             (unsigned)st->cache_store, (unsigned)st->hits,
             (unsigned)st->cache_evict, (unsigned)st->cache_drop,
             (unsigned)st->cache_total_kb, (unsigned)st->cache_limit_kb, t);
#ifdef ESP_PLATFORM
    ESP_LOGI(TAG, "mem: imin=%uK ifree=%uK pfree=%uK plarge=%uK (%s)",
             (unsigned)st->mem_internal_min_kb, (unsigned)st->mem_internal_free_kb,
             (unsigned)st->mem_psram_free_kb, (unsigned)st->mem_psram_largest_kb, t);
#endif
}

void ttf_probe_dump(const char* tag) {
    if (!bench_on) return;
    if (bench.raster_calls == 0 && bench.fio_calls == 0 && bench.cache_drop == 0
        && bench.cache_evict == 0) {
        int slot = probe_slot();
        // 57：纯命中帧不再整段静默——命中次数与耗时都是本帧实测，不借邻帧。
        if (bench.hit_calls > 0) {
            ttf_bench_stats_t st;
            ttf_probe_end(&st);
            ESP_LOGI(TAG, "glyph hit=%u hit_us=%lldus avg=%lldus (%s)",
                     (unsigned)st.hit_calls, (long long)st.hit_us,
                     (long long)(st.hit_us / (int64_t)st.hit_calls),
                     (tag != NULL) ? tag : "probe");
            return;
        }
        if (slot >= 0) s_phase_owner[slot] = NULL;
        return;
    }
    ttf_bench_stats_t st;
    ttf_probe_end(&st);
    ttf_probe_log(&st, tag);
}

static void abandon_font_source(void) {
    if (font_fd >= 0) {
        close(font_fd);
        font_fd = -1;
    }
    // 内嵌字体的字节由槽位自己分配，关槽时要连它一起还回去。
    // An embedded face owns heap bytes; closing the slot must hand them back too.
    if (font_mem_owned && font_mem != NULL) {
        heap_caps_free((void*)font_mem);
    }
    font_mem_owned = false;
    font_mem = NULL;
    font_mem_len = 0;
}

// 只清“当前槽”。对外入口 ttf_font_unload() 永远作用于 0 号槽，见文件后半的字体槽一节。
// Clears the current slot only. The public ttf_font_unload() always acts on slot 0; see
// the font-slot section further down.
static void unload_here(void) {
    s_sidecar_loaded = false;
    font_ready = false;
    cache_reset();
    io_unmap();
    io_reset();
    abandon_font_source();
    font_file_pos = UINT32_MAX;
    heap_caps_free(file_loca);
    file_loca = NULL;
    // 借来的字体字节属于槽的内存镜像，由 abandon_font_source 归还。
    // Borrowed face bytes belong to the slot's memory image and go back through
    // abandon_font_source.
    if (!font_data_borrowed) heap_caps_free(font_data);
    font_data = NULL;
    font_data_borrowed = false;
    cff_outline = false;
    reset_variation();
    packed_root = -1;
    packed_weight = -1;
    num_glyphs = 0;
    file_glyf_off = 0;
    file_glyf_len = 0;
    file_gvar_off = 0;
    file_gvar_len = 0;
    file_loca_len = 0;
    loca_long = false;
    raw_ascent_units = 0;
    memset(&font_info, 0, sizeof(font_info));
    memset(size_metrics, 0, sizeof(size_metrics));
    // 63 批：槽清空即换代——旧字体的缺字记录绝不留到新字体。
    // Batch 63: clearing a slot bumps the generation so no old miss record survives.
    generation_bump();
}

static esp_err_t load_opened_font(void) {
    font_file_pos = UINT32_MAX;
    io_ensure();
    io_reset();
    io_unmap();

    uint8_t header[12 + 32 * 16];
    if (!file_read_at(0, header, sizeof(header))) {
        abandon_font_source();
        return ESP_FAIL;
    }

    font_data = build_working_font(header, sizeof(header));
    if (font_data == NULL) {
        abandon_font_source();
        ESP_LOGE(TAG, "build working font failed");
        return ESP_ERR_NO_MEM;
    }

    // CFF 没有 glyf 表，长度为零，不必去映射。
    // A CFF face has no glyf table; its length is zero and there is nothing to map.
    if (file_glyf_len) {
        // 53 批：副文件的 glyf 只有 1.7 MB，值得映射，但不该在首屏前读——那正是
        // 50 批 draw=1145 ms 的翻版。先只分配，首屏 present 后再分片读。
        // The sidecar's glyf is only ~1.7 MB and worth mapping, but not before the first
        // screen. Allocate now, stream it in after present.
        try_map_table_ex(
            file_glyf_off, file_glyf_len, &glyf_ram, &glyf_ram_off, &glyf_ram_len, "glyf",
            s_sidecar_loaded
        );
    }

    load_variation(header, sizeof(header));
    if (gvar_ready && file_gvar_len > 0) {
        try_map_table(
            file_gvar_off, file_gvar_len,
            &gvar_ram, &gvar_ram_off, &gvar_ram_len, "gvar"
        );
    }

    if (!stbtt_InitFont(&font_info, font_data, 0)) {
        io_unmap();
        heap_caps_free(file_loca);
        heap_caps_free(font_data);
        file_loca = NULL;
        font_data = NULL;
        abandon_font_source();
        ESP_LOGE(TAG, "stbtt_InitFont failed");
        return ESP_ERR_INVALID_RESPONSE;
    }

    int raw_ascent = 0, raw_descent = 0, raw_gap = 0;
    stbtt_GetFontVMetrics(&font_info, &raw_ascent, &raw_descent, &raw_gap);
    raw_ascent_units = raw_ascent;
    const int pixel_heights[2] = { TTF_PIXEL_SMALL, TTF_PIXEL_LARGE };
    for (int i = 0; i < 2; i++) {
        size_metrics[i].scale = stbtt_ScaleForPixelHeight(&font_info, (float)pixel_heights[i]);
        size_metrics[i].ascent = (int)lroundf(raw_ascent * size_metrics[i].scale);
    }

    font_ready = true;
    // 63 批：新字体就位，代次再进一格；absent 位图在 unload_here 已清，这里保证
    // 「装载成功」本身可被日志观察到。
    // Batch 63: a new face is live, so the generation advances again; the absent bitset was
    // already cleared by unload_here, this makes "loaded" observable in the log on its own.
    generation_bump();
    ESP_LOGI(
        TAG, "%s %s, %d glyphs, glyf %u KB%s, gvar %u KB%s, working %u KB, blk %u x %u B",
        glyf_ready ? "mapped" : (glyf_ram_len > 0 ? "mapload-pending" : "stream"),
        font_path, num_glyphs,
        (unsigned)(file_glyf_len / 1024), glyf_ready ? " ram" : "",
        (unsigned)(file_gvar_len / 1024), gvar_ram != NULL ? " ram" : "",
        (unsigned)((file_loca_len + TTF_GLYF_ARENA) / 1024),
        (unsigned)(io_slots ? io_slots : TTF_IO_SLOTS), (unsigned)TTF_IO_BLOCK
    );
    return ESP_OK;
}

/* ---- 字体槽 / Font slots ---- */

// 槽 0 是系统字体，只由 ttf_font_open* 重载；1..N 装书籍内嵌字体，按需打开。
// Slot 0 is the system face, reloaded only through ttf_font_open*; slots 1..N hold
// embedded book faces opened on demand.

// 这里清的是槽结构本身，包括只在装载时赋初值的文件游标、packed 记忆和字重。
// This clears the slot struct itself, including the file cursor, the packed-glyph memo
// and the weight that only get their initial values at load time.
static void slot_init(ttf_slot_t* s) {
    memset(s, 0, sizeof(*s));
    s->f_fd = -1;
    s->f_file_pos = UINT32_MAX;
    s->f_packed_root = -1;
    s->f_packed_weight = -1;
    s->f_weight = TTF_WGHT_DEF;
    s->f_wght_min = TTF_WGHT_MIN;
    s->f_wght_def = TTF_WGHT_DEF;
    s->f_wght_max = TTF_WGHT_MAX;
}

static bool s_slots_ready;

static void slot_restore(int index) {
    s_cur_index = index;
    s_cur = &s_slots[index];
}

void ttf_font_slots_init(void) {
    if (s_slots_ready) return;
    for (int i = 0; i < TTF_FONT_SLOTS; i++) {
        slot_init(&s_slots[i]);
    }
    s_slots_ready = true;
    slot_restore(TTF_FONT_SLOT_SYSTEM);
}

// 借游标去指定槽干活；返回原槽号，调用方负责还原。
// Lend the cursor to one slot; returns the previous index for the caller to restore.
static int slot_lend(int slot) {
    int keep = s_cur_index;
    s_cur_index = slot;
    s_cur = &s_slots[slot];
    return keep;
}

int ttf_font_select(int slot) {
    ttf_font_slots_init();
    int keep = s_cur_index;
    if (slot >= 0 && slot < TTF_FONT_SLOTS) {
        s_cur_index = slot;
        s_cur = &s_slots[slot];
    }
    return keep;
}

int ttf_font_selected(void) {
    return s_cur_index;
}

bool ttf_font_slot_ready(int slot) {
    return slot >= 0 && slot < TTF_FONT_SLOTS && s_slots[slot].f_ready;
}

bool ttf_font_slot_has_text(int slot, const char* text) {
    if (slot < 0 || slot >= TTF_FONT_SLOTS || text == NULL) return false;
    const ttf_slot_t* s = &s_slots[slot];
    if (!s->f_ready) return false;
    while (*text) {
        if (!stbtt_FindGlyphIndex(&s->f_font_info, (int)decode_utf8(&text))) return false;
    }
    return true;
}

// 对外入口永远拆系统字体：主循环和存储卡页说的都是“把当前字体放掉”，
// 不能让游标停在内嵌槽上时误伤书籍字体。
// The public entry always drops the system face: the loop and the card page mean the
// active face, and must not hit a book face just because the cursor sits there.
void ttf_font_unload(void) {
    ttf_font_slots_init();
    int keep = slot_lend(TTF_FONT_SLOT_SYSTEM);
    unload_here();
    s_cur_index = keep;
    s_cur = &s_slots[keep];
}

// 把**所有**槽的字形位图和分块缓冲还给堆，字体本身保持装载。阅读页开书前调用：
// 系统字体的缓存是 PSRAM 里最容易腾的一块，而书内字体要的正是这块地方；字体不动，
// 用到时按需重新缓存。
// Hand every slot's glyph bitmaps and block buffers back to the heap while keeping the faces
// loaded. The reader calls this before opening a book: the system face's cache is the easiest
// PSRAM to reclaim, and embedded faces need exactly that room. Faces stay put and re-cache on
// demand.
size_t ttf_font_cache_clear_all(void) {
    ttf_font_slots_init();
    int keep = s_cur_index;
    size_t freed = 0;
    for (int i = 0; i < TTF_FONT_SLOTS; i++) {
        if (!s_slots[i].f_ready) continue;
        s_cur_index = i;
        s_cur = &s_slots[i];
        freed += cache_bytes;
        cache_reset();
        packed_root = -1;
        packed_weight = -1;
        io_reset();
    }
    s_cur_index = keep;
    s_cur = &s_slots[keep];
    return freed;
}

void ttf_font_close_embedded(void) {
    ttf_font_slots_init();
    int keep = s_cur_index;
    for (int i = TTF_FONT_SLOT_SYSTEM + 1; i < TTF_FONT_SLOTS; i++) {
        if (!s_slots[i].f_used) continue;
        s_cur_index = i;
        s_cur = &s_slots[i];
        unload_here();
        s_slots[i].f_used = false;
    }
    if (keep <= TTF_FONT_SLOT_SYSTEM || !s_slots[keep].f_used) {
        keep = TTF_FONT_SLOT_SYSTEM;
    }
    s_cur_index = keep;
    s_cur = &s_slots[keep];
}

int ttf_font_open_mem(uint8_t* data, size_t len, const char* label) {
    ttf_font_slots_init();
    if (data == NULL || len < 64) {
        if (data != NULL) heap_caps_free(data);
        return -1;
    }

    int slot = -1;
    for (int i = TTF_FONT_SLOT_SYSTEM + 1; i < TTF_FONT_SLOTS; i++) {
        if (!s_slots[i].f_used) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        heap_caps_free(data);
        return -1;
    }

    int keep = slot_lend(slot);
    unload_here();   // 槽里可能还留着上一本书的字形 / the slot may hold a previous book
    s_slots[slot].f_used = true;
    font_fd = -1;
    font_mem = data;
    font_mem_len = (uint32_t)len;
    font_mem_owned = true;
    if (label != NULL) {
        strlcpy(font_path, label, sizeof(font_path));
    }

    esp_err_t err = ensure_work() ? load_opened_font() : ESP_ERR_NO_MEM;
    if (err != ESP_OK) {
        // 顺带把 data 还掉，失败后调用方不必再管这块内存。
        // This also hands back data, so the caller owns nothing after a failure.
        unload_here();
        s_slots[slot].f_used = false;
        slot = -1;
    }
    s_cur_index = keep;
    s_cur = &s_slots[keep];
    return slot;
}

// 系统字体永远住在 0 号槽。这两个入口把游标借过去再还回来，免得设置页换系统字体
// 时踩掉正在用的内嵌槽。
// The system face always lives in slot 0. These entries lend the cursor and restore it,
// so reloading the system face never clobbers a live embedded slot.
static esp_err_t open_builtin_here(void) {
    unload_here();
    if (!ensure_work()) return ESP_ERR_NO_MEM;

    font_mem = builtin_ttf_start;
    font_mem_len = (uint32_t)(builtin_ttf_end - builtin_ttf_start);
    font_mem_owned = false;
    font_fd = -1;
    strlcpy(font_path, TTF_FONT_BUILTIN, sizeof(font_path));
    ESP_LOGI(TAG, "using builtin (%u KB)", (unsigned)(font_mem_len / 1024));
    return load_opened_font();
}

static esp_err_t open_path_here(const char* path) {
    if (ttf_font_path_is_builtin(path)) {
        return ttf_font_open_builtin();
    }

    char prev[TTF_FONT_PATH_MAX];
    strlcpy(prev, font_path, sizeof(prev));
    bool had = font_ready;
    bool prev_file = had && !ttf_font_path_is_builtin(prev);

    unload_here();
    if (!ensure_work()) return ESP_ERR_NO_MEM;

    font_fd = open_font_file(path);
    if (font_fd < 0) {
        ESP_LOGW(TAG, "TTF missing: %s", path);
        if (prev_file) {
            font_fd = try_open_path(prev);
            if (font_fd >= 0) return load_opened_font();
        }
        return ttf_font_open_builtin() == ESP_OK ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    }

    esp_err_t err = load_opened_font();
    if (err != ESP_OK) {
        if (prev_file && strcmp(prev, path) != 0) {
            unload_here();
            font_fd = try_open_path(prev);
            if (font_fd >= 0 && load_opened_font() == ESP_OK) return err;
        }
        return ttf_font_open_builtin() == ESP_OK ? err : ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t ttf_font_open_builtin(void) {
    ttf_font_slots_init();
    int keep = slot_lend(TTF_FONT_SLOT_SYSTEM);
    esp_err_t err = open_builtin_here();
    s_cur_index = keep;
    s_cur = &s_slots[keep];
    return err;
}

esp_err_t ttf_font_open(const char* path) {
    ttf_font_slots_init();
    int keep = slot_lend(TTF_FONT_SLOT_SYSTEM);
    esp_err_t err = open_path_here(path);
    s_cur_index = keep;
    s_cur = &s_slots[keep];
    return err;
}

esp_err_t ttf_font_init(void) {
    ttf_font_slots_init();
    if (ttf_font_ready()) return ESP_OK;
    const char* path = app_settings_font_path();
    if (ttf_font_path_is_builtin(path)) {
        return ttf_font_open_builtin();
    }
    esp_err_t err = ttf_font_open(path);
    if (err != ESP_OK && ttf_font_ready()) return ESP_OK;
    return err;
}

void ttf_measure_line(int size, const char* text, int* above, int* below) {
    ttf_measure_line_px(size_to_px(size), text, above, below);
}

void ttf_measure_line_px(
    int pixel_height, const char* text, int* above, int* below
) {
    int max_above = 0;
    int max_below = 0;
    if (font_ready && text != NULL) {
        pixel_height = clamp_px(pixel_height);
        warm_runs(pixel_height, text);
        const char* cursor = text;
        while (*cursor != '\0') {
            run_apply((size_t)(cursor - text));
            uint32_t cp = decode_utf8(&cursor);
            const glyph_entry_t* glyph = get_glyph(cp, pixel_height);
            if (glyph == NULL) continue;
            if (glyph->top > max_above) max_above = glyph->top;
            int under = (int)glyph->height - glyph->top;
            if (under > max_below) max_below = under;
        }
    }
    if (above != NULL) *above = max_above;
    if (below != NULL) *below = max_below;
}

int ttf_text_width_px(int pixel_height, const char* text) {
    if (!font_ready || text == NULL) return 0;
    return measure_width(clamp_px(pixel_height), text);
}

int ttf_text_left_bearing_px(int pixel_height, const char* text) {
    if (!font_ready || !text || !*text) return 0;
    pixel_height = clamp_px(pixel_height);
    const char *cursor = text;
    uint32_t cp = decode_utf8(&cursor);
    const glyph_entry_t *glyph = cache_lookup(cp, pixel_height);
    if (glyph) return glyph->left;
    // 63c D：首字若是回退字形，左 bearing 必须来自同一张 face，否则版心偏移与落墨对不上。
    // 63c D: if the first glyph comes from the fallback face, its left bearing must come
    // from that same face, or the text-box offset disagrees with the ink.
    const face_pick_t pick = face_pick(cp);
    int advance, lsb;
    stbtt_GetGlyphHMetrics(pick.face, pick.gid, &advance, &lsb);
    return (int)floorf(lsb * face_scale(pick.face, pixel_height));
}

// 线性抗锯齿的中间灰在这块屏上偏亮。覆盖率抬升曲线见 ui_gray_lut.h，与图片共用。
// Linear AA midtones read light on this panel; the coverage lift lives in ui_gray_lut.h and is shared with images.
static bool s_antialias = true;
void ttf_set_antialias(bool enabled) { s_antialias = enabled; }
bool ttf_get_antialias(void) { return s_antialias; }

/* ---- 绘制 / Draw ---- */
static uint8_t mix_ink(uint8_t alpha, uint8_t fg, uint8_t bg) {
    if (!s_antialias) return alpha >= 128 ? fg : bg;
    return (uint8_t)(bg + ui_gray_lut_map(alpha) * ((int)fg - (int)bg) / 255);
}

/* ---- 仿生阅读 / Bionic reading ----
 * 定版：英文词首固定 50%（前半截），只作用 A-Za-z0-9，CJK 直通。伪加粗采用「右移 1 px 重绘」
 * 的等价并集：每个像素只落墨一次，覆盖率取原位与右移一位的较大者，因此既不越出
 * 字身框，也不会让第二遍把第一遍的抗锯齿边缘冲淡。字符前进宽度完全没动——行宽、
 * 换行、字距不受影响，Flash 不新增字库。
 * Pinned 50% (leading half) on English words only. The faux bold is the union of the glyph and a
 * 1 px right-shifted copy, written once per pixel with the stronger coverage, so it
 * never widens the advance. No bold face and no extra flash. */
static bool s_bionic;
static int s_bionic_segments;

void ttf_draw_set_bionic(bool on) { s_bionic = on; }
void ttf_bionic_reset(void) { s_bionic_segments = 0; }
int ttf_bionic_segments(void) { return s_bionic_segments; }

static void blit_glyph(uint8_t* fb, const glyph_entry_t* glyph, int x, int y,
                       uint8_t fg, uint8_t bg, bool bold) {
    if (!glyph || !glyph->bitmap || glyph->width <= 0 || glyph->height <= 0) return;
    // 57：mix 只包像素循环，取字与推进在别处记账，三段互不重叠。
    const int64_t m0 = s_blit_probe ? esp_timer_get_time() : 0;
    if (!bold) {
        for (int gy = 0; gy < glyph->height; ++gy) {
            const int yy = y - glyph->top + gy;
            for (int gx = 0; gx < glyph->width; ++gx) {
                const uint8_t alpha = glyph->bitmap[gy * glyph->width + gx];
                if (alpha) epd_draw_pixel(x + glyph->left + gx, yy,
                                          mix_ink(alpha, fg, bg) << 4, fb);
            }
        }
        if (s_blit_probe) s_blit_mix_us += esp_timer_get_time() - m0;
        return;
    }
    const int w = glyph->width;
    for (int gy = 0; gy < glyph->height; ++gy) {
        const int yy = y - glyph->top + gy;
        const uint8_t* row = glyph->bitmap + gy * w;
        for (int gx = 0; gx <= w; ++gx) {
            uint8_t alpha = gx < w ? row[gx] : 0;
            if (gx > 0 && row[gx - 1] > alpha) alpha = row[gx - 1];
            if (alpha) epd_draw_pixel(x + glyph->left + gx, yy,
                                      mix_ink(alpha, fg, bg) << 4, fb);
        }
    }
    if (s_blit_probe) s_blit_mix_us += esp_timer_get_time() - m0;
}

/* 喂一个码点并返回是否处于加粗段；新词计入本页段数。*/
static bool bionic_bold(br_bold_state_t* st, uint32_t cp, const char* after) {
    if (!s_bionic) return false;
    bool fresh = false;
    const bool bold = br_bold_feed(st, cp, after, &fresh);
    if (fresh) ++s_bionic_segments;
    return bold;
}

void ttf_draw_text(
    uint8_t* framebuffer, int x, int y, int size, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
) {
    ttf_draw_text_px(framebuffer, x, y, size_to_px(size), text, align, fg, bg);
}

int ttf_draw_text_px(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
) {
    if (!font_ready || framebuffer == NULL || text == NULL) return x;
    BLIT_ROW_TICK();
    pixel_height = clamp_px(pixel_height);

    int cursor_x = x;
    br_bold_state_t bold_st = {0, 0};
    if (align & EPD_DRAW_ALIGN_CENTER) {
        cursor_x = x - measure_width(pixel_height, text) / 2;
    } else if (align & EPD_DRAW_ALIGN_RIGHT) {
        cursor_x = x - measure_width(pixel_height, text);
    }
    BLIT_ROW_ADD();

    ++s_draw_call_depth;
    s_warm_active = s_blit_probe;
    const int64_t w0 = s_blit_probe ? esp_timer_get_time() : 0;
    warm_runs(pixel_height, text);
    s_warm_active = false;
    if (s_blit_probe) s_blit_warm_us += esp_timer_get_time() - w0;
    /* 58b 修 1：把 t0 推到 warm 之后。58 漏了这一步，循环首次 ADD 把整个 warm 又收进
     * row，warm 在 row 里算了两次、gap 被推成 −205 ms。 */
    BLIT_ROW_SKIP();

    const char* cursor = text;
    uint32_t prev_cp = 0;
    ++s_text_draw_depth;
    while (*cursor != '\0') {
        run_apply((size_t)(cursor - text));
        uint32_t cp = decode_utf8(&cursor);
        if (prev_cp != 0) cursor_x += ttf_kern_px(pixel_height, prev_cp, cp);
        prev_cp = cp;
        /* 先喂状态机再看字形：缺字也不能让词边界错位。/ Feed the state machine
           before the glyph lookup so a missing glyph cannot shift word boundaries. */
        const bool bold = bionic_bold(&bold_st, cp, cursor);
        probe_note_bold(bold);
        BLIT_ROW_ADD();
        const glyph_entry_t* glyph = get_glyph(cp, pixel_height);
        BLIT_ROW_SKIP();
        if (glyph == NULL) { BLIT_ROW_ADD(); continue; }
        blit_glyph(framebuffer, glyph, cursor_x, y, fg, bg, bold);
        BLIT_ROW_SKIP();
        cursor_x += glyph->advance_x;
        BLIT_ROW_ADD();
    }
    --s_text_draw_depth;
    --s_draw_call_depth;
    return cursor_x;
}

bool ttf_text_mask_px(uint8_t *mask, unsigned width, unsigned height, int x,
                      int baseline, int pixel_height, const char *text) {
    if (!font_ready || !mask || !text || !width || !height ||
        width > 684u || height > 180u) return false;
    pixel_height = clamp_px(pixel_height);
    warm_runs(pixel_height, text);
    const char *cursor = text;
    uint32_t prev_cp = 0;
    while (*cursor) {
        const uint32_t cp = decode_utf8(&cursor);
        if (prev_cp != 0) x += ttf_kern_px(pixel_height, prev_cp, cp);
        prev_cp = cp;
        const glyph_entry_t *glyph = get_glyph(cp, pixel_height);
        if (!glyph) return false;
        for (int gy = 0; glyph->bitmap && gy < glyph->height; ++gy) {
            int yy = baseline - glyph->top + gy;
            if (yy < 0 || (unsigned)yy >= height) continue;
            for (int gx = 0; gx < glyph->width; ++gx) {
                int xx = x + glyph->left + gx;
                if (xx < 0 || (unsigned)xx >= width) continue;
                uint8_t alpha = ui_gray_lut_map(glyph->bitmap[gy * glyph->width + gx]);
                uint8_t *pixel = &mask[(size_t)yy * width + (unsigned)xx];
                if (alpha > *pixel) *pixel = alpha;
            }
        }
        x += glyph->advance_x;
    }
    return true;
}

int ttf_draw_text_px_spaced(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    int tracking_px, uint8_t fg, uint8_t bg
) {
    if (!tracking_px) {
        return ttf_draw_text_px(framebuffer, x, y, pixel_height, text, EPD_DRAW_ALIGN_LEFT, fg, bg);
    }
    if (!font_ready || framebuffer == NULL || text == NULL) return x;
    BLIT_ROW_TICK();
    pixel_height = clamp_px(pixel_height);
    int cursor_x = x;
    br_bold_state_t bold_st = {0, 0};
    const char* cursor = text;
    uint32_t prev_cp = 0;
    BLIT_ROW_ADD();
    ++s_draw_call_depth;
    s_warm_active = s_blit_probe;
    const int64_t w0 = s_blit_probe ? esp_timer_get_time() : 0;
    warm_runs(pixel_height, text);
    s_warm_active = false;
    if (s_blit_probe) s_blit_warm_us += esp_timer_get_time() - w0;
    /* 58b 修 1：把 t0 推到 warm 之后。58 漏了这一步，循环首次 ADD 把整个 warm 又收进
     * row，warm 在 row 里算了两次、gap 被推成 −205 ms。 */
    BLIT_ROW_SKIP();

    ++s_text_draw_depth;
    while (*cursor != '\0') {
        run_apply((size_t)(cursor - text));
        uint32_t cp = decode_utf8(&cursor);
        if (prev_cp != 0) cursor_x += ttf_kern_px(pixel_height, prev_cp, cp);
        prev_cp = cp;
        /* 先喂状态机再看字形：缺字也不能让词边界错位。/ Feed the state machine
           before the glyph lookup so a missing glyph cannot shift word boundaries. */
        const bool bold = bionic_bold(&bold_st, cp, cursor);
        probe_note_bold(bold);
        BLIT_ROW_ADD();
        const glyph_entry_t* glyph = get_glyph(cp, pixel_height);
        BLIT_ROW_SKIP();
        if (glyph == NULL) { BLIT_ROW_ADD(); continue; }
        blit_glyph(framebuffer, glyph, cursor_x, y, fg, bg, bold);
        BLIT_ROW_SKIP();
        cursor_x += glyph->advance_x;
        if (*cursor) cursor_x += tracking_px;
        BLIT_ROW_ADD();
    }
    --s_text_draw_depth;
    --s_draw_call_depth;
    return cursor_x;
}

// 竖排里要转 90° 的字符：拉丁字母数字、括号、横向的破折号与波浪号、弯引号与省略号。
// 汉字、假名与全角标点保持正立，位置由 vertical_corner_cp 另行安排。
// Characters that turn 90° in vertical setting: Latin letters and digits, brackets, horizontal
// dashes and tildes, curly quotes and the ellipsis. Ideographs, kana and fullwidth punctuation
// stay upright, with the latter repositioned by vertical_corner_cp.
static bool vertical_rotated_cp(uint32_t cp) {
    // 半角标点跟着拉丁文一起转，免得 "3.14" 里的点单独跳到字格角上。
    // Halfwidth punctuation turns with the Latin run so a dot inside "3.14" does not jump to the
    // cell corner on its own.
    if (cp < 0x80) return cp > 0x20 && cp != 0x7f;
    if ((cp >= 0x00c0 && cp <= 0x024f) || (cp >= 0x0370 && cp <= 0x04ff) ||
        (cp >= 0x1e00 && cp <= 0x1eff) || (cp >= 0x2000 && cp <= 0x206f)) return true;
    switch (cp) {
        case 0x3008: case 0x3009: case 0x300a: case 0x300b:
        case 0x300c: case 0x300d: case 0x300e: case 0x300f:
        case 0x3010: case 0x3011: case 0x3014: case 0x3015:
        case 0x3016: case 0x3017: case 0x3018: case 0x3019:
        case 0x301a: case 0x301b: case 0x301d: case 0x301e: case 0x301f:
        case 0xff08: case 0xff09: case 0xff3b: case 0xff3d: case 0xff5b: case 0xff5d:
        case 0xff5f: case 0xff60: case 0xff62: case 0xff63: case 0xff0d: case 0xff5e:
            return true;
        // 形如短横的符号：负号、长音符与半角长音符、小号破折号与连字符、两三个全身宽的破折号。
        // 它们在竖排里要立起来；留在横排方向的话，读者看到的是一道跟正文走向垂直的短线。
        // Dash-like marks: the minus sign, the prolonged sound marks, the small dash and hyphen forms
        // and the two/three-em dashes. They have to stand up in vertical setting; left horizontal they
        // read as a short stroke across the column.
        case 0x2212: case 0x2e3a: case 0x2e3b:
        case 0x30fc: case 0xff70:
        case 0xfe58: case 0xfe63:
            return true;
        default: return false;
    }
}

// 竖排下移到字格右上角的标点：句号、逗号、顿号、冒号、分号。
// Punctuation that moves to the top-right of its cell in vertical setting: the CJK period,
// comma, enumeration comma, colon and semicolon.
static bool vertical_corner_cp(uint32_t cp) {
    switch (cp) {
        case 0x3001: case 0x3002: case 0xff0c: case 0xff0e:
            return true;
        default: return false;
    }
}

// 字形画在字身框左半、竖排里要按墨迹居中的正立字符：数字与全角！？：；。
// 它们在横排里靠左，直接搬进竖排会贴着左边；这几个符号本身仍按竖排惯例保持正立。
// Upright characters whose ink sits in the left half of the em box and must be centered for
// vertical setting: digits and the fullwidth !?:;. They hug the left edge horizontally, so a
// straight copy looks off; the marks themselves still stand upright, as vertical setting wants.
static bool vertical_centered_cp(uint32_t cp) {
    if (cp >= '0' && cp <= '9') return true;
    return cp == 0xff01 || cp == 0xff1f || cp == 0xff1a || cp == 0xff1b;
}

// 数字串的竖排判定：1~3 位正立（各自按半角宽度上下排），4 位以上整串转 90°，
// 年号、长编号这样才读得顺。判定按串首算，串中间沿用同一个结果。
// How a digit run sets vertically: one to three stand upright, each taking its halfwidth advance,
// and four or more turn 90° as a run, which reads better for years and long numbers. The run is
// judged at its first digit and every following digit keeps that verdict.
static bool vertical_digit_run_rotates(const char* after_current) {
    int digits = 1;
    for (const char* p = after_current; *p >= '0' && *p <= '9'; ++p) ++digits;
    return digits >= 4;
}

// 弯引号没有竖排呈现形，直排书按惯例换成直角引号再取竖排形。
// Curly quotes have no vertical presentation form, so vertical books swap them for corner
// brackets and take that form instead.
static uint32_t vertical_substitute_cp(uint32_t cp) {
    switch (cp) {
        case 0x201c: return 0x300c; // “ -> 「
        case 0x201d: return 0x300d; // ” -> 」
        case 0x2018: return 0x300e; // ‘ -> 『
        case 0x2019: return 0x300f; // ’ -> 』
        default: return cp;
    }
}

// 字体自带的竖排呈现形（U+FE3x/FE4x）：直接用比把横排字形转 90° 更贴原版。
// Vertical presentation forms fonts ship (U+FE3x/FE4x); using them beats turning the horizontal
// glyph 90°.
static uint32_t vertical_form_cp(uint32_t cp) {
    switch (cp) {
        case 0x3008: return 0xfe3f; case 0x3009: return 0xfe40;
        case 0x300a: return 0xfe3d; case 0x300b: return 0xfe3e;
        case 0x300c: return 0xfe41; case 0x300d: return 0xfe42;
        case 0x300e: return 0xfe43; case 0x300f: return 0xfe44;
        case 0x3010: return 0xfe3b; case 0x3011: return 0xfe3c;
        case 0x3014: return 0xfe37; case 0x3015: return 0xfe38;
        case 0x3016: return 0xfe39; case 0x3017: return 0xfe3a;
        case 0xff08: return 0xfe35; case 0xff09: return 0xfe36;
        case 0xff3b: return 0xfe47; case 0xff3d: return 0xfe48;
        case 0xff5b: return 0xfe5b; case 0xff5d: return 0xfe5c;
        case 0xff5f: return 0xfe17; case 0xff60: return 0xfe18;
        default: return cp;
    }
}

// 竖排取形三级回退：竖排呈现形 -> 换过的横排字形转 90° -> 原字形转 90°。
// 字体缺哪一级就退到下一级，引号不会因为缺字形整段消失。
// Three-step fallback for a vertical glyph: the vertical form, then the substituted horizontal
// glyph turned 90°, then the original turned 90°. A face missing a level falls through instead of
// dropping the mark.
static const glyph_entry_t* vertical_glyph_for(uint32_t cp, int pixel_height, uint32_t* out_cp,
                                               bool* out_rotate) {
    uint32_t base = vertical_substitute_cp(cp);
    uint32_t form = vertical_form_cp(base);
    if (form != base) {
        const glyph_entry_t* glyph = get_glyph(form, pixel_height);
        if (glyph != NULL) { *out_cp = form; *out_rotate = false; return glyph; }
    }
    const glyph_entry_t* glyph = base != cp ? get_glyph(base, pixel_height) : NULL;
    if (glyph != NULL) { *out_cp = base; *out_rotate = vertical_rotated_cp(base); return glyph; }
    glyph = get_glyph(cp, pixel_height);
    if (glyph != NULL) { *out_cp = cp; *out_rotate = vertical_rotated_cp(cp); }
    return glyph;
}

// 正立落字形：pen_x 是字身框左边缘，baseline 是框内基线。
// Blit an upright glyph: pen_x is the em box's left edge and baseline its baseline inside it.
static void blit_upright(uint8_t* framebuffer, int pen_x, int baseline,
                         const glyph_entry_t* glyph, uint8_t fg, uint8_t bg) {
    if (glyph->bitmap == NULL) return;
    for (int gy = 0; gy < glyph->height; gy++) {
        int yy = baseline - glyph->top + gy;
        for (int gx = 0; gx < glyph->width; gx++) {
            uint8_t alpha = glyph->bitmap[gy * glyph->width + gx];
            if (alpha == 0) continue;
            epd_draw_pixel(pen_x + glyph->left + gx, yy, mix_ink(alpha, fg, bg) << 4, framebuffer);
        }
    }
}

// 旋转落字形：先在字身框里按横排基线落位，再把整个方框顺时针转 90°：(u, v) -> (px-1-v, u)。
// 字的顶端因此朝右，和 OpenType 竖排对拉丁文的默认旋转一致。
// Blit a rotated glyph: lay it on the horizontal baseline inside the em box, then turn the box
// 90° clockwise: (u, v) -> (px-1-v, u). Glyph tops face right, matching OpenType's default
// rotation for Latin in vertical layout.
static void blit_rotated(uint8_t* framebuffer, int x, int y, int cell, int pixel_height,
                         int baseline, const glyph_entry_t* glyph, uint8_t fg, uint8_t bg) {
    if (glyph->bitmap == NULL) return;
    for (int gy = 0; gy < glyph->height; gy++) {
        int v = baseline - glyph->top + gy;
        if (v < 0 || v >= pixel_height) continue;
        int rx = pixel_height - 1 - v;
        for (int gx = 0; gx < glyph->width; gx++) {
            uint8_t alpha = glyph->bitmap[gy * glyph->width + gx];
            if (alpha == 0) continue;
            int u = glyph->left + gx;
            if (u < 0 || u >= pixel_height) continue;
            epd_draw_pixel(x + rx, y + cell + u, mix_ink(alpha, fg, bg) << 4, framebuffer);
        }
    }
}

int ttf_draw_text_px_rotated(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    uint8_t fg, uint8_t bg
) {
    if (!font_ready || framebuffer == NULL || text == NULL) return 0;
    pixel_height = clamp_px(pixel_height);
    warm_runs(pixel_height, text);
    const int baseline = ttf_ascender_px(pixel_height);
    int cell = 0;
    const char* cursor = text;
    while (*cursor != '\0') {
        run_apply((size_t)(cursor - text));
        const glyph_entry_t* glyph = get_glyph(decode_utf8(&cursor), pixel_height);
        if (glyph == NULL) continue;
        blit_rotated(framebuffer, x, y, cell, pixel_height, baseline, glyph, fg, bg);
        cell += glyph->advance_x;
    }
    return cell;
}

int ttf_draw_text_px_vertical(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    int tracking_px, uint8_t fg, uint8_t bg
) {
    if (!font_ready || framebuffer == NULL || text == NULL) return 0;
    pixel_height = clamp_px(pixel_height);
    warm_runs(pixel_height, text);
    const int baseline = ttf_ascender_px(pixel_height);
    // 字身框取字体自己的全角步进，而不是请求的字号：这个字体在给定 px 下全角只走约 0.69 em，
    // 拿 px 当框会把半角数字往右推四分之一个字，题头编号就和汉字不在一条竖轴上。
    // The cell is the font's own fullwidth advance, not the requested pixel size: this face advances
    // about 0.69 em at a given px, so centring on px pushed halfwidth digits a quarter of a cell to
    // the right and a chapter number came off the ideographs' axis.
    const glyph_entry_t* fullwidth = get_glyph(0x4e00, pixel_height);
    const int cell_px = fullwidth != NULL && fullwidth->advance_x > 0 ? fullwidth->advance_x : pixel_height;
    int cell = 0;
    const char* cursor = text;
    uint32_t previous_cp = 0;
    bool digit_run_rotates = false;
    // 半角数字的整串居中量。每个数字各自按整个字身框居中、却只前进半格，两位就会整体右移
    // 四分之一个字，三位更多——题头的编号因此和汉字列错开。这里改成整串一起量、一起居中。
    // Centering offset for a run of halfwidth digits. Centering each digit across the whole em box
    // while advancing only half a cell walks a two-digit number a quarter of a cell to the right and a
    // three-digit one further, which leaves a chapter number out of line with its neighbours. The run
    // is measured and centered as a whole instead.
    int run_dx = 0;
    bool in_centered_run = false;
    while (*cursor != '\0') {
        run_apply((size_t)(cursor - text));
        uint32_t cp = decode_utf8(&cursor);
        uint32_t draw_cp = cp;
        bool rotate = false;
        const glyph_entry_t* glyph = vertical_glyph_for(cp, pixel_height, &draw_cp, &rotate);
        if (glyph == NULL) continue;
        if (cp >= '0' && cp <= '9') {
            if (!(previous_cp >= '0' && previous_cp <= '9'))
                digit_run_rotates = vertical_digit_run_rotates(cursor);
            rotate = digit_run_rotates;
        }
        previous_cp = cp;
        const bool centered = !rotate && vertical_centered_cp(draw_cp) && glyph->width > 0;
        if (centered && !in_centered_run) {
            // 量这一串的墨迹范围：竖排里每个字都落在同一个 x 上，前进只在 y 方向，所以横向范围
            // 就是各字身框的并集——把前进量算进去会把框量歪，整串随之偏移。
            // Measure this run's ink box: in a vertical column every glyph shares one x and the advance
            // only moves down the column, so the horizontal extent is the union of the glyph boxes.
            // Counting the advance in would mis-measure the box and shift the whole run.
            in_centered_run = true;
            int ink_left = glyph->left;
            int ink_right = glyph->left + glyph->width;
            const char* scan = cursor;
            while (*scan != '\0') {
                uint32_t next_cp = decode_utf8(&scan);
                const glyph_entry_t* next = get_glyph(next_cp, pixel_height);
                if (next == NULL || next->width <= 0 || !vertical_centered_cp(next_cp)) break;
                if (next->left < ink_left) ink_left = next->left;
                if (next->left + next->width > ink_right) ink_right = next->left + next->width;
            }
            run_dx = (cell_px - (ink_right - ink_left)) / 2 - ink_left;
        } else if (!centered) in_centered_run = false;
        if (cp != ' ' && cp != '\t') {
            if (rotate) {
                blit_rotated(framebuffer, x, y, cell, pixel_height, baseline, glyph, fg, bg);
            } else {
                // 全角句读抬到字格右上角；半角字形（数字、西文标点）按整串在字身框里水平居中，
                // 否则整串会贴着左边，看起来和汉字错开半格。
                // Fullwidth stops lift into the cell's top-right corner; halfwidth glyphs (digits,
                // Western punctuation) center across the em box as a whole run, otherwise a run hugs
                // the left edge and looks half a cell off against the ideographs.
                int dx = 0, dy = 0;
                if (vertical_corner_cp(cp)) { dx = cell_px / 2; dy = -cell_px / 2; }
                else if (centered) dx = run_dx;
                blit_upright(framebuffer, x + dx, y + cell + baseline + dy, glyph, fg, bg);
            }
        }
        cell += glyph->advance_x;
        if (*cursor != '\0') cell += tracking_px;
    }
    return cell;
}

// 汉字间隙判据已收进 ttf_font.h（ttf_cjk_gap_point），绘制/命中/门 1 共用一份。
// The CJK gap predicate now lives in ttf_font.h and is shared by draw, hit-test and gate 1.

// 竖排列高：与 ttf_draw_text_px_vertical 的推进一致，不落墨，供排版预留位置。
// Vertical column height: the same advance ttf_draw_text_px_vertical produces, without inking,
// so a caller can reserve room for it.
int ttf_vertical_text_height_px(int pixel_height, const char* text, int tracking_px) {
    if (text == NULL) return 0;
    pixel_height = clamp_px(pixel_height);
    int total = 0;
    const char* cursor = text;
    while (*cursor != '\0') {
        const glyph_entry_t* glyph = get_glyph(decode_utf8(&cursor), pixel_height);
        if (glyph == NULL) continue;
        total += glyph->advance_x;
        if (*cursor != '\0') total += tracking_px;
    }
    return total;
}

int ttf_draw_text_px_fitted(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    int tracking_px, int target_width, uint8_t fg, uint8_t bg
) {
    if (!font_ready || !framebuffer || !text || !*text) return x;
    BLIT_ROW_TICK();
    pixel_height = clamp_px(pixel_height);
    // 经典态：不做两端对齐，直接按自然宽逐字画（ragged right）。这是「关掉 = 回到
    // [122]」在绘制侧的唯一落点——留在这里而不是在调用方，才不会漏掉别的调用点。
    // Classic mode: ragged right, no gap distribution, straight through the spaced path.
    if (!app_typography_enhanced())
        return ttf_draw_text_px_spaced(framebuffer, x, y, pixel_height, text, tracking_px, fg, bg);

    // 分配计划来自 ttf_font.h 的**唯一一份**实现：绘制、点词命中、宿主门三处共用。
    // natural 含 tracking——少这一项，用户一开字距预算就系统性错算。
    // The plan lives once in ttf_font.h and is shared by drawing, hit-testing and the host
    // gate. `natural` includes tracking; omitting it makes a non-zero setting misfit.
    int glyphs = 0;
    for (const char *p = text; *p;) { (void)ttf_plan_cp(&p); ++glyphs; }
    const int natural = measure_width(pixel_height, text) + tracking_px * (glyphs - 1);
    ttf_justify_t plan;
    ttf_justify_plan(text, natural, target_width, pixel_height, &plan);
    if (!plan.fitted) {
        return ttf_draw_text_px_spaced(framebuffer, x, y, pixel_height, text, tracking_px, fg, bg);
    }

    int adjusted = 0, cursor_x = x;
    br_bold_state_t bold_st = {0, 0};
    const char *cursor = text;
    uint32_t prev_cp = 0;
    BLIT_ROW_ADD();
    ++s_draw_call_depth;
    s_warm_active = s_blit_probe;
    const int64_t w0 = s_blit_probe ? esp_timer_get_time() : 0;
    warm_runs(pixel_height, text);
    s_warm_active = false;
    if (s_blit_probe) s_blit_warm_us += esp_timer_get_time() - w0;
    /* 58b 修 1：把 t0 推到 warm 之后。58 漏了这一步，循环首次 ADD 把整个 warm 又收进
     * row，warm 在 row 里算了两次、gap 被推成 −205 ms。 */
    BLIT_ROW_SKIP();

    ++s_text_draw_depth;
    while (*cursor) {
        run_apply((size_t)(cursor - text));
        uint32_t cp = decode_utf8(&cursor);
        if (prev_cp != 0) cursor_x += ttf_kern_px(pixel_height, prev_cp, cp);
        prev_cp = cp;
        const bool bold = bionic_bold(&bold_st, cp, cursor);
        probe_note_bold(bold);
        BLIT_ROW_ADD();
        const glyph_entry_t* glyph = get_glyph(cp, pixel_height);
        BLIT_ROW_SKIP();
        if (glyph) blit_glyph(framebuffer, glyph, cursor_x, y, fg, bg, bold);
        if (glyph) cursor_x += glyph->advance_x;
        BLIT_ROW_SKIP();
        if (*cursor) {
            const char* peek = cursor;
            uint32_t next = decode_utf8(&peek);
            cursor_x += tracking_px;
            // 与计划同一个间隙判据：西文只在词间空格上摊，汉字在汉字相邻处摊；
            // 压缩时每个间隙都参与（字距压缩本来就是逐字收紧）。
            // Same gap predicate as the plan: word spaces for Latin, CJK adjacency for
            // CJK; compression touches every gap.
            if (plan.compress || ttf_justify_gap(cp, next)) {
                int step = plan.step;
                if (plan.remainder > 0 && adjusted < plan.remainder) ++step;
                if (plan.remainder < 0 && adjusted < -plan.remainder) --step;
                cursor_x += step;
                ++adjusted;
            }
        }
        BLIT_ROW_ADD();
    }
    --s_text_draw_depth;
    --s_draw_call_depth;
    return cursor_x;
}

void ttf_draw_text_px_bw(
    uint8_t* framebuffer, int x, int y, int pixel_height, const char* text,
    enum EpdFontFlags align, uint8_t fg, uint8_t bg
) {
    if (!font_ready || framebuffer == NULL || text == NULL) return;
    pixel_height = clamp_px(pixel_height);
    warm_runs(pixel_height, text);

    int cursor_x = x;
    if (align & EPD_DRAW_ALIGN_CENTER) {
        cursor_x = x - measure_width(pixel_height, text) / 2;
    } else if (align & EPD_DRAW_ALIGN_RIGHT) {
        cursor_x = x - measure_width(pixel_height, text);
    }

    const char* cursor = text;
    uint32_t prev_cp = 0;
    while (*cursor != '\0') {
        run_apply((size_t)(cursor - text));
        uint32_t cp = decode_utf8(&cursor);
        if (prev_cp != 0) cursor_x += ttf_kern_px(pixel_height, prev_cp, cp);
        prev_cp = cp;
        const glyph_entry_t* glyph = get_glyph(cp, pixel_height);
        if (glyph == NULL) continue;

        if (glyph->bitmap != NULL) {
            for (int gy = 0; gy < glyph->height; gy++) {
                int yy = y - glyph->top + gy;
                for (int gx = 0; gx < glyph->width; gx++) {
                    uint8_t alpha = glyph->bitmap[gy * glyph->width + gx];
                    uint8_t ink = alpha >= 128 ? fg : bg;
                    if (ink == bg) continue;
                    epd_draw_pixel(cursor_x + glyph->left + gx, yy, ink << 4, framebuffer);
                }
            }
        }
        cursor_x += glyph->advance_x;
    }
}
