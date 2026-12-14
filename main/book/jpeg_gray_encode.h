/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * 63 批：单通道 baseline JPEG 编码器。
 * Batch 63: single-channel baseline JPEG encoder.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/// 把 8 位灰度 `gray[w*h]` 编成 baseline JPEG（4:0:0、标准亮度量化表与霍夫曼表、
/// 质量固定 75），写入调用方提供的 `out`。返回写入字节数；0 = 参数非法或缓冲不足。
///
/// 为什么是灰度：阅读页插图与书架封面在解码后本来就是 8 位灰阶，没有颜色信息可丢，
/// 4:0:0 比 4:2:0 更小也更准。为什么是 baseline：`esp_jpeg` 只能硬解 baseline，
/// 渐进式（SOF=0xC2）必须走 1.8 s 的软解——这正是要绕开的路径。
///
/// Encode 8-bit gray `gray[w*h]` into a baseline JPEG (4:0:0, standard luminance
/// quantisation and Huffman tables, quality pinned at 75) into the caller's `out`.
/// Returns bytes written; 0 means bad arguments or insufficient buffer.
///
/// Gray because both the reader illustration and the cover are 8-bit gray after decode,
/// so 4:0:0 loses nothing and beats 4:2:0. Baseline because `esp_jpeg` only hardware-
/// decodes baseline; a progressive (SOF=0xC2) frame must take the 1.8 s software path,
/// which is exactly what this copy exists to avoid.
size_t jpeg_gray_encode(const uint8_t *gray, unsigned w, unsigned h,
                        uint8_t *out, size_t out_cap);
