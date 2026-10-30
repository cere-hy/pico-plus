/* SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：excerpt_store 宿主桩里的 FATFS。故意做成「可注入故障」：目录不存在时
 * f_open 必失败、直到有人 f_mkdir；写/同步可单独置失败——细化账一.5 的 mkdir 防暴
 * 与「失败保留队列」这两条纪律靠它取证。
 * English: FATFS for the excerpt_store host stubs, built to inject faults: f_open fails
 * while the directory is missing and only succeeds after an f_mkdir; writes and syncs
 * can fail independently - this is what proves the mkdir-first retry rule and the
 * "a failure keeps the entry queued" rule.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FR_OK 0
#define FA_WRITE 0x01
#define FA_OPEN_APPEND 0x02

typedef int FRESULT;
typedef unsigned UINT;
typedef struct { int open; } FIL;

// 注入口 / injection knobs
extern bool test_dir_missing;   ///< 目录不存在（f_open 失败直到 mkdir）/ dir absent until mkdir
extern bool test_write_fail;    ///< f_write 失败 / f_write fails
extern bool test_sync_fail;     ///< f_sync 失败 / f_sync fails
extern int test_mkdir_calls;    ///< mkdir 调用次数 / mkdir call count
extern int test_write_calls;    ///< 落盘次数 / write count
extern char test_fs_buf[16384]; ///< 落盘内容 / everything written
extern size_t test_fs_len;

int f_mkdir(const char *path);
int f_open(FIL *f, const char *path, int mode);
int f_write(FIL *f, const void *buf, UINT want, UINT *written);
int f_sync(FIL *f);
int f_close(FIL *f);
