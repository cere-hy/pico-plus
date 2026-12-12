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

/// 生成子集。charset_bmp 为 8192 字节位图（bit = 码位）。
/// Build a subset from an 8 KB BMP bitmap. `out_cap` must fit the result.
bool font_subset_build(const font_subset_io_t* io, uint32_t source_bytes,
                       uint32_t book_tag, uint32_t font_fp,
                       const uint8_t charset_bmp[FONT_SUBSET_BMP_BYTES],
                       uint8_t* out, uint32_t out_cap, uint32_t* out_len,
                       font_subset_stats_t* stats);

/// 读 TTF 的 PICO 表；不是副文件/损坏返回 false。
/// Read the PICO table; false when the file is not a sidecar or is damaged.
bool font_subset_read_meta(const font_subset_io_t* io, font_subset_meta_t* out);

/// 码位位图操作：置位/查询/哈希/是否为空。
/// Bitmap helpers: set, test, hash, empty check.
void font_subset_set(uint8_t bmp[FONT_SUBSET_BMP_BYTES], uint32_t cp);
bool font_subset_test(const uint8_t bmp[FONT_SUBSET_BMP_BYTES], uint32_t cp);
uint32_t font_subset_hash(const uint8_t bmp[FONT_SUBSET_BMP_BYTES]);
uint32_t font_subset_count(const uint8_t bmp[FONT_SUBSET_BMP_BYTES]);

/// 书名 stem 的 FNV-1a 低 32 位，与 app_book/tools/subset_font.py 同一算法。
/// FNV-1a low 32 bits of the book stem, identical to app_book and tools/subset_font.py.
uint32_t font_subset_book_tag(const char* stem);
