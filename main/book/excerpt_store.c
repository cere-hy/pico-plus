/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：摘抄落盘实现（S26-1）。纪律见头文件；这里只说两件实现层面的事：
 * English: excerpt storage (S26-1). Discipline is in the header; two implementation notes:
 *   · 队列条目存的是**格式化后的整行**（PSRAM，每条 EXCERPT_LINE_MAX 字节）。队列
 *     深度 10，PSRAM 常量占用 ≈10 KB（台账已记）。
 *     Each queued item is the formatted line (PSRAM, EXCERPT_LINE_MAX bytes each); ten
 *     slots cost about 10 KB of PSRAM (logged in the budget ledger).
 *   · 落盘失败**不重试到底**：一次 tick 只试一次，失败把条目留在队首，下一次家务片
 *     再试（每次都从 f_mkdir 开始）。这样失败既不阻塞 UI，也不会在拔卡时把主循环
 *     钉死在重试里。
 *     A failed flush retries once per tick only: the entry stays at the head and the next
 *     slot tries again (always from f_mkdir). Failures never block the UI or pin the loop.
 */
#include "excerpt_store.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "ff.h"

static const char *TAG = "excerpt";

// 单行上限的静态账：书名 + 前缀 + 正文 + 截断标记 + 换行，必须恒 <1,024。
// Static budget: title + prefix + text + truncation marker + newline must stay < 1,024.
// 前缀形如 "[书名]\tp=4294967295\tt=4294967295\t" ≈ 34 + 160 + 尾部。
// The prefix looks like "[title]\tp=4294967295\tt=4294967295\t": about 34 + 160 + tail.
_Static_assert(EXCERPT_TITLE_MAX + EXCERPT_TEXT_MAX + 64u <= EXCERPT_LINE_MAX,
               "S26-1: one excerpt line must always fit EXCERPT_LINE_MAX");

typedef struct {
    char *line;    ///< PSRAM 上的整行 / the whole line, in PSRAM
    size_t len;    ///< 行字节数（不含结尾 0）/ bytes, NUL excluded
} excerpt_item_t;

static excerpt_item_t s_q[EXCERPT_QUEUE_MAX];
static unsigned s_head;                  ///< 队首 / head slot
static unsigned s_count;                 ///< 积压条数 / queued entries
static bool s_saved_latch;               ///< 「已存 ✓」待取 / "saved" pending pickup
static uint32_t s_ready_at_ms;           ///< 让行窗口结束时刻；0 = 立即可落 / yield end; 0 = ready now
static uint32_t s_boot_seq;              ///< 当次开机序号（unix_now==0 时用）/ per-boot sequence

/// UTF-8 安全截断：回退到字符边界，绝不在 continuation byte 上切断（细化账 7 同源纪律）。
/// UTF-8-safe truncation: back off to a char boundary so we never cut inside a sequence.
///
/// 只需回退续字节：循环停下时 s[i] 必是 ASCII 或首字节（若是续字节，循环还会再退一格），
/// 而 [0,i) 因此全是完整序列。S26-1 变异 M108 曾在这里多写一段「若前一个字节是首字节
/// 则再退一格」的判断——那段条件恒假（s[i-1] 是首字节 ⟹ s[i] 是续字节 ⟹ 循环不会停），
/// 是死代码，已删。变异存活一次，换掉一段死代码，值。
/// Backing off continuation bytes is enough: when the loop stops, s[i] is ASCII or a lead
/// byte (a continuation byte would have made it step back once more), so [0,i) is a whole
/// number of characters. Mutation M108 once added a "step back again if the previous byte
/// is a lead byte" clause here; that condition can never hold (s[i-1] being a lead byte
/// implies s[i] is a continuation, so the loop would not have stopped). Dead code, removed.
static size_t utf8_cut(const char *s, size_t n) {
    if (n == 0) return 0;
    size_t i = n;
    while (i > 0 && ((unsigned char)s[i] & 0xC0u) == 0x80u) --i; // 回退过所有续字节 / skip continuation bytes
    return i;
}

/// 按上限拷贝并按需打 `[截]`。返回写入字节数。/ Copy up to cap, marking truncation.
static size_t copy_capped(char *dst, size_t cap, const char *src) {
    const size_t src_len = src ? strlen(src) : 0u;
    if (src_len <= cap) {
        if (src_len) memcpy(dst, src, src_len);
        return src_len;
    }
    // 预留 `[截]`（5 字节）/ reserve room for the marker
    const size_t room = (cap > 5u) ? cap - 5u : 0u;
    const size_t n = utf8_cut(src, room);
    memcpy(dst, src, n);
    memcpy(dst + n, "[截]", 5);
    return n + 5;
}

