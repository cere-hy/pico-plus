/* SPDX-License-Identifier: Apache-2.0 */
#include "book_cover.h"
#include "book_cover_auto.h"
#include "book_epub.h"
#include "book_title.h"
#include "book_cover_thumb.h"
#include "jpeg_gray_encode.h"
#include "sidecar.h"
#include <errno.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "jpeg_decoder.h"
#include "JPEGDEC.h"
#include "png.h"
#if defined(ESP_PLATFORM) && CONFIG_JD_USE_ROM
#include "rom/tjpgd.h"
typedef unsigned int stream_jpeg_result_t;
typedef unsigned int stream_jpeg_size_t;
#else
#include "tjpgd.h"
typedef int stream_jpeg_result_t;
typedef size_t stream_jpeg_size_t;
#endif
#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#endif
static void decode_yield(unsigned at) {
#ifdef ESP_PLATFORM
    if ((at & 63u) == 0) vTaskDelay(1);
#else
    (void)at;
#endif
}

static const char* COVER_TAG = "cover";
/* 55 批：封面/插图解码的失败现场要带书名。解码器内部拿不到书名，由打开图书的一侧
 * 在解码前挂上；只用于日志，不参与解码决策。
 * 55: the cover/inline decode failure scene must carry the book title. The decoder
 * cannot see it, so the opening side arms it before decoding; log-only, never used
 * for a decode decision. */
static char s_diag_book[96];
void book_cover_diag_book(const char *book) {
    if (!book) { s_diag_book[0] = 0; return; }
    size_t n = strlen(book);
    if (n >= sizeof(s_diag_book)) n = sizeof(s_diag_book) - 1;
    memcpy(s_diag_book, book, n);
    s_diag_book[n] = 0;
}

/* 60 A：插图解码分段累计器。s_img_probe 只由插图路径 begin() 打开，封面路径恒 false。
 * 解码器内部把「解码到 RGB」累加进 s_f2、「转灰/缩放」累加进 s_f3；app_book.c 负责
 * f1(load)、读走 f2/f3 打点、以及总账 img: dec，三段各自有出处、能对账。 */
static bool s_img_probe;
static int64_t s_f2_us, s_f3_us;
void book_cover_img_probe_begin(void) { s_img_probe = true; s_f2_us = s_f3_us = 0; }
void book_cover_img_probe_read(int64_t *f2, int64_t *f3) {
    if (f2) *f2 = s_f2_us;
    if (f3) *f3 = s_f3_us;
    s_img_probe = false;
}
#define IMG_F2_ADD(us) do { if (s_img_probe) s_f2_us += (us); } while (0)
#define IMG_F3_ADD(us) do { if (s_img_probe) s_f3_us += (us); } while (0)

static void *cover_alloc(size_t n) {
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}
static uint8_t luminance(uint8_t r, uint8_t g, uint8_t b) {
    return (uint8_t)(((unsigned)r * 77 + (unsigned)g * 150 + (unsigned)b * 29) >> 8);
}

// 目标下标映射回源窗口坐标：中心对齐，Q8 定点，整数部分进 *out_at、小数部分 0..255 进
// *out_frac。原来每个目标像素直接取一个源像素，缩放后细节整块丢掉；中心对齐保证裁出来的
// 窗口正落在目标上，不会差半个像素。
// Map a destination index back to source-window coordinates: centre-aligned, Q8 fixed point, the
// integer part into *out_at and the 0..255 fraction into *out_frac. Sampling a single source pixel
// per destination pixel dropped detail wholesale once scaled down; centre-aligning keeps the crop
// window landing on the destination instead of half a pixel off.
static void scale_axis(unsigned at, unsigned dst_n, unsigned src_n, int *out_at, int *out_frac) {
    if (dst_n < 2 || src_n < 2) { *out_at = 0; *out_frac = 0; return; }
    // 源坐标 = ((2·at + 1)·src_n − dst_n) / (2·dst_n)。/ Source = ((2*at + 1)*src_n - dst_n) / (2*dst_n).
    int64_t q = (((2 * (int64_t)at + 1) * src_n - (int64_t)dst_n) * 256) / (2 * (int64_t)dst_n);
    if (q < 0) q = 0;
    const int64_t last = (int64_t)src_n - 1;
    if ((q >> 8) > last) q = last << 8;
    *out_at = (int)(q >> 8);
    *out_frac = (int)(q & 0xFF);
}

typedef struct { uint16_t at; uint8_t frac; } scale_step_t;

// 一根轴的映射表，放在 PSRAM：同一根轴上每个像素的权重都一样，算一次就够。
// One axis's map, kept in PSRAM: the weights repeat along an axis, so they are computed once.
static scale_step_t *scale_map(unsigned dst_n, unsigned src_n) {
    scale_step_t *map = cover_alloc(sizeof(scale_step_t) * (dst_n ? dst_n : 1));
    if (!map) return NULL;
    for (unsigned i = 0; i < dst_n; ++i) {
        int at = 0, frac = 0;
        scale_axis(i, dst_n, src_n, &at, &frac);
        map[i].at = (uint16_t)at;
        map[i].frac = (uint8_t)frac;
    }
    return map;
}

// 取相邻的下一个源下标，到边界就停住，相当于把边缘像素拉出去用。
// The next source index, clamped at the edge so the border pixel is stretched outwards.
static inline int scale_next(int at, unsigned src_n) {
    return (unsigned)(at + 1) < src_n ? at + 1 : at;
}

// 四点双线性：a b 在上、c d 在下，fx 与 fy 是 0..255 的权重。
// Four-point bilinear: a b on top, c d below, fx and fy are 0..255 weights.
static inline uint8_t bilinear4(int a, int b, int c, int d, int fx, int fy) {
    const int top = a + (((b - a) * fx + 128) >> 8);
    const int bot = c + (((d - c) * fx + 128) >> 8);
    return (uint8_t)(top + (((bot - top) * fy + 128) >> 8));
}

// RGB565 一个像素的亮度，双线性要连着取几个点所以单列。
// Luminance of one RGB565 pixel; separate because bilinear reads several per output pixel.
static inline int rgb565_gray(const uint8_t *row, unsigned at) {
    const uint8_t *p = row + (size_t)at * 2;
    const uint16_t color = (uint16_t)p[0] | (uint16_t)p[1] << 8;
    const uint8_t r = (uint8_t)((color >> 11) & 31);
    const uint8_t g = (uint8_t)((color >> 5) & 63);
    const uint8_t b = (uint8_t)(color & 31);
    return luminance((uint8_t)((r << 3) | (r >> 2)), (uint8_t)((g << 2) | (g >> 4)),
                     (uint8_t)((b << 3) | (b >> 2)));
}

book_crop_t book_cover_crop(unsigned src_width, unsigned src_height,
                            unsigned dst_width, unsigned dst_height) {
    book_crop_t crop = {0, 0, src_width, src_height};
    if (!src_width || !src_height || !dst_width || !dst_height) return crop;
    // 比较 dst_w/src_w 与 dst_h/src_h，用交叉相乘避免浮点。
    // Compare dst_w/src_w against dst_h/src_h by cross-multiplying, avoiding floating point.
    if ((uint64_t)dst_width * src_height >= (uint64_t)dst_height * src_width) {
        // 宽边受限：占满整宽，上下居中裁。/ Width-bound: keep the full width, crop top and bottom.
        unsigned height = (unsigned)((uint64_t)dst_height * src_width / dst_width);
        if (height < 1) height = 1;
        if (height > src_height) height = src_height;
        crop.height = height;
        crop.y = (src_height - height) / 2;
    } else {
        // 高边受限：占满整高，左右居中裁。/ Height-bound: keep the full height, crop left and right.
        unsigned width = (unsigned)((uint64_t)dst_width * src_height / dst_height);
        if (width < 1) width = 1;
        if (width > src_width) width = src_width;
        crop.width = width;
        crop.x = (src_width - width) / 2;
    }
    return crop;
}

/* ---- JPEG 帧头 / JPEG frame header ---- */

// 读 SOF 标记与帧尺寸，只走标记段、不解码。
// 0xC0 是基线，0xC2 是渐进式；ROM TJpgDec 只解基线，所以渐进式要交给 JPEGDEC。
// Walk the marker segments and read the SOF marker plus the frame size. 0xC0 is baseline and
// 0xC2 is progressive; the ROM TJpgDec decodes baseline only, so progressive frames go to
// JPEGDEC.


/* ---- 渐进式 JPEG / Progressive JPEG ---- */

