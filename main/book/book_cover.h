#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BOOK_COVER_W 176
#define BOOK_COVER_H 240

// Output is one grayscale byte per pixel (0=black, 255=white).
bool book_cover_thumbnail(const uint8_t *data, size_t size, bool png,
                          uint8_t out[BOOK_COVER_W * BOOK_COVER_H]);
// Decode an image to a chosen grayscale size; output is one byte per pixel.
// gen26.9.25 S25：max_out_bytes 收紧 JPEG 解码预算（RGB565 输出字节上限；0 = 沿用
// 内置 3/6 MB 规则）。插图路径传 2 MB：26.9.24 真机 t=190 s 实证一张逼近 6 MB 预算的
// 图会让单次 esp_jpeg_decode 占住 CPU0 超过 5 s，IDLE0 饿到触发 task_wdt；解码耗时
// 与输出字节成正比，2 MB（≈1 M 像素）把单次解码压到 ~2 s，而插图最终只显示页宽，
// 质量无损。封面/锁屏拼贴传 0 维持原状。
// gen26.9.25 S25: cap the JPEG decode budget in RGB565 output bytes (0 = keep the
// built-in 3/6 MB rule). The inline-image path passes 2 MB: the 26.9.24 field log
// showed a single esp_jpeg_decode near the 6 MB budget hogging CPU0 past 5 s and
// starving IDLE0 into a task_wdt trigger at t=190 s. Decode time scales with output
// bytes, so 2 MB (~1 M pixels) keeps one decode around 2 s while illustrations only
// ever render page-wide - no visible quality cost. Covers and the lock collage pass
// 0 and keep the old behaviour.
bool book_image_grayscale(const uint8_t *data, size_t size, bool png,
                          unsigned out_width, unsigned out_height, uint8_t *out,
                          unsigned max_out_bytes);
bool book_image_dimensions(const uint8_t *data, size_t size, bool png,
                           unsigned *width, unsigned *height);

/// 55 批：给解码失败日志挂书名（只影响日志文本，不参与解码）。
/// 55: attach a book title to decode-failure logs (log text only, never a decision).
void book_cover_diag_book(const char *book);

/// 60 A：插图解码分段计时器。begin() 清零并打开累计，之后每次 book_image_grayscale()
/// 把「解码到 RGB」累加进 f2、「转灰/缩放」累加进 f3；调用方读走两段用于 img: dec-f2/f3。
/// 封面路径不开累计，行为与日志都不受影响。
/// 60 A: opt-in phase accumulators for inline illustration decode; cover path stays silent.
void book_cover_img_probe_begin(void);
void book_cover_img_probe_read(int64_t *f2_us, int64_t *f3_us);

/// 63 A：书旁 baseline JPEG 副本（`<stem>.sdr/bl-<tag8>.jpg`）。
/// 读：命中返回 PSRAM 缓冲（调用方 free），`*data` 以 FFD8 开头，可直接交给
/// book_image_grayscale 走 esp_jpeg 硬解。写：编码 + 自测 + 原子落盘，自测不过不落。
/// key 由调用方拼（含尺寸），内部只做 FNV-1a 取文件名。
/// Batch 63 A: baseline JPEG copy beside the book (`<stem>.sdr/bl-<tag8>.jpg`).
/// Read returns a PSRAM buffer starting with FFD8 that book_image_grayscale can
/// hardware-decode; write encodes, self-tests and atomically stores - nothing is cached
/// when the self-test fails. The key is caller-built (size included); only hashed here.
bool book_baseline_read(const char *book_path, const char *key, uint8_t **data, size_t *size);
/// 只在源是渐进式（SOF=0xC2）时写：baseline 源本来就走硬解，不必再存一份。
/// Writes only for a progressive (SOF=0xC2) source; a baseline source already hardware-decodes.
void book_baseline_write(const char *book_path, const char *key, const uint8_t *gray,
                         unsigned w, unsigned h, const uint8_t *src, size_t src_size);
void book_baseline_drop(const char *book_path, const char *key);

/// 源图取样窗口，按「填满目标再居中裁剪」计算。
/// 长宽比不同时按长边铺满、裁掉多余的一边，绝不拉伸。
/// Source sampling window computed as cover-then-centre-crop: the longer side fills the target
/// and the excess on the other axis is cropped, so a mismatched aspect ratio is never stretched.
typedef struct {
    unsigned x, y, width, height;
} book_crop_t;

book_crop_t book_cover_crop(unsigned src_width, unsigned src_height,
                            unsigned dst_width, unsigned dst_height);

/// 优先读取书内封面，缺少或无法解码时按书籍标识生成并缓存灰阶封面。
/// Prefer a valid embedded cover; otherwise generate and cache a deterministic grayscale cover.
bool book_cover_load_gray(const char *path, const char *title, const char *author,
                          uint8_t out[BOOK_COVER_W * BOOK_COVER_H],
                          bool allow_decode, bool *pending);

