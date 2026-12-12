/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：封面 4bpp 缩略图副文件（书旁 `.sdr/cover-<w>x<h>.bin`）。
 * English: 4bpp cover thumbnails in the book's sidecar.
 *
 * 为什么 4bpp：书架一屏十几本，8bpp 每本 42 KB，4bpp 减半；四舍五入到 16 级灰度后
 * 与现有 dither 路径同源，观感差异留真机对比（52 批 B2 起步，不先定终稿）。
 * 4bpp halves the 42 KB per cover; the 16-level quantisation matches the existing dither
 * path, and the final level is decided on the device, not here.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BOOK_THUMB_MAGIC 0x50544331u   /* "PTC1" */

/// 读缩略图到连续的 w*h 灰度缓冲；元数据不匹配或文件缺失返回 false。
/// Read a thumbnail into a w*h gray buffer; false on mismatch or absence.
bool book_cover_thumb_read(const char* book_path, unsigned width, unsigned height,
                           uint64_t file_size, int64_t modified,
                           uint64_t path_hash, uint64_t text_hash, uint8_t* out);

/// 写缩略图（原子写，4bpp 打包）。失败不影响书架。
/// Write a thumbnail atomically (packed 4bpp); failure never blocks the shelf.
bool book_cover_thumb_write(const char* book_path, unsigned width, unsigned height,
                            uint64_t file_size, int64_t modified,
                            uint64_t path_hash, uint64_t text_hash, const uint8_t* gray);
