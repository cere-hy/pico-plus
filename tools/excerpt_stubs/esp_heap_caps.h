/* SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：PSRAM 分配桩，带申请失败注入（细化账 2 的取证口）与泄漏计数（入队/释放必须配平）。
 * English: PSRAM allocator stub with failure injection (evidence for item two) and a leak
 * counter (every enqueue must be matched by a free).
 */
#pragma once
#include <stdlib.h>

#define MALLOC_CAP_SPIRAM 4
#define MALLOC_CAP_INTERNAL 1

extern bool test_psram_fail;   ///< 下一次申请返回 NULL / next allocation returns NULL
extern int test_psram_live;    ///< 在分配块数 / live allocations

static inline void *heap_caps_malloc(size_t n, int caps) {
    (void)caps;
    if (test_psram_fail) return NULL;
    void *p = malloc(n);
    if (p) ++test_psram_live;
    return p;
}
static inline void heap_caps_free(void *p) {
    if (p) { --test_psram_live; free(p); }
}
