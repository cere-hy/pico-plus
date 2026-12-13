/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：Sidecar（副文件）布局与写盘纪律。系统自建、用户零介入、可随时删。
 * English: Sidecar layout and write discipline. Built by the firmware, invisible to the
 * user, safe to delete at any time.
 *
 * 红线（52 批，永久）：
 *   1. 不许用户手动介入：拷贝、预处理、生成文件一律禁止；
 *   2. 系统后台写 SD 只许落在书旁 `书名.sdr/` 与设备级 `/sdcard/.pico/`；
 *   3. 用户资产（字体原件、书原件、词典、feed 产物、摘抄）零写入。
 *
 * 目录：
 *   /sdcard/Books/某书.epub
 *   /sdcard/Books/某书.sdr/fontcache.ttf      ← 可再生的字体副文件
 *   /sdcard/Books/某书.sdr/cover-176x240.bin  ← 可再生的封面缩略图
 *   /sdcard/.pico/covers/                     ← 设备级封面缓存（可清）
 *   /sdcard/.pico/cache/                      ← 索引等缓存（可清）
 *   /sdcard/.pico/user/excerpts.txt           ← 用户摘抄（一键清空不碰）
 *
 * 值钱的少量数据（进度）仍以 NVS 为主存储；`.sdr` 只放可再生批量数据与书签/摘要。
 * Precious small data (progress) stays in NVS; `.sdr` holds only rebuildable bulk data
 * plus bookmarks/notes.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define SIDECAR_DEVICE_DIR   "/sdcard/.pico"
#define SIDECAR_CACHE_DIR    "/sdcard/.pico/cache"
#define SIDECAR_COVERS_DIR   "/sdcard/.pico/covers"
#define SIDECAR_USER_DIR     "/sdcard/.pico/user"
#define SIDECAR_LEGACY_DIR   "/sdcard/.readpico"
#define SIDECAR_FONTCACHE    "fontcache.ttf"
/* 59 批：本书上一次退出时用的阅读字体（两行 tag=/path=，tag 对不上即作废）。
 * 59: the reading face this book last exited with; the tag line invalidates stale records. */
#define SIDECAR_FONT_MEMO    "font.id"
/* 60 批：书内首屏/插图解码结果的磁盘侧缓存（书旁 `<stem>.sdr/thumb.bin`）。
 * 60: on-disk cache of the decoded inline illustration, keyed by book tag + page. */
#define SIDECAR_INLINE_THUMB "thumb.bin"
#define SIDECAR_SDR_LIMIT    64

/// 书的副文件目录：`<dir>/<stem>.sdr`。非 .epub/.txt 返回 false。
/// Sidecar directory of one book; false for anything that is not .epub/.txt.
bool sidecar_book_dir(const char* book_path, char* out, size_t cap);

/// 副文件目录内的一个文件：`<dir>/<stem>.sdr/<name>`。
/// One file inside the book's sidecar directory.
bool sidecar_book_file(const char* book_path, const char* name, char* out, size_t cap);

/// 写路径白名单：只允许 `/sdcard/.pico/` 与路径中含 `*.sdr` 段的位置。
/// Write whitelist: only `/sdcard/.pico/` and paths carrying a `*.sdr` segment.
bool sidecar_write_allowed(const char* path);

/// 建好 `.pico` 三件套；可重复调用。
/// Create the three `.pico` directories; idempotent.
void sidecar_env_ready(void);

/// 原子写：同目录 `<final>.tmp` 打开；commit 先 fsync 再 rename（掉电不留半文件）。
/// Atomic write: open `<final>.tmp` in the same directory; commit fsyncs then renames.
FILE* sidecar_atomic_begin(const char* final_path, char* tmp, size_t cap);
bool sidecar_atomic_commit(FILE* file, const char* final_path, const char* tmp);
void sidecar_atomic_abort(FILE* file, const char* tmp);

/// 翻页让位：阅读请求到达时置位，后台任务在章/块边界检查并暂停。
/// Page-turn yield: the reader raises it; background work checks it at chapter/block
/// boundaries and steps aside.
void sidecar_yield_request(const char* why);
bool sidecar_yield_pending(void);
void sidecar_yield_finish(void);

/// `.sdr` 使用时间刷新与 64 个上限的 LRU 清理。
/// Touch a sidecar's use time and trim a library to the 64-directory cap.
void sidecar_lru_touch(const char* sdr_dir);
int sidecar_lru_trim(const char* books_root);

/// 孤儿 GC：扫描书库，`.sdr` 无对应 .epub/.txt 即删。返回删除个数。
/// Orphan GC: delete sidecars with no matching book. Returns the number removed.
int sidecar_gc(const char* books_root);

/// 删书统一清理：`.sdr` 树 + NVS 进度 + 旧旁挂文件。任何一步失败不掩盖其它步骤。
/// Unified delete: sidecar tree, NVS progress, legacy side files.
void sidecar_remove_for_book(const char* book_path);

/// 一键清空：只清可再生缓存（`.pico/cache`、`.pico/covers`、各书 `.sdr` 的
/// fontcache/cover），不动摘抄与书签。返回估算释放字节。
/// Clear rebuildable caches only; excerpts and bookmarks are untouched.
uint64_t sidecar_clear_cache(const char* const* books_roots, int root_count);

/// 旧目录迁移：`.readpico/excerpts.txt` → `.pico/user/excerpts.txt`（复制一次，不删旧）。
/// Legacy migration: copy the excerpt book once, never deleting the old file.
void sidecar_migrate_legacy(void);

/// 目录树字节数（估算可释放空间）。
/// Estimated bytes under a directory tree.
uint64_t sidecar_dir_bytes(const char* path);

/// 源字体指纹：size、mtime、路径混合。生成端与装载端必须用同一实现。
/// Source face fingerprint over size, mtime and path; one implementation for both ends.
uint32_t sidecar_font_fp(const char* path);