void excerpt_store_reset(void) {
    for (unsigned i = 0; i < EXCERPT_QUEUE_MAX; ++i) {
        if (s_q[i].line) { heap_caps_free(s_q[i].line); s_q[i].line = NULL; }
        s_q[i].len = 0;
    }
    s_head = s_count = 0;
    s_saved_latch = false;
    s_ready_at_ms = 0;
}

unsigned excerpt_store_pending(void) { return s_count; }

bool excerpt_store_take_saved(void) {
    const bool v = s_saved_latch;
    s_saved_latch = false;
    return v;
}

void excerpt_store_notify_mounted(uint32_t now_ms) {
    s_ready_at_ms = now_ms + EXCERPT_MOUNT_YIELD_MS; // 让行 5 s / yield for five seconds
}

excerpt_status_t excerpt_store_enqueue(const char *book, size_t page, uint32_t unix_now,
                                       const char *text, bool *truncated) {
    if (truncated) *truncated = false;
    if (!text || !*text) return EXCERPT_EMPTY;
    if (s_count >= EXCERPT_QUEUE_MAX) {
        // 拒新，不丢旧（细化账 1）。/ Refuse the new one; keep every old one.
        ESP_LOGW(TAG, "queue full (%u): refusing the new excerpt", (unsigned)s_count);
        return EXCERPT_FULL;
    }

    char *line = (char *)heap_caps_malloc(EXCERPT_LINE_MAX, MALLOC_CAP_SPIRAM);
    if (!line) {
        ESP_LOGW(TAG, "no PSRAM for the excerpt line");
        return EXCERPT_NO_MEM;
    }

    size_t at = 0;
    line[at++] = '[';
    const size_t title = copy_capped(line + at, EXCERPT_TITLE_MAX, book ? book : "未知");
    at += title;
    at += (size_t)snprintf(line + at, EXCERPT_LINE_MAX - at, "]\tp=%u\t", (unsigned)page);
    if (unix_now) {
        at += (size_t)snprintf(line + at, EXCERPT_LINE_MAX - at, "t=%u\t", (unsigned)unix_now);
    } else {
        at += (size_t)snprintf(line + at, EXCERPT_LINE_MAX - at, "#%u\t", (unsigned)(++s_boot_seq));
    }

    const size_t room = EXCERPT_LINE_MAX - at - 2u; // 正文 + 换行 + 结尾 0 / text + newline + NUL
    const size_t cap = room < EXCERPT_TEXT_MAX ? room : EXCERPT_TEXT_MAX;
    const size_t text_len = strlen(text);
    if (text_len > cap && truncated) *truncated = true;
    const size_t body = copy_capped(line + at, cap, text);
    at += body;
    line[at++] = '\n';
    line[at] = '\0';

    const unsigned slot = (s_head + s_count) % EXCERPT_QUEUE_MAX;
    s_q[slot].line = line;
    s_q[slot].len = at;
    ++s_count;
    return EXCERPT_OK;
}

excerpt_flush_t excerpt_store_tick(uint32_t now_ms) {
    if (s_count == 0) return EXCERPT_FLUSH_IDLE;
    if (s_ready_at_ms && now_ms < s_ready_at_ms) return EXCERPT_FLUSH_YIELD;

    const excerpt_item_t *it = &s_q[s_head];
    FIL f;
    // 细化账一.5：重试第一步恒为 mkdir，目录被删也能自愈。
    // Item one point five: every retry starts with mkdir, so a deleted dir self-heals.
    f_mkdir(EXCERPT_DIR);
    if (f_open(&f, EXCERPT_PATH, FA_WRITE | FA_OPEN_APPEND) != FR_OK) {
        ESP_LOGW(TAG, "open failed, keeping %u queued", s_count);
        return EXCERPT_FLUSH_FAILED;
    }
    UINT written = 0;
    const FRESULT wr = f_write(&f, it->line, (UINT)it->len, &written);
    const FRESULT sy = (wr == FR_OK) ? f_sync(&f) : (FRESULT)wr;
    f_close(&f);

    if (sy != FR_OK || written != (UINT)it->len) {
        ESP_LOGW(TAG, "write/sync failed (%d), keeping %u queued", (int)sy, s_count);
        return EXCERPT_FLUSH_FAILED;
    }

    heap_caps_free(s_q[s_head].line);
    s_q[s_head].line = NULL;
    s_q[s_head].len = 0;
    s_head = (s_head + 1u) % EXCERPT_QUEUE_MAX;
    --s_count;
    s_saved_latch = true; // 「已存 ✓」的唯一来源 / the only source of "saved"
    return EXCERPT_FLUSH_OK;
}
