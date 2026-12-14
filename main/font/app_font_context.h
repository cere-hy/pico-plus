/*
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：系统与阅读使用独立保存的字体；页面边界切换活动字形。
 * English: System and reader fonts persist separately; page boundaries switch the active face.
 */
#pragma once
#include <stdbool.h>
#include "ttf_font.h"

typedef struct {
    char path[TTF_FONT_PATH_MAX];
    bool reading;
} app_lock_font_t;
/// 票根与书架拼贴暂用系统字体；先收齐字体预渲染，解锁后恢复原字体上下文。
/// Temporarily use the system face for tickets and library collages; join page preparation first and restore the context after waking.
void app_font_begin_lock(app_lock_font_t *saved);
void app_font_end_lock(const app_lock_font_t *saved);

bool app_font_activate_system(void);
/// 64 B3：固定内建字体（传输模式页面用），不读取/不加载用户 SD 字库。
/// 64 B3: pin the built-in face (transfer-mode pages), never touching saved SD fonts.
bool app_font_activate_builtin(void);
bool app_font_activate_reading(void);
/// 59 批（书籍字体记忆）：按**指定路径**激活阅读字体，不改全局设置。
/// 返回 false 表示这个字体不可用（文件缺失/打不开），已回退内置字体，调用方负责提示一次。
/// 59 (per-book font memory): activate a reading face by explicit path without touching the
/// saved setting. false means the face was unusable and the built-in face is active instead.
bool app_font_activate_reading_path(const char *path);
bool app_font_retry_active(void);