// EIGHT_BIT_GRAYSCALE 下 pPixels 每像素一个字节。JPEGDEC 按 MCU 块回调：块内 stride 是
// iWidth，只有 iWidthUsed 列有效，坐标落在 JPEGDEC 缩放后的空间里。
// Under EIGHT_BIT_GRAYSCALE pPixels holds one byte per pixel. JPEGDEC calls back per MCU
// block: the stride inside a block is iWidth, only iWidthUsed columns are valid, and the
// coordinates live in JPEGDEC's reduced space.
typedef struct {
    uint8_t *plane;
    unsigned stride, height;
} jpegdec_plane_t;

static int jpegdec_collect(JPEGDRAW *draw) {
    jpegdec_plane_t *plane = draw->pUser;
    if (!plane || !plane->plane || draw->iBpp != 8 || !draw->pPixels || draw->iWidth < 1) return 0;
    const uint8_t *src = (const uint8_t *)draw->pPixels;
    const int columns = draw->iWidthUsed < draw->iWidth ? draw->iWidthUsed : draw->iWidth;
    for (int row = 0; row < draw->iHeight; ++row) {
        size_t y = (size_t)draw->y + row;
        if (draw->y + row < 0 || y >= plane->height) break;
        for (int column = 0; column < columns; ++column) {
            if (draw->x + column < 0) continue;
            size_t x = (size_t)draw->x + column;
            if (x >= plane->stride) continue;
            plane->plane[y * plane->stride + x] = src[(size_t)row * draw->iWidth + column];
        }
    }
    return 1;
}

// ESP-IDF 下 JPEGDEC 只提供 C++ 类，组件里有一层 extern "C" 包装。
// Under ESP-IDF JPEGDEC only offers the C++ class; the component wraps it with C linkage.
extern int jpegdec_gray_progressive(const uint8_t *data, int size, JPEG_DRAW_CALLBACK *draw,
                                    void *user, int *drawn_width, int *drawn_height);

// 渐进式只取 DC 扫描，JPEGDEC 因此固定输出 1/8 分辨率；平面尺寸由帧头算出，
// 与小平面一起缩到目标尺寸。对封面（176×240）来说已经足够，也避开了整幅系数数组。
// Progressive decoding reads the DC scan only, so JPEGDEC always emits 1/8 resolution. The plane
// size comes from the frame header and is resampled to the requested size: plenty for a 176x240
// cover, and it never holds the full coefficient array.
static bool jpegdec_gray(const uint8_t *data, size_t size, unsigned frame_width,
                         unsigned frame_height, unsigned out_width, unsigned out_height,
                         uint8_t *out) {
    if (!data || size < 4 || size > INT32_MAX || !frame_width || !frame_height) return false;
    jpegdec_plane_t plane = {
        .stride = (frame_width + 7) / 8,
        .height = (frame_height + 7) / 8,
    };
    if (plane.stride > 4096 || plane.height > 4096) return false;
    plane.plane = cover_alloc((size_t)plane.stride * plane.height);
    if (!plane.plane) return false;
    memset(plane.plane, 0xFF, (size_t)plane.stride * plane.height);
    const bool decoded = jpegdec_gray_progressive(data, (int)size, jpegdec_collect, &plane,
                                                 NULL, NULL) != 0;
    bool ok = false;
    if (decoded) {
        // 1/8 小平面同样按长边铺满 + 居中裁剪映射到目标。
        // The 1/8 plane maps to the target the same way: fill the longer side, centre-crop.
        const book_crop_t crop = book_cover_crop(plane.stride, plane.height, out_width, out_height);
        scale_step_t *xmap = scale_map(out_width, crop.width);
        scale_step_t *ymap = scale_map(out_height, crop.height);
        if (xmap && ymap) {
            for (unsigned y = 0; y < out_height; ++y) {
                const int sy = ymap[y].at, fy = ymap[y].frac;
                const int sy1 = scale_next(sy, crop.height);
                const uint8_t *r0 = plane.plane + (size_t)(crop.y + (unsigned)sy) * plane.stride;
                const uint8_t *r1 = plane.plane + (size_t)(crop.y + (unsigned)sy1) * plane.stride;
                for (unsigned x = 0; x < out_width; ++x) {
                    const int sx = xmap[x].at, fx = xmap[x].frac;
                    const int sx1 = scale_next(sx, crop.width);
                    out[y * out_width + x] = bilinear4(
                        r0[crop.x + (unsigned)sx], r0[crop.x + (unsigned)sx1],
                        r1[crop.x + (unsigned)sx], r1[crop.x + (unsigned)sx1], fx, fy);
                }
                decode_yield(y);
            }
            ok = true;
        }
        free(xmap);
        free(ymap);
    }
    free(plane.plane);
    return ok;
}

static bool jpeg_gray(const uint8_t *data, size_t size, unsigned out_width,
                      unsigned out_height, uint8_t *out, unsigned max_out_bytes) {    // 失败现场必须留全（gen26 真机观察项「JPEG 单图降级」销项）：字节数、SOF 类型、
    // 帧尺寸、走的哪条库、目标尺寸。SOF=0xC2（progressive）走 JPEGDEC 软解，
    // 其余走 esp_jpeg 硬解循环——两条路径的失败原因完全不同，日志必须能区分。
    // A failure must leave its full scene (closing the gen26 device observation
    // "a lone JPEG degrades"): byte count, SOF type, frame size, which library
    // ran, and the target size. SOF=0xC2 (progressive) takes the JPEGDEC software
    // path, everything else the esp_jpeg hardware loop - the two fail for entirely
    // different reasons, so the log has to tell them apart.
    if (size > UINT32_MAX) {
        ESP_LOGW(COVER_TAG, "jpeg: %u bytes over the u32 API cap", (unsigned)size);
        return false;
    }
    uint8_t sof = 0;
    unsigned frame_width = 0, frame_height = 0;
    if (book_jpeg_frame(data, size, &sof, &frame_width, &frame_height) && sof == 0xC2) {
        const int64_t sw_t0 = esp_timer_get_time();
        if (!jpegdec_gray(data, size, frame_width, frame_height, out_width, out_height, out)) {
            IMG_F2_ADD(esp_timer_get_time() - sw_t0);  /* 软解成功/失败都记账 */
            ESP_LOGW(COVER_TAG, "jpeg: JPEGDEC software path failed (%u bytes, sof=0x%02x, "
                     "frame %ux%u, out %ux%u)", (unsigned)size, sof, frame_width, frame_height,
                     out_width, out_height);
            return false;
        }
        IMG_F2_ADD(esp_timer_get_time() - sw_t0);
        return true;
    }
    esp_jpeg_image_cfg_t cfg = { .indata = (uint8_t *)data, .indata_size = (uint32_t)size,
                                 .out_format = JPEG_IMAGE_FORMAT_RGB565 };
    esp_jpeg_image_output_t info = {0};
    const int64_t jpeg_t0 = esp_timer_get_time();
    const size_t plarge0 = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    // S25：预算可由调用方收紧（0 = 内置规则）。26.9.24 真机 t=190 s 实证单次
    // esp_jpeg_decode 逼近 6 MB 预算时占住 CPU0 超 5 s 触发 task_wdt——该调用是
    // 单个库函数，内部无法让出，唯一能压它的是输出预算（耗时 ∝ 输出字节）。
    // S25: the caller may tighten the budget (0 = built-in rule). The 26.9.24
    // field log (t=190 s) showed a single esp_jpeg_decode near the 6 MB budget
    // hogging CPU0 past 5 s into a task_wdt trigger - that call is one opaque
    // library function that cannot yield inside, so the output budget (decode
    // time ∝ output bytes) is the only lever that shrinks it.
    size_t limit = max_out_bytes ? (size_t)max_out_bytes
        : (out_width <= BOOK_COVER_W && out_height <= BOOK_COVER_H
        ? 3u * 1024u * 1024u : 6u * 1024u * 1024u);
    bool decoded = false;
    for (int scale = JPEG_IMAGE_SCALE_0; scale <= JPEG_IMAGE_SCALE_1_8; ++scale) {
        cfg.out_scale = scale;
        if (esp_jpeg_get_image_info(&cfg, &info) != ESP_OK) {
            ESP_LOGW(COVER_TAG, "jpeg: esp_jpeg info probe failed (%u bytes, scale=%d, sof=0x%02x)",
                     (unsigned)size, (int)scale, sof);
            return false;
        }
        if (!info.width || !info.height || !info.output_len || info.output_len > limit) continue;
        uint8_t *pixels = cover_alloc(info.output_len);
        if (!pixels) continue;
        cfg.outbuf = pixels;
        cfg.outbuf_size = info.output_len;
        // 55 批：库内 `Error in preparing JPEG image! 8` 一失败就刷 4 行，且不带书名/
        // 尺寸。这里把库日志压掉，失败由下方一条可读日志统一交代（书名 + 尺寸 +
        // 解码耗时 + PSRAM 大块前后值），解码逻辑一个字不动。
        // 55: the library floods four `Error in preparing JPEG image! 8` lines with no
        // book or size. Mute it here; the single readable line below carries book,
        // dimensions, decode time and the PSRAM largest block before/after. Decode
        // logic itself is untouched.
        esp_log_level_t jpeg_level = esp_log_level_get("JPEG");
        esp_log_level_set("JPEG", ESP_LOG_NONE);
        const int64_t dec_t0 = esp_timer_get_time();
        const esp_err_t dec_rc = esp_jpeg_decode(&cfg, &info);
        IMG_F2_ADD(esp_timer_get_time() - dec_t0);
        esp_log_level_set("JPEG", jpeg_level);
        if (dec_rc == ESP_OK) {
            const int64_t gray_t0 = esp_timer_get_time();
            // 长边铺满再居中裁剪，长宽比不同也不拉伸。
            // Fill by the longer side and centre-crop, so a different aspect ratio is not stretched.
            const book_crop_t crop = book_cover_crop(info.width, info.height, out_width, out_height);
            scale_step_t *xmap = scale_map(out_width, crop.width);
            scale_step_t *ymap = scale_map(out_height, crop.height);
            if (xmap && ymap) {
                for (unsigned y = 0; y < out_height; ++y) {
                    const int sy = ymap[y].at, fy = ymap[y].frac;
                    const int sy1 = scale_next(sy, crop.height);
                    const uint8_t *r0 = pixels + (size_t)(crop.y + (unsigned)sy) * info.width * 2;
                    const uint8_t *r1 = pixels + (size_t)(crop.y + (unsigned)sy1) * info.width * 2;
                    for (unsigned x = 0; x < out_width; ++x) {
                        const int sx = xmap[x].at, fx = xmap[x].frac;
                        const int sx1 = scale_next(sx, crop.width);
                        out[y * out_width + x] = bilinear4(
                            rgb565_gray(r0, crop.x + (unsigned)sx), rgb565_gray(r0, crop.x + (unsigned)sx1),
                            rgb565_gray(r1, crop.x + (unsigned)sx), rgb565_gray(r1, crop.x + (unsigned)sx1),
                            fx, fy);
                    }
                    // S25 备注：循环尾的 decode_yield(y) 原已存在（行级让出）；
                    // 本轮核实归档，勿重复插入。/ S25 note: the trailing
                    // decode_yield(y) was already here (per-row yield); recorded
                    // during the S25 audit - do not duplicate it.
                    decode_yield(y);
                }
                decoded = true;
            }
            IMG_F3_ADD(esp_timer_get_time() - gray_t0);
            free(xmap);
            free(ymap);
        }
        free(pixels);
        if (decoded) break;
    }
    if (!decoded) {
        // 八个 scale 档全试过仍失败：一条可读日志交代全部现场。
        // All eight scales failed: one readable line carries the whole scene.
        ESP_LOGW(COVER_TAG, "jpeg: decode failed book=\"%s\" %u B sof=0x%02x %ux%u out=%ux%u "
                 "plarge %uK->%uK dt=%lldms (loop exhausted, last info %ux%u len=%u)",
                 s_diag_book[0] ? s_diag_book : "?", (unsigned)size, sof, frame_width,
                 frame_height, out_width, out_height,
                 (unsigned)(plarge0 / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) / 1024),
                 (long long)((esp_timer_get_time() - jpeg_t0) / 1000),
                 (unsigned)info.width, (unsigned)info.height, (unsigned)info.output_len);
    }
    return decoded;
}

