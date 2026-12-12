/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：开书后后台统计全书字符集，生成书旁 `.sdr/fontcache.ttf`。
 * English: After a book opens, scan its full character set in the background and build
 * `<book>.sdr/fontcache.ttf`.
 *
 * 预期管理：首次开书不承诺快于现状（IO 守恒）；生成发生在首屏之后，翻页请求到达
 * 即让位。收益从第二次开书起兑现——那时副文件已在，首屏之后整表映射、全书零 IO。
 * First open is not promised faster (IO is conserved); generation runs after the first
 * screen and yields to page turns. The gain starts on the second open.
 */
#pragma once

#include <stdbool.h>

/// 启动一次生成（同一时间只有一个）。font_path 必须是 SD 上的 TTF；内建直接跳过。
/// Start one build (at most one at a time); a builtin face is skipped.
void book_sidecar_start(const char* book_path, const char* font_path);

/// 请求停止并等待任务退出（关书/换书/离开阅读页）。最多等 2 秒。
/// Stop and wait up to 2 s (book close, book switch, leaving the reader).
void book_sidecar_stop(void);

/// 是否仍在生成。/ Whether a build is still running.
bool book_sidecar_running(void);