// TF 图片按文件流解码；输入最多 50 MiB，输出仍限制为一屏。/ Stream TF images up to 50 MiB, with a one-screen output bound.
#define BOOK_IMAGE_FILE_MAX (50u * 1024u * 1024u)
bool book_image_file_dimensions(const char *path, bool png, unsigned *width, unsigned *height);
bool book_image_file_grayscale(const char *path, bool png, unsigned width, unsigned height, uint8_t *out);

bool book_jpeg_frame(const uint8_t *data, size_t size, uint8_t *sof, unsigned *width, unsigned *height);

/// 列表封面缓存保留完整原比例；输出不超过176×240，宽高返回有效像素区。/ Cache uncropped list covers, bounded to 176x240, returning the valid pixel dimensions.
bool book_cover_load_list_gray(const char *path, const char *title, const char *author,
                               uint8_t out[BOOK_COVER_W * BOOK_COVER_H], bool allow_decode,
                               bool *pending, unsigned *width, unsigned *height);

/// 快刷已处理的点阵封面；按书源身份、尺寸、对比度与抖动相位失效，像素带校验。
/// Finished fast-cover pixels: invalidate by source, geometry, contrast and dither phase; validate payload.
typedef struct { unsigned width, height, stride, contrast, phase; } book_fast_cover_key_t;
bool book_cover_fast_cache_read(const char *path, const char *title, const char *author,
                                book_fast_cover_key_t key, uint8_t *out, bool *white_edge);
void book_cover_fast_cache_write(const char *path, const char *title, const char *author,
                                 book_fast_cover_key_t key, const uint8_t *out, bool white_edge);

/// 仅文件/图像工作，不调用字库；1完成、0需要UI生成封面、-1失败。
/// File/image work only, no font calls:1 ready,0 UI-generated cover needed,-1 failure.
int book_cover_load_io(const char *path,const char *title,const char *author,uint8_t *out,bool list,unsigned *width,unsigned *height,bool *auto_cache);
/// 仅读取有效列表缓存的尺寸头，点阵命中时无需分配灰阶像素。/ Read validated list dimensions without a gray allocation on a packed-cache hit.
bool book_cover_list_cache_dimensions(const char *path,const char *title,const char *author,unsigned *width,unsigned *height);
/// 后台持久化UI生成的176x240封面。/ Persist an UI-generated176x240 cover in the worker.
void book_cover_store_generated(const char *path,const char *title,const char *author,const uint8_t *pixels,bool list,int64_t size,int64_t modified);

/// 异步结果仅在来源尺寸/修改时间仍匹配时持久化，防止换书后固化旧像素。
/// Persist asynchronous pixels only under their original source identity, never a replaced book's key.
void book_cover_fast_cache_write_checked(const char *path,const char *title,const char *author,book_fast_cover_key_t key,const uint8_t *pixels,bool edge,int64_t size,int64_t modified);

/// 62 B：一页 9 张已处理点阵的打包文件。热态一次 open/read 取代 9 次 FAT 事务。
/// 逐行存完整 fast 头（来源尺寸/时间、几何、对比度、相位）+ 像素校验和；任一字段不符即整页拒绝。
/// 62 B: one pack file per shelf page. A warm entry is one open/read instead of nine FAT
/// transactions. Every row keeps its full fast header (source identity, geometry, contrast,
/// phase) plus a payload checksum; a single mismatch rejects the whole page.
#define BOOK_COVER_PACK_SLOTS 9
typedef struct { uint8_t *bits; bool white_edge; } book_cover_pack_slot_t;
bool book_cover_pack_read(unsigned page, unsigned count,
                          const char *const paths[BOOK_COVER_PACK_SLOTS],
                          const char *const titles[BOOK_COVER_PACK_SLOTS],
                          const char *const authors[BOOK_COVER_PACK_SLOTS],
                          const book_fast_cover_key_t keys[BOOK_COVER_PACK_SLOTS],
                          book_cover_pack_slot_t slots[BOOK_COVER_PACK_SLOTS],
                          unsigned *bytes_out);
bool book_cover_pack_write(unsigned page, unsigned count,
                           const char *const paths[BOOK_COVER_PACK_SLOTS],
                           const char *const titles[BOOK_COVER_PACK_SLOTS],
                           const char *const authors[BOOK_COVER_PACK_SLOTS],
                           const book_fast_cover_key_t keys[BOOK_COVER_PACK_SLOTS],
                           const book_cover_pack_slot_t slots[BOOK_COVER_PACK_SLOTS],
                           unsigned *bytes_out);
/// 打包文件是否存在（仅 stat，不读内容）。idle build 用它决定要不要动手。
/// Whether the pack exists (stat only, no payload read); the idle builder gates on it.
bool book_cover_pack_exists(unsigned page);