typedef struct { const uint8_t *data; size_t size, pos; FILE *file; } png_input_t;
static void png_read_mem(png_structp png, png_bytep dst, png_size_t count) {
    png_input_t *input = png_get_io_ptr(png);
    if (count > input->size - input->pos) png_error(png, "truncated PNG");
    if (input->file) { if (fread(dst, 1, count, input->file) != count) png_error(png, "truncated PNG file"); }
    else memcpy(dst, input->data + input->pos, count);
    input->pos += count;
}
static bool png_gray_input(const uint8_t *data, size_t size, FILE *file, unsigned out_width,
                     unsigned out_height, uint8_t *out) {
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png) return false;
    png_infop info = png_create_info_struct(png);
    if (!info) { png_destroy_read_struct(&png, NULL, NULL); return false; }
    uint8_t *volatile row = NULL;
    // 双线性要相邻两行，所以窗口内留两行灰度：行号按奇偶分别落在两个缓冲里。
    // Bilinear needs two adjacent rows, so two window rows of gray are kept, indexed by row parity.
    //
    // 这三个必须使用 volatile 并声明在 setjmp 之前：goto done 会跳过 setjmp 之后的初始化，在那里 free()
    // 未初始化的指针会崩。
    // These must be volatile and declared before setjmp: goto done skips the initialisers that follow it, and
    // freeing an uninitialised pointer there would crash.
    scale_step_t *volatile xmap = NULL, *volatile ymap = NULL;
    uint8_t *volatile rows[2] = {NULL, NULL};
    // PNG 自报的四个头字段同样提升 + 预初始化：done 处的失败日志要读它们，
    // 而 goto done 会跳过 setjmp 之后的初始化（与上面三个指针同一理由）。
    // The four header fields are lifted and pre-initialised for the same reason:
    // the failure log at done reads them, and goto done skips the initialisers
    // after setjmp.
    png_uint_32 volatile width = 0, height = 0;
    int volatile color = 0, depth = 0;
    png_input_t input = {data, size, 0, file};
    bool ok = false;
    if (setjmp(png_jmpbuf(png))) goto done;
    png_set_read_fn(png, &input, png_read_mem);
    png_read_info(png, info);
    width = png_get_image_width(png, info);
    height = png_get_image_height(png, info);
    if (!width || !height || width > 8192 || height > 8192) goto done;
    color = png_get_color_type(png, info);
    depth = png_get_bit_depth(png, info);
    if (depth == 16) png_set_strip_16(png);
    if (color == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
    if (color == PNG_COLOR_TYPE_GRAY && depth < 8) png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
    if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA) png_set_gray_to_rgb(png);
    if (!(color & PNG_COLOR_MASK_ALPHA) && !png_get_valid(png, info, PNG_INFO_tRNS))
        png_set_filler(png, 0xff, PNG_FILLER_AFTER);
    png_read_update_info(png, info);
    png_size_t stride = png_get_rowbytes(png, info);
    if (stride < width * 4 || stride > 65536) goto done;
    row = cover_alloc(stride);
    if (!row) goto done;
    unsigned next_y = 0;
    // 流式读取时裁剪窗口同时作用于行与列：窗口外的行直接丢弃，列按窗口取样。
    // The streaming reader applies the crop window to rows and columns alike: rows outside the
    // window are dropped and columns are sampled inside it.
    const book_crop_t crop = book_cover_crop(width, height, out_width, out_height);
    if (crop.width && crop.height) {
        xmap = scale_map(out_width, crop.width);
        ymap = scale_map(out_height, crop.height);
        rows[0] = cover_alloc(crop.width);
        rows[1] = cover_alloc(crop.width);
    }
    if (xmap && ymap && rows[0] && rows[1]) {
        for (png_uint_32 y = 0; y < height; ++y) {
            png_read_row(png, row, NULL);
            decode_yield((unsigned)y);
            const int wy = (int)y - (int)crop.y;
            if (wy < 0 || wy >= (int)crop.height) continue;
            uint8_t *cur = rows[wy & 1];
            for (unsigned x = 0; x < crop.width; ++x) {
                const uint8_t *p = row + (size_t)(crop.x + x) * 4;
                const uint8_t gray = luminance(p[0], p[1], p[2]);
                cur[x] = (uint8_t)(((unsigned)gray * p[3] + 255u * (255u - p[3])) / 255u);
            }
            // 两行都齐了的目标行可以一次输出完：同一源行可能对应多个目标行（放大时）。
            // Every destination row whose two source rows are now present can be emitted: one source
            // row may serve several destination rows when scaling up.
            while (next_y < out_height) {
                const int sy = ymap[next_y].at, fy = ymap[next_y].frac;
                const int sy1 = scale_next(sy, crop.height);
                if (wy < sy1) break;
                const uint8_t *r0 = rows[sy & 1], *r1 = rows[sy1 & 1];
                for (unsigned x = 0; x < out_width; ++x) {
                    const int sx = xmap[x].at, fx = xmap[x].frac;
                    const int sx1 = scale_next(sx, crop.width);
                    out[next_y * out_width + x] = bilinear4(r0[sx], r0[sx1], r1[sx], r1[sx1], fx, fy);
                }
                ++next_y;
            }
        }
    }
    ok = next_y == out_height;
