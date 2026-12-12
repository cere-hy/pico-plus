/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：固件内 TTF 子集生成器（纯逻辑，无 ESP 依赖，可宿主测试）。
 * English: In-firmware TrueType subsetter (pure logic, no ESP dependency, host-testable).
 *
 * 输入：源字体读回调 + 全书 BMP 码位位图（8 KB，0x0000..0xFFFF）。
 * 输出：一份合法 TTF：cmap/glyf/head/hhea/hmtx/loca/maxp/name/post + PICO 元数据表。
 *
 * 三条硬约束（52 批判据）：
 *   1. 复合字形引用闭包：组件漏一个就是花字，闭包不完整直接失败；
 *   2. gid 重排后组件 glyphIndex 全部改写，loca/hmtx/cmap 同步重写；
 *   3. 不搬 hinting 字节码也不需要：stb 以 NO_HINTING 等价方式取轮廓（51 批已证）。
 *      Hinting bytecode is not needed: stb outlines match NO_HINTING rendering.
 *
 * 源字体要求 TrueType 轮廓（glyf/loca）；CFF/OTTO 返回 false，调用方走纯内存池兜底。
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FONT_SUBSET_BMP_BYTES 8192u  /* 0x10000 位 / 8 */
#define FONT_SUBSET_META_LEN 32u
/* 53 批：PICO v2 追加 16 组字形样本，用来在装载端做“内容抽验”。
 * 指纹（size/mtime/path）只能识别“文件换了”，识别不了“同 size 同 mtime 桶内被覆盖”；
 * 样本比对的是源字体 loca 里的真实偏移与长度，挡住的是真正会出事的场景——供错字形。
 * PICO v2 appends 16 glyph samples for a content check on load: offset+length from the
 * source loca, which is what actually catches a same-size same-mtime swap. */
#define FONT_SUBSET_SAMPLES 16
#define FONT_SUBSET_META_V2_LEN (FONT_SUBSET_META_LEN + FONT_SUBSET_SAMPLES * 8u)

typedef struct {
    /// 从源字体 offset 读 len 字节，成功返回 0。/ Read len bytes; return 0 on success.
    int (*read)(void* ctx, uint32_t offset, void* dst, uint32_t len);
    void* (*alloc)(size_t size);
    void (*free)(void* ptr);
    void* ctx;
} font_subset_io_t;

typedef struct {
    uint32_t source_bytes;    ///< 源字体大小 / source font size
    uint32_t glyphs;          ///< 输出字形数（含 .notdef）/ output glyph count
    uint32_t mapped;          ///< cmap 命中码位数 / mapped code points
    uint32_t missing;         ///< 字体本身没有的码位 / code points absent from the face
    uint32_t composite;       ///< 复合字形个数 / composite glyphs
    uint32_t output_bytes;    ///< 输出 TTF 字节数 / output TTF size
    uint32_t charset_hash;    ///< 码位位图 FNV-1a / bitmap hash
    uint32_t glyf_bytes;      ///< 输出 glyf 字节数 / output glyf size
    uint32_t cap_bytes;       ///< 本次输出缓冲容量 / output buffer capacity
    uint32_t last_gid;        ///< 失败时正在处理的 gid / gid in flight on failure
    bool composite_closed;    ///< 闭包完整 / closure complete
    const char* error;        ///< 失败原因（静态串）/ failure reason (static string)
} font_subset_stats_t;

/// PICO 表内容：副文件身份。/ PICO table: sidecar identity.
typedef struct {
    uint32_t font_fp;      ///< 源字体指纹（size/mtime/path 混合）/ source face fingerprint
    uint32_t book_tag;     ///< 书名 stem FNV-1a / book stem hash
    uint32_t charset_hash; ///< 码位位图 hash / charset hash
    uint32_t source_bytes; ///< 源字体字节数 / source size
    uint16_t glyphs;       ///< 字形数 / glyph count
    uint16_t flags;        ///< bit0: long loca / bit0: long loca
} font_subset_meta_t;

/// PICO v2 的字形样本：源字体里的 gid、glyf 偏移、字节长度。
/// Glyph sample in PICO v2: source gid, glyf offset and byte length.
typedef struct {
    uint16_t old_gid;
    uint16_t len;
    uint32_t offset;
} font_subset_sample_t;

/// 生成子集。charset_bmp 为 8192 字节位图（bit = 码位）。
/// Build a subset from an 8 KB BMP bitmap. `out_cap` must fit the result.
bool font_subset_build(const font_subset_io_t* io, uint32_t source_bytes,
                       uint32_t book_tag, uint32_t font_fp,
                       const uint8_t charset_bmp[FONT_SUBSET_BMP_BYTES],
                       uint8_t* out, uint32_t out_cap, uint32_t* out_len,
                       font_subset_stats_t* stats);

/// 同上，每 200 个字形调一次 yield（可为 NULL）。用于后台让位 SD 总线。
/// Same as font_subset_build, calling `yield` every 200 glyphs (may be NULL).
bool font_subset_build_ex(const font_subset_io_t* io, uint32_t source_bytes,
                          uint32_t book_tag, uint32_t font_fp,
                          const uint8_t charset_bmp[FONT_SUBSET_BMP_BYTES],
                          uint8_t* out, uint32_t out_cap, uint32_t* out_len,
                          font_subset_stats_t* stats,
                          bool (*yield)(void* ctx), void* yield_ctx);

/// 读 TTF 的 PICO 表；不是副文件/损坏返回 false。
/// Read the PICO table; false when the file is not a sidecar or is damaged.
bool font_subset_read_meta(const font_subset_io_t* io, font_subset_meta_t* out);

/// 读 PICO v2 的字形样本。v1 副文件没有样本，返回 0（调用方按“无样本”处理）。
/// Read PICO v2 glyph samples; v1 sidecars have none and return 0.
int font_subset_read_samples(const font_subset_io_t* io,
                             font_subset_sample_t out[FONT_SUBSET_SAMPLES]);

/// 码位位图操作：置位/查询/哈希/是否为空。
/// Bitmap helpers: set, test, hash, empty check.
void font_subset_set(uint8_t bmp[FONT_SUBSET_BMP_BYTES], uint32_t cp);
bool font_subset_test(const uint8_t bmp[FONT_SUBSET_BMP_BYTES], uint32_t cp);
uint32_t font_subset_hash(const uint8_t bmp[FONT_SUBSET_BMP_BYTES]);
uint32_t font_subset_count(const uint8_t bmp[FONT_SUBSET_BMP_BYTES]);

/// 书名 stem 的 FNV-1a 低 32 位，与 app_book/tools/subset_font.py 同一算法。
/// FNV-1a low 32 bits of the book stem, identical to app_book and tools/subset_font.py.
uint32_t font_subset_book_tag(const char* stem);