done:
    // 失败现场（与 jpeg_gray 同口径）：字节数、目标尺寸、PNG 自报的宽高/位深/色彩类型。
    // 头都没读到时后三个是 0，如实打——那本身就是「不是合法 PNG」的证据。
    // The failure scene (same shape as jpeg_gray): byte count, target size, and the
    // PNG's own width/height/depth/color type. When even the header failed the last
    // three read 0 - which is itself the evidence of "not a valid PNG".
    if (!ok) {
        ESP_LOGW(COVER_TAG, "png: decode failed (%u bytes, png %ux%u depth=%d color=%d, out %ux%u)",
                 (unsigned)size, (unsigned)width, (unsigned)height, depth, color,
                 out_width, out_height);
    }
    free(xmap);
    free(ymap);
    free(rows[0]);
    free(rows[1]);
    free((void *)row);
    png_destroy_read_struct(&png, &info, NULL);
    return ok;
}

bool book_cover_thumbnail(const uint8_t *data, size_t size, bool png,
                          uint8_t out[BOOK_COVER_W * BOOK_COVER_H]) {
    return book_image_grayscale(data, size, png, BOOK_COVER_W, BOOK_COVER_H, out, 0);
}

bool book_image_grayscale(const uint8_t *data, size_t size, bool png,
                          unsigned out_width, unsigned out_height, uint8_t *out,
                          unsigned max_out_bytes) {
    if (!data || !size || !out || !out_width || !out_height ||
        out_width > 1216 || out_height > 1216 || (size_t)out_width * out_height > 684u * 1216u)
        return false;
    if (png) {
        /* PNG 逐行解码与转灰混合在 png_gray_input 内，无法干净拆段；整段记入 f2，
         * f3 记 0 —— 三段仍闭合，判读时按「PNG 走 f2」口径看。 */
        const int64_t t0 = esp_timer_get_time();
        const bool ok = png_gray_input(data, size, NULL, out_width, out_height, out);
        IMG_F2_ADD(esp_timer_get_time() - t0);
        return ok;
    }
    return jpeg_gray(data, size, out_width, out_height, out, max_out_bytes);
}

/* ---- 63 A：baseline 副本 / baseline copy ----
 * 渐进式（SOF=0xC2）源图每次首开都要走 JPEGDEC 软解，60 批实测 1.75 s。61/62 把
 * 「之后每次」压到同量级的 1/10（解码缓存），63 解决「第一次」：首解完成后把**已解
 * 码的灰度**编成一个 baseline JPEG 副本，之后即使缓存被删，也能用 esp_jpeg 硬解。
 * 副本落在书旁 `<stem>.sdr/bl-<tag8>.jpg`，key 含尺寸——同一页在不同尺寸下渲染会得到
 * 不同副本，互不干扰。副本是中间产物，随书删除，删掉无副作用。
 *
 * Batch 63 A: a progressive (SOF=0xC2) source pays the 1.75 s JPEGDEC pass on every
 * first open. Batches 61/62 cut later opens by an order of magnitude via the decode cache;
 * 63 closes the first open by encoding the decoded gray into a baseline JPEG copy, so even
 * with the cache deleted esp_jpeg can hardware-decode. Copies live beside the book as
 * `<stem>.sdr/bl-<tag8>.jpg`; the key carries the size, so one page rendered at two sizes
 * gets two independent copies. The copy is an intermediate, deleted with the book.
 */
static uint32_t baseline_hash(const char *s) {
    uint32_t h = 2166136261u;
    while (s && *s) { h ^= (uint8_t)*s++; h *= 16777619u; }
    return h;
}

static bool baseline_path(const char *book_path, const char *key, char *out, size_t cap) {
    if (!book_path || !*book_path || !key || !*key) return false;
    char name[32];
    const int n = snprintf(name, sizeof(name), "bl-%08x.jpg", (unsigned)baseline_hash(key));
    if (n <= 0 || (size_t)n >= sizeof(name)) return false;
    return sidecar_book_file(book_path, name, out, cap);
}

/* 自测是判据不是参考：副本必须能被 esp_jpeg 硬解（走 jpeg_gray 的 baseline 分支），
 * 且与输入足够接近。码流写坏是静默灾难——解不开的副本会被下一次读取当成"有副本"，
 * 然后每次都回落到软解，A 项白做。所以自测不过就**不落副本**：那张图下次仍走软解，
 * 但缓存里绝不留一个坏文件。
 * The self-test is a gate, not a note: the copy must hardware-decode through jpeg_gray's
 * baseline branch and stay close to the input. A corrupt bitstream is a silent disaster -
 * it would be seen as "a copy exists" and every read would fall back, wasting the whole
 * point. A failed self-test therefore caches nothing: that image keeps the slow path, but
 * no broken file ever lands in the cache. */
static bool baseline_selftest(const uint8_t *enc, size_t n, const uint8_t *gray,
                              unsigned w, unsigned h) {
    const size_t px = (size_t)w * h;
    uint8_t *dec = heap_caps_malloc(px, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!dec) return false;
    const bool ok = jpeg_gray(enc, n, w, h, dec, (unsigned)px);
    int maxdiff = 0;
    double se = 0;
    if (ok) {
        for (size_t i = 0; i < px; ++i) {
            int d = (int)dec[i] - (int)gray[i];
            if (d < 0) d = -d;
            if (d > maxdiff) maxdiff = d;
            se += (double)d * (double)d;
        }
    }
    heap_caps_free(dec);
    if (!ok) {
        ESP_LOGW(COVER_TAG, "baseline selftest: decode failed");
        return false;
    }
    const double mse = se / (double)px;
    const double psnr = mse > 0 ? 10.0 * log10(255.0 * 255.0 / mse) : 99.0;
    const bool pass = psnr >= 40.0 && maxdiff <= 8;
    ESP_LOGI(COVER_TAG, "baseline selftest: psnr=%.2f maxdiff=%d %s", psnr, maxdiff,
             pass ? "pass" : "FAIL");
    return pass;
}

bool book_baseline_read(const char *book_path, const char *key, uint8_t **data, size_t *size) {
    if (data) *data = NULL;
    if (size) *size = 0;
    if (!data || !size) return false;
    char path[224];
    if (!baseline_path(book_path, key, path, sizeof(path))) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    if (fseek(f, 0, SEEK_END)) { fclose(f); return false; }
    const long n = ftell(f);
    if (n < 128 || n > 512 * 1024 || fseek(f, 0, SEEK_SET)) { fclose(f); return false; }
    uint8_t *buf = heap_caps_malloc((size_t)n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) { fclose(f); return false; }
    const bool ok = fread(buf, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok || buf[0] != 0xFF || buf[1] != 0xD8) { heap_caps_free(buf); return false; }
    *data = buf;
    *size = (size_t)n;
    return true;
}

void book_baseline_write(const char *book_path, const char *key, const uint8_t *gray,
                         unsigned w, unsigned h, const uint8_t *src, size_t src_size) {
    if (!book_path || !key || !gray || !w || !h || !src || !src_size) return;
    // 只有渐进式源值得预转：baseline 源本来就走硬解，再存一份只是重复占卡。
    // Only a progressive source is worth pre-converting: a baseline source already takes
    // the hardware path, and a second copy would just occupy the card twice.
    uint8_t sof = 0;
    unsigned fw = 0, fh = 0;
    if (!book_jpeg_frame(src, src_size, &sof, &fw, &fh) || sof != 0xC2) return;
    char path[224], tmp[240];
    if (!baseline_path(book_path, key, path, sizeof(path))) return;
    if (!sidecar_write_allowed(path)) return;
    const size_t cap = (size_t)w * h * 2 + 4096;
    uint8_t *enc = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!enc) return;
    const size_t n = jpeg_gray_encode(gray, w, h, enc, cap);
    if (!n) {
        ESP_LOGW(COVER_TAG, "baseline copy: encode failed %ux%u", w, h);
        heap_caps_free(enc);
        return;
    }
    if (!baseline_selftest(enc, n, gray, w, h)) {
        ESP_LOGW(COVER_TAG, "baseline copy: rejected by selftest, not cached");
        heap_caps_free(enc);
        return;
    }
    sidecar_env_ready();
    FILE *f = sidecar_atomic_begin(path, tmp, sizeof(tmp));
    if (!f) { heap_caps_free(enc); return; }
    const bool ok = fwrite(enc, 1, n, f) == n;
    if (!ok || !sidecar_atomic_commit(f, path, tmp)) {
        if (!ok) sidecar_atomic_abort(f, tmp);
        heap_caps_free(enc);
        return;
    }
    ESP_LOGI(COVER_TAG, "baseline copy: written bytes=%u %ux%u src=SOF=0xC2", (unsigned)n, w, h);
    heap_caps_free(enc);
}

/* 回落一次后不再重试：删掉解不开的副本，下一次直接走源图。刷屏的告警比一次删除更坏。 */
/* After one fallback the copy is not retried: drop the undecodable file so the next open
 * goes straight to the source. A repeated warning is worse than one removal. */
void book_baseline_drop(const char *book_path, const char *key) {
    char path[224];
    if (!baseline_path(book_path, key, path, sizeof(path))) return;
    remove(path);
}



/* ---- 共享封面缓存 / Shared cover cache ---- */

#define COVER_CACHE_MAGIC UINT32_C(0x52435041)
#define COVER_CACHE_SCHEMA 1u

typedef struct {
    uint32_t magic, schema, template_version, width, height;
    uint64_t file_size;
    int64_t modified;
    uint64_t path_hash, text_hash;
} cover_cache_header_t;

static uint64_t cover_hash(uint64_t hash, const char *text) {
    if (!text) text = "";
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        hash = (hash ^ *p) * UINT64_C(1099511628211);
    return (hash ^ 0xffu) * UINT64_C(1099511628211);
}

static bool cover_cache_key(const char *source, const char *title, const char *author,
                            char *path, size_t cap, cover_cache_header_t *header) {
    struct stat st;
    if (stat(source, &st) || !S_ISREG(st.st_mode) || st.st_size < 0) return false;
    uint64_t path_hash = cover_hash(UINT64_C(14695981039346656037), source);
    uint64_t text_hash = cover_hash(cover_hash(UINT64_C(14695981039346656037), title), author);
    *header = (cover_cache_header_t){
        .magic = COVER_CACHE_MAGIC, .schema = COVER_CACHE_SCHEMA,
        .template_version = BOOK_AUTO_COVER_VERSION,
        .width = BOOK_COVER_W, .height = BOOK_COVER_H,
        .file_size = (uint64_t)st.st_size, .modified = (int64_t)st.st_mtime,
        .path_hash = path_hash, .text_hash = text_hash,
    };
    return snprintf(path, cap, SIDECAR_COVERS_DIR "/%016llx-%ux%u.bin",
                    (unsigned long long)path_hash, BOOK_COVER_W, BOOK_COVER_H) < (int)cap;
}

static bool cover_cache_read(const char *path, const cover_cache_header_t *expected,
                             uint8_t out[BOOK_COVER_W * BOOK_COVER_H]) {
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    cover_cache_header_t found;
    bool ok = fread(&found, 1, sizeof(found), file) == sizeof(found) &&
              found.magic == expected->magic && found.schema == expected->schema &&
              found.template_version == expected->template_version &&
              found.width == expected->width && found.height == expected->height &&
              found.file_size == expected->file_size && found.modified == expected->modified &&
              found.path_hash == expected->path_hash && found.text_hash == expected->text_hash &&
              fread(out, 1, BOOK_COVER_W * BOOK_COVER_H, file) == BOOK_COVER_W * BOOK_COVER_H &&
              fgetc(file) == EOF;
    fclose(file);
    return ok;
}

static void cover_cache_write(const char *path, const cover_cache_header_t *header,
                              const uint8_t out[BOOK_COVER_W * BOOK_COVER_H]) {
    sidecar_env_ready();
    char temp[128];
    if (snprintf(temp, sizeof(temp), "%s.tmp", path) >= (int)sizeof(temp)) return;
    FILE *file = fopen(temp, "wb");
    if (!file) return;
    bool ok = fwrite(header, 1, sizeof(*header), file) == sizeof(*header) &&
              fwrite(out, 1, BOOK_COVER_W * BOOK_COVER_H, file) == BOOK_COVER_W * BOOK_COVER_H;
    if (fclose(file)) ok = false;
    if (ok) {
        remove(path);
        if (!rename(temp, path)) return;
    }
    remove(temp);
}

static bool book_cover_load_gray_impl(const char *path, const char *title, const char *author,
                          uint8_t out[BOOK_COVER_W * BOOK_COVER_H],
                          bool allow_decode, bool *pending, bool allow_auto, bool *auto_cache) {
    if (pending) *pending = false;
    if (!path || !*path || !out) return false;
    char canonical_title[256];
    if (book_title_from_path(path, canonical_title, sizeof(canonical_title))) title = canonical_title;
    else if (!title || !*title) return false;
    char cache_path[120];
    cover_cache_header_t key;
    bool cacheable = cover_cache_key(path, title, author, cache_path, sizeof(cache_path), &key);
    if (!cacheable) return false;
    // 52 批 B2：书旁 4bpp 缩略图先于设备级 8bpp 缓存；只读一半字节，且跟书走。
    if (book_cover_thumb_read(path, key.width, key.height, key.file_size, key.modified,
                              key.path_hash, key.text_hash, out)) {
        if (auto_cache) *auto_cache = true;
        return true;
    }
    if (cover_cache_read(cache_path, &key, out)) return true;
    if (!allow_decode) { if (pending) *pending = true; return false; }

    bool good = false;
    bool cache_result = true;
    const char *ext = strrchr(path, '.');
    if (ext && !strcasecmp(ext, ".epub")) {
        uint8_t *data = NULL;
        size_t size = 0;
        bool png = false;
        size_t free_bytes=heap_caps_get_free_size(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        size_t budget=free_bytes>2u*1024u*1024u?free_bytes-2u*1024u*1024u:0;
        esp_err_t err = budget ? book_epub_cover_bounded(path,&data,&size,&png,budget) : ESP_ERR_NO_MEM;
        if (err == ESP_OK) {
            good = book_cover_thumbnail(data, size, png, out);
            // 失败现场（与正文插图同口径）：书路径、字节数、格式；SOF/库在 jpeg_gray 内。
            // The failure scene (same shape as the inline path): book path, byte count,
            // format; the SOF type and library come from jpeg_gray.
            if (!good)
                ESP_LOGW(COVER_TAG, "epub cover thumbnail failed (%s, %u bytes, png=%d)",
                         path, (unsigned)size, (int)png);
        }
        free(data);
        if (err == ESP_ERR_NO_MEM) cache_result = false;
    }
    if (!good && !allow_auto) { if(pending)*pending=true;if(auto_cache)*auto_cache=cache_result;return false; }
    if (!good) good = book_auto_cover_render(path, title, author, BOOK_COVER_W, BOOK_COVER_H, out);
    if (good && cache_result) cover_cache_write(cache_path, &key, out);
    return good;
}

// 与网格缓存分离，不能把已经裁剪的封面当作完整原图。
// Separate from grid thumbnails: a cropped cache cannot represent the complete source.
static bool book_cover_load_list_gray_impl(const char *path, const char *title, const char *author,
                               uint8_t out[BOOK_COVER_W * BOOK_COVER_H], bool allow_decode,
                               bool *pending, unsigned *width, unsigned *height, bool allow_auto, bool *auto_cache) {
    if (pending) *pending = false;
    if (!path || !out || !width || !height) return false;
    *width = BOOK_COVER_W; *height = BOOK_COVER_H;
    char canonical[256], cache_path[120];
    if (book_title_from_path(path, canonical, sizeof(canonical))) title = canonical;
    if (!title || !*title) return false;
    cover_cache_header_t key;
    if (!cover_cache_key(path, title, author, cache_path, sizeof(cache_path), &key)) return false;
    char *suffix = strrchr(cache_path, '.');
    if (!suffix || (size_t)(suffix-cache_path)+10 >= sizeof(cache_path)) return false;
    strcpy(suffix, "-list.bin");
    FILE *file = fopen(cache_path, "rb");
    if (file) {
        cover_cache_header_t found;
        bool good = fread(&found, 1, sizeof(found), file) == sizeof(found) &&
            found.magic == key.magic && found.schema == key.schema &&
            found.template_version == key.template_version && found.file_size == key.file_size &&
            found.modified == key.modified && found.path_hash == key.path_hash && found.text_hash == key.text_hash &&
            found.width && found.height && found.width <= BOOK_COVER_W && found.height <= BOOK_COVER_H;
        size_t bytes = good ? (size_t)found.width * found.height : 0;
        if (good) good = fread(out, 1, bytes, file) == bytes && fgetc(file) == EOF;
        fclose(file);
        if (good) { *width = found.width; *height = found.height; return true; }
    }
    if (!allow_decode) { if (pending) *pending = true; return false; }
    bool good = false, cacheable = true;
    const char *ext = strrchr(path, '.');
    if (ext && !strcasecmp(ext, ".epub")) {
        uint8_t *data = NULL; size_t size = 0; bool png = false;
        size_t available = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        size_t budget = available > 1536u*1024u ? available - 1536u*1024u : 0;
        if (budget > 4u*1024u*1024u) budget = 4u*1024u*1024u;
        esp_err_t error = budget ? book_epub_cover_bounded(path, &data, &size, &png, budget) : ESP_ERR_NO_MEM;
        unsigned sw = 0, sh = 0;
        if (error == ESP_OK && book_image_dimensions(data, size, png, &sw, &sh) && sw && sh) {
            if ((uint64_t)sw*BOOK_COVER_H > (uint64_t)sh*BOOK_COVER_W) {
                *width = BOOK_COVER_W; *height = ((uint64_t)sh*BOOK_COVER_W + sw/2)/sw;
            } else { *height = BOOK_COVER_H; *width = ((uint64_t)sw*BOOK_COVER_H + sh/2)/sh; }
            if (!*width) *width = 1;
            if (!*height) *height = 1;
            good = book_image_grayscale(data, size, png, *width, *height, out, 0);
            // 失败现场（同封面口径）：书路径、字节数、格式。/ The failure scene (same as
            // the cover path): book path, byte count, format.
            if (!good)
                ESP_LOGW(COVER_TAG, "epub list thumbnail failed (%s, %u bytes, png=%d)",
                         path, (unsigned)size, (int)png);
        }
        free(data);
        if ((error != ESP_OK && error != ESP_ERR_NOT_FOUND) || (error == ESP_OK && !good)) cacheable = false;
    }
    if (!good && !allow_auto) { if(pending)*pending=true;if(auto_cache)*auto_cache=cacheable;return false; }
    if (!good) {
        *width = BOOK_COVER_W; *height = BOOK_COVER_H;
        good = book_auto_cover_render(path, title, author, *width, *height, out);
    }
    if (good && cacheable) {
        // 有效尺寸和像素一起原子落盘；最多一张小图，无整页解码工作区。
        // Persist dimensions and pixels atomically; one small image, never a whole-page decode workspace.
        key.width = *width; key.height = *height;
        char temp[128];
        sidecar_env_ready();
        if (snprintf(temp,sizeof(temp),"%s.tmp",cache_path)<(int)sizeof(temp)) {
            file = fopen(temp,"wb");
            if (file) {
                size_t bytes = (size_t)*width * *height;
                bool saved = fwrite(&key,1,sizeof(key),file)==sizeof(key) && fwrite(out,1,bytes,file)==bytes;
                if (fclose(file)) saved = false;
                if (!saved || rename(temp,cache_path)) (void)remove(temp);
            }
        }
    }
    return good;
}

/* ---- 已处理的黑白点阵落卡 / Persistent finished monochrome raster ---- */
// 更改封面点阵算法时递增此版本；首页与书架各保留一个快刷结果，不按相位累积文件。
// Bump for changes to dithering; retain one Home and one shelf raster per book, not one per phase.
// gen22：push.txt 的点阵输出随专属版式改变，落卡快刷结果同步失效重建。
// gen22: the push book's raster changed with its dedicated template; drop stale
// fast-cover rasters too.
#define FAST_COVER_REVISION 2u
typedef struct {
    cover_cache_header_t source;
    uint32_t revision, width, height, stride, contrast, phase, white_edge;
    uint64_t checksum;
} fast_cover_header_t;
static uint64_t fast_cover_checksum(const uint8_t *data, size_t size) {
    uint64_t hash = UINT64_C(14695981039346656037);
    while (size--) hash = (hash ^ *data++) * UINT64_C(1099511628211);
    return hash;
}
static bool fast_cover_key(const char *source, const char *title, const char *author,
                            book_fast_cover_key_t key, char path[120], fast_cover_header_t *header) {
    const bool home = key.width == 172 && key.height == 250;
    if (!source || !*source || !key.width || key.width > 176 || !key.height ||
        (key.height > 240 && !home) ||
        key.stride < (key.width+7)/8 || key.stride > 22 || key.phase > 15 || key.contrast > 200) return false;
    char canonical[256];
    if (book_title_from_path(source, canonical, sizeof(canonical))) title = canonical;
    if (!title || !*title) return false;
    memset(header, 0, sizeof(*header));
    if (!cover_cache_key(source, title, author, path, 120, &header->source)) return false;
    snprintf(path, 120, SIDECAR_COVERS_DIR "/%016llx-%sfast.bin",
             (unsigned long long)header->source.path_hash, home ? "home-" : "");
    header->revision = FAST_COVER_REVISION; header->width = key.width; header->height = key.height;
    header->stride = key.stride; header->contrast = key.contrast; header->phase = key.phase;
    return true;
}
bool book_cover_fast_cache_read(const char *source, const char *title, const char *author,
                                book_fast_cover_key_t key, uint8_t *out, bool *white_edge) {
    char path[120]; fast_cover_header_t expected, found;
    if (!out || !white_edge || !fast_cover_key(source, title, author, key, path, &expected)) return false;
    FILE *file = fopen(path, "rb"); if (!file) return false;
    const size_t bytes = (size_t)key.stride * key.height;
    bool ok = fread(&found, 1, sizeof(found), file) == sizeof(found) &&
        found.source.magic == expected.source.magic && found.source.schema == expected.source.schema &&
        found.source.template_version == expected.source.template_version &&
        found.source.file_size == expected.source.file_size && found.source.modified == expected.source.modified &&
        found.source.path_hash == expected.source.path_hash && found.source.text_hash == expected.source.text_hash &&
        found.revision == expected.revision && found.width == key.width && found.height == key.height &&
        found.stride == key.stride && found.contrast == key.contrast && found.phase == key.phase &&
        found.white_edge <= 1 && fread(out, 1, bytes, file) == bytes && fgetc(file) == EOF &&
        fast_cover_checksum(out, bytes) == found.checksum;
    fclose(file);
    if (ok) *white_edge = found.white_edge != 0;
    return ok;
}
static void fast_cache_write(const char *source,const char *title,const char *author,
                             book_fast_cover_key_t key,const uint8_t *out,bool white_edge,int64_t size,int64_t modified) {
    char path[120], temp[128]; fast_cover_header_t header;
    if (!out || !fast_cover_key(source, title, author, key, path, &header)) return;
    if(size>=0&&(header.source.file_size!=(uint64_t)size||header.source.modified!=modified))return;
    sidecar_env_ready();
    if (snprintf(temp, sizeof(temp), "%s.tmp", path) >= (int)sizeof(temp)) return;
    header.white_edge = white_edge;
    const size_t bytes = (size_t)key.stride * key.height;
    header.checksum = fast_cover_checksum(out, bytes);
    FILE *file = fopen(temp, "wb"); if (!file) return;
    bool ok = fwrite(&header, 1, sizeof(header), file) == sizeof(header) && fwrite(out, 1, bytes, file) == bytes;
    if (fclose(file)) ok = false;
    if (ok && !rename(temp, path)) return;
    (void)remove(temp);
}

/* ---- 62 B：一页封面打包 / One pack file per shelf page ---- */
// 为什么按页打包：热态 9 张散件 = 9 次 open+stat+fread+close，每次都要 FAT 目录查找；
// 合成一个 ~40 KB 文件后是一次事务，冷态不受影响（冷态仍走逐张解码）。
// Why pack per page: nine loose files cost nine open+stat+fread+close round trips through
// the FAT directory; one ~40 KB file is a single transaction, and the cold path is untouched.
#define COVER_PACK_MAGIC UINT32_C(0x4b504353)   /* "SCPK" */
#define COVER_PACK_SCHEMA 1u
typedef struct {
    uint32_t magic, schema;
    uint32_t page, count, bytes, stride, height;
    uint64_t page_tag;
    fast_cover_header_t row[BOOK_COVER_PACK_SLOTS];
} cover_pack_header_t;

static bool cover_pack_path(unsigned page, char *out, size_t cap) {
    return snprintf(out, cap, SIDECAR_COVERS_DIR "/shelf-p%02u.bin", page) < (int)cap;
}

// 行身份 = 完整 fast 头的折叠。任一行换了源文件、尺寸、对比度或相位，整页失效。
// Row identity folds the whole fast header: a changed source, geometry, contrast or phase
// invalidates the page.
static bool cover_pack_rows(unsigned count, const char *const paths[], const char *const titles[],
                            const char *const authors[], const book_fast_cover_key_t keys[],
                            fast_cover_header_t rows[]) {
    char scratch[120];
    for (unsigned i = 0; i < count; ++i) {
        if (!fast_cover_key(paths[i], titles[i], authors[i], keys[i], scratch, &rows[i])) return false;
    }
    return true;
}

bool book_cover_pack_exists(unsigned page) {
    char path[120];
    struct stat st;
    return cover_pack_path(page, path, sizeof(path)) && stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

bool book_cover_pack_read(unsigned page, unsigned count,
                          const char *const paths[BOOK_COVER_PACK_SLOTS],
                          const char *const titles[BOOK_COVER_PACK_SLOTS],
                          const char *const authors[BOOK_COVER_PACK_SLOTS],
                          const book_fast_cover_key_t keys[BOOK_COVER_PACK_SLOTS],
                          book_cover_pack_slot_t slots[BOOK_COVER_PACK_SLOTS],
                          unsigned *bytes_out) {
    if (bytes_out) *bytes_out = 0;
    if (!paths || !titles || !authors || !keys || !slots || count == 0 || count > BOOK_COVER_PACK_SLOTS)
        return false;
    fast_cover_header_t rows[BOOK_COVER_PACK_SLOTS];
    if (!cover_pack_rows(count, paths, titles, authors, keys, rows)) return false;
    // 几何必须一致才可能同页同文件；不一致时不做猜测，直接回落逐张。
    // Geometry must agree before a single file can describe the page; otherwise fall back.
    const unsigned stride = rows[0].stride, height = rows[0].height, bytes = stride * height;
    for (unsigned i = 1; i < count; ++i)
        if (rows[i].stride != stride || rows[i].height != height) return false;
    char path[120];
    if (!cover_pack_path(page, path, sizeof(path))) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    cover_pack_header_t head;
    bool good = fread(&head, 1, sizeof(head), file) == sizeof(head) &&
        head.magic == COVER_PACK_MAGIC && head.schema == COVER_PACK_SCHEMA &&
        head.page == page && head.count == count &&
        head.bytes == bytes && head.stride == stride && head.height == height;
    uint64_t tag = UINT64_C(14695981039346656037);
    if (good) {
        for (unsigned i = 0; i < count; ++i) {
            if (memcmp(&head.row[i], &rows[i], sizeof(fast_cover_header_t)) != 0) { good = false; break; }
            tag = (tag ^ head.row[i].source.path_hash ^ (uint64_t)head.row[i].source.file_size ^
                   (uint64_t)head.row[i].source.modified) * UINT64_C(1099511628211);
        }
        good = good && tag == head.page_tag;
    }
    if (!good) { fclose(file); return false; }
    for (unsigned i = 0; i < count; ++i) {
        uint8_t *bits = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!bits) { good = false; break; }
        if (fread(bits, 1, bytes, file) != bytes ||
            fast_cover_checksum(bits, bytes) != head.row[i].checksum) {
            free(bits); good = false; break;
        }
        slots[i].bits = bits;
        slots[i].white_edge = head.row[i].white_edge != 0;
    }
    fclose(file);
    if (!good) {
        for (unsigned i = 0; i < count; ++i) { free(slots[i].bits); slots[i].bits = NULL; }
        return false;
    }
    if (bytes_out) *bytes_out = (unsigned)(sizeof(head) + (size_t)bytes * count);
    return true;
}

bool book_cover_pack_write(unsigned page, unsigned count,
                           const char *const paths[BOOK_COVER_PACK_SLOTS],
                           const char *const titles[BOOK_COVER_PACK_SLOTS],
                           const char *const authors[BOOK_COVER_PACK_SLOTS],
                           const book_fast_cover_key_t keys[BOOK_COVER_PACK_SLOTS],
                           const book_cover_pack_slot_t slots[BOOK_COVER_PACK_SLOTS],
                           unsigned *bytes_out) {
    if (bytes_out) *bytes_out = 0;
    if (!paths || !titles || !authors || !keys || !slots || count == 0 || count > BOOK_COVER_PACK_SLOTS)
        return false;
    fast_cover_header_t rows[BOOK_COVER_PACK_SLOTS];
    if (!cover_pack_rows(count, paths, titles, authors, keys, rows)) return false;
    const unsigned stride = rows[0].stride, height = rows[0].height, bytes = stride * height;
    for (unsigned i = 0; i < count; ++i) {
        if (!slots[i].bits || rows[i].stride != stride || rows[i].height != height) return false;
        rows[i].white_edge = slots[i].white_edge ? 1u : 0u;
        rows[i].checksum = fast_cover_checksum(slots[i].bits, bytes);
    }
    cover_pack_header_t head;
    memset(&head, 0, sizeof(head));
    head.magic = COVER_PACK_MAGIC; head.schema = COVER_PACK_SCHEMA;
    head.page = page; head.count = count; head.bytes = bytes;
    head.stride = stride; head.height = height;
    uint64_t tag = UINT64_C(14695981039346656037);
    for (unsigned i = 0; i < count; ++i) {
        head.row[i] = rows[i];
        tag = (tag ^ rows[i].source.path_hash ^ (uint64_t)rows[i].source.file_size ^
               (uint64_t)rows[i].source.modified) * UINT64_C(1099511628211);
    }
    head.page_tag = tag;
    char path[120], temp[132];
    if (!cover_pack_path(page, path, sizeof(path)) ||
        snprintf(temp, sizeof(temp), "%s.tmp", path) >= (int)sizeof(temp)) return false;
    sidecar_env_ready();
    FILE *file = fopen(temp, "wb");
    if (!file) return false;
    bool saved = fwrite(&head, 1, sizeof(head), file) == sizeof(head);
    for (unsigned i = 0; saved && i < count; ++i)
        saved = fwrite(slots[i].bits, 1, bytes, file) == bytes;
    if (fclose(file)) saved = false;
    if (saved && !rename(temp, path)) saved = false;
    if (!saved) { (void)remove(temp); return false; }
    if (bytes_out) *bytes_out = (unsigned)(sizeof(head) + (size_t)bytes * count);
    return true;
}

static bool file_frame(FILE *file, bool png, uint8_t *sof, unsigned *width, unsigned *height) {
    if (fseek(file, 0, SEEK_SET)) return false;
    if (png) {
        uint8_t header[24];
        return fread(header, 1, sizeof(header), file) == sizeof(header) && book_image_dimensions(header, sizeof(header), true, width, height);
    }
    if (fgetc(file) != 0xff || fgetc(file) != 0xd8) return false;
    for (unsigned segment = 0; segment < 4096; ++segment) {
        int first = fgetc(file);
        if (first == EOF) return false;
        if (first != 0xff) continue;
        int marker;
        do { marker = fgetc(file); } while (marker == 0xff);
        if (marker == EOF || marker == 0xda || marker == 0xd9) return false;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd8)) continue;
        int high = fgetc(file), low = fgetc(file);
        if (high < 0 || low < 0) return false;
        unsigned length = (unsigned)high * 256 + (unsigned)low;
        if (length < 2) return false;
        if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
            uint8_t frame[5];
            if (length < 7 || fread(frame, 1, sizeof(frame), file) != sizeof(frame)) return false;
            *height = (unsigned)frame[1] * 256 + frame[2];
            *width = (unsigned)frame[3] * 256 + frame[4];
            if (sof) *sof = (uint8_t)marker;
            return *width && *height && *width <= 8192 && *height <= 8192 && frame[0] == 8;
        }
        if (fseek(file, (long)length - 2, SEEK_CUR)) return false;
    }
    return false;
}
bool book_image_file_dimensions(const char *path, bool png, unsigned *width, unsigned *height) {
    if (!path || !width || !height) return false;
    struct stat st;
    if (stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || (uint64_t)st.st_size > BOOK_IMAGE_FILE_MAX) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    *width = *height = 0;
    bool ok = file_frame(file, png, NULL, width, height);
    fclose(file);
    return ok;
}
typedef struct {
    uint8_t *out;
    unsigned width, height, source_w, source_h;
    size_t pixels;
    unsigned blocks;
    FILE *file;
} jpeg_file_plane_t;
static int jpeg_file_collect(JPEGDRAW *draw) {
    jpeg_file_plane_t *plane = draw->pUser;
    if (!plane || !draw->pPixels || draw->iBpp != 8 || draw->iWidth <= 0 || draw->iHeight <= 0 || draw->x < 0 || draw->y < 0) return 0;
    book_crop_t crop = book_cover_crop(plane->source_w, plane->source_h, plane->width, plane->height);
    const uint8_t *block = (const uint8_t *)draw->pPixels;
    // 只绘制映射到当前 MCU 的目标采样点；输出最多一屏，不创建源图平面。
    // Sample only destination pixels mapped into this MCU, without a source-sized plane.
    decode_yield(++plane->blocks);
    unsigned y0 = (unsigned)draw->y > crop.y ? ((uint64_t)(draw->y - crop.y) * plane->height + crop.height - 1) / crop.height : 0;
    unsigned y1 = (unsigned)(draw->y + draw->iHeight) > crop.y ? ((uint64_t)(draw->y + draw->iHeight - crop.y) * plane->height + crop.height - 1) / crop.height : 0;
    unsigned x0 = (unsigned)draw->x > crop.x ? ((uint64_t)(draw->x - crop.x) * plane->width + crop.width - 1) / crop.width : 0;
    unsigned x1 = (unsigned)(draw->x + draw->iWidthUsed) > crop.x ? ((uint64_t)(draw->x + draw->iWidthUsed - crop.x) * plane->width + crop.width - 1) / crop.width : 0;
    if (y1 > plane->height) y1 = plane->height;
    if (x1 > plane->width) x1 = plane->width;
    for (unsigned y = y0; y < y1; ++y) {
        unsigned sy = crop.y + (uint64_t)y * crop.height / plane->height;
        if (sy < (unsigned)draw->y || sy >= (unsigned)(draw->y + draw->iHeight)) continue;
        for (unsigned x = x0; x < x1; ++x) {
            unsigned sx = crop.x + (uint64_t)x * crop.width / plane->width;
            if (sx < (unsigned)draw->x || sx >= (unsigned)(draw->x + draw->iWidthUsed)) continue;
            plane->out[(size_t)y * plane->width + x] = block[(size_t)(sy - draw->y) * draw->iWidth + sx - draw->x];
            ++plane->pixels;
        }
    }
    return 1;
}
static stream_jpeg_size_t jpeg_stream_read(JDEC *decoder, uint8_t *bytes, stream_jpeg_size_t count) {
    jpeg_file_plane_t *plane = decoder->device;
    if (!plane || !plane->file) return 0;
    if (!bytes) return fseek(plane->file, (long)count, SEEK_CUR) == 0 ? count : 0;
    return (stream_jpeg_size_t)fread(bytes, 1, count, plane->file);
}
static stream_jpeg_result_t jpeg_stream_collect(JDEC *decoder, void *bitmap, JRECT *rect) {
    jpeg_file_plane_t *plane = decoder->device;
    unsigned width = rect->right - rect->left + 1, height = rect->bottom - rect->top + 1;
    if (!width || !height || width * height > 256) return 0;
    uint8_t gray[256];
    const uint8_t *rgb = bitmap;
    for (unsigned i = 0; i < width * height; ++i) gray[i] = luminance(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
    JPEGDRAW draw = {.x = rect->left, .y = rect->top, .iWidth = (int)width, .iHeight = (int)height,
        .iWidthUsed = (int)width, .iBpp = 8, .pPixels = (uint16_t *)gray, .pUser = plane};
    return (stream_jpeg_result_t)jpeg_file_collect(&draw);
}
static bool jpeg_baseline_file(FILE *file, unsigned source_w, unsigned source_h,
                               unsigned width, unsigned height, jpeg_file_plane_t *plane) {
    unsigned scale = 0;
    while (scale < 3 && source_w / (2u << scale) >= width && source_h / (2u << scale) >= height) ++scale;
    plane->file = file; plane->source_w = source_w >> scale; plane->source_h = source_h >> scale;
    void *workspace = cover_alloc(4096);
    if (!workspace) return false;
    JDEC decoder;
    bool ok = jd_prepare(&decoder, jpeg_stream_read, workspace, 4096, plane) == JDR_OK &&
              jd_decomp(&decoder, jpeg_stream_collect, (uint8_t)scale) == JDR_OK;
    free(workspace);
    return ok;
}
extern int jpegdec_gray_file(FILE *, int, unsigned, unsigned, unsigned, unsigned, bool,
                             JPEG_DRAW_CALLBACK *, void *, unsigned *, unsigned *);
bool book_image_file_grayscale(const char *path, bool png, unsigned width, unsigned height, uint8_t *out) {
    if (!path || !out || !width || !height || width > 1216 || height > 1216 || (uint64_t)width * height > 684u * 1216u) return false;
    struct stat st;
    if (stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || (uint64_t)st.st_size > BOOK_IMAGE_FILE_MAX) return false;
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    bool ok = false;
    if (png) ok = png_gray_input(NULL, (size_t)st.st_size, file, width, height, out);
    else {
        uint8_t sof = 0;
        unsigned source_w = 0, source_h = 0;
        if (file_frame(file, false, &sof, &source_w, &source_h) && !fseek(file, 0, SEEK_SET)) {
            jpeg_file_plane_t plane = {.out = out, .width = width, .height = height};
            memset(out, 255, (size_t)width * height);
            if (sof == 0xc2)
                ok = jpegdec_gray_file(file, (int)st.st_size, source_w, source_h, width, height, true,
                    jpeg_file_collect, &plane, &plane.source_w, &plane.source_h) != 0;
            else ok = jpeg_baseline_file(file, source_w, source_h, width, height, &plane);
            ok = ok && plane.pixels >= (size_t)width * height;
        }
    }
    fclose(file);
    return ok;
}

bool book_cover_load_gray(const char *p,const char *t,const char *a,uint8_t out[BOOK_COVER_W * BOOK_COVER_H],bool decode,bool *pending) {
    return book_cover_load_gray_impl(p,t,a,out,decode,pending,true,NULL);
}
bool book_cover_load_list_gray(const char *p,const char *t,const char *a,uint8_t out[BOOK_COVER_W * BOOK_COVER_H],bool decode,bool *pending,unsigned *w,unsigned *h) {
    return book_cover_load_list_gray_impl(p,t,a,out,decode,pending,w,h,true,NULL);
}
int book_cover_load_io(const char *p,const char *t,const char *a,uint8_t *out,bool list,unsigned *w,unsigned *h,bool *auto_cache) {
    bool automatic=false;*w=BOOK_COVER_W;*h=BOOK_COVER_H;
    bool ready=list?book_cover_load_list_gray_impl(p,t,a,out,true,&automatic,w,h,false,auto_cache):
                    book_cover_load_gray_impl(p,t,a,out,true,&automatic,false,auto_cache);
    return ready?1:automatic?0:-1;
}
bool book_cover_list_cache_dimensions(const char *p,const char *t,const char *a,unsigned *w,unsigned *h) {
    char canonical[256],path[120];cover_cache_header_t key,found;
    if(book_title_from_path(p,canonical,sizeof(canonical)))t=canonical;
    if(!cover_cache_key(p,t,a,path,sizeof(path),&key))return false;
    char *suffix=strrchr(path,'.');if(!suffix)return false;strcpy(suffix,"-list.bin");
    FILE *f=fopen(path,"rb");if(!f)return false;
    bool ok=fread(&found,1,sizeof(found),f)==sizeof(found)&&found.magic==key.magic&&found.schema==key.schema&&
        found.template_version==key.template_version&&found.file_size==key.file_size&&found.modified==key.modified&&
        found.path_hash==key.path_hash&&found.text_hash==key.text_hash&&found.width&&found.height&&
        found.width<=BOOK_COVER_W&&found.height<=BOOK_COVER_H;
    fclose(f);if(ok){*w=found.width;*h=found.height;}return ok;
}
void book_cover_store_generated(const char *p,const char *t,const char *a,const uint8_t *pixels,bool list,int64_t size,int64_t modified) {
    char canonical[256],path[120];cover_cache_header_t key;
    if(book_title_from_path(p,canonical,sizeof(canonical)))t=canonical;
    if(!cover_cache_key(p,t,a,path,sizeof(path),&key))return;
    if(key.file_size!=(uint64_t)size||key.modified!=modified)return;
    if(list){char *suffix=strrchr(path,'.');if(!suffix)return;strcpy(suffix,"-list.bin");}
    cover_cache_write(path,&key,pixels);
}

void book_cover_fast_cache_write(const char *p,const char *t,const char *a,book_fast_cover_key_t key,const uint8_t *pixels,bool edge) {
    fast_cache_write(p,t,a,key,pixels,edge,-1,0);
}
void book_cover_fast_cache_write_checked(const char *p,const char *t,const char *a,book_fast_cover_key_t key,const uint8_t *pixels,bool edge,int64_t size,int64_t modified) {
    fast_cache_write(p,t,a,key,pixels,edge,size,modified);
}
