/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：框选状态机实现；只在字节区间上做区间运算，见头文件的不变量。
 * English: Implementation of the box-selection state machine; interval arithmetic over
 * byte offsets only, see the invariants in the header.
 */
#include "book_select.h"

#include <string.h>

static int64_t deadline_from(int64_t now_ms) {
    return now_ms + (int64_t)BOX_SELECT_TIMEOUT_MS;
}

void box_select_begin(box_selection_t *sel, size_t page, int64_t now_ms) {
    if (!sel) return;
    memset(sel, 0, sizeof(*sel));
    sel->state = BOX_STATE_ARM;
    sel->page = page;
    sel->deadline_ms = deadline_from(now_ms);
}

bool box_select_tap(box_selection_t *sel, size_t ws, size_t we, int64_t now_ms) {
    if (!sel || we <= ws) return false;              // 空区间或无命中：不改状态 / empty span, state kept
    if (sel->state == BOX_STATE_ARM) {
        sel->anchor_ws = ws;
        sel->anchor_we = we;
        sel->off_start = ws;
        sel->off_end = we;
        sel->state = BOX_STATE_TAIL;
        sel->deadline_ms = deadline_from(now_ms);
        return true;
    }
    if (sel->state == BOX_STATE_TAIL) {
        // 反向选（尾点在锚前，含完全重叠）→ 交换；否则与锚取并集。
        // A tail before the anchor (overlap included) swaps; otherwise union with the anchor.
        if (we <= sel->anchor_ws) {
            sel->off_start = ws;
            sel->off_end = sel->anchor_we;
        } else {
            sel->off_start = sel->anchor_ws;
            sel->off_end = we > sel->anchor_we ? we : sel->anchor_we;
        }
        sel->state = BOX_STATE_READY;
        sel->deadline_ms = deadline_from(now_ms);
        return true;
    }
    // READY 之后再点：不重开选区（动作栏已接管），保持原选区。
    // A tap after READY does not restart the range: the action bar owns the screen now.
    return false;
}

bool box_select_expired(box_selection_t *sel, int64_t now_ms) {
    if (!sel || !box_select_active(sel)) return false;
    if (!sel->deadline_ms || now_ms < sel->deadline_ms) return false;
    box_select_cancel(sel);
    return true;
}

void box_select_cancel(box_selection_t *sel) {
    if (!sel) return;
    memset(sel, 0, sizeof(*sel));
    sel->state = BOX_STATE_OFF;
}

bool box_select_active(const box_selection_t *sel) {
    return sel && sel->state != BOX_STATE_OFF;
}

bool box_select_ready(const box_selection_t *sel) {
    return sel && sel->state == BOX_STATE_READY;
}

size_t box_select_length(const box_selection_t *sel) {
    if (!box_select_ready(sel)) return 0;
    return sel->off_end > sel->off_start ? sel->off_end - sel->off_start : 0;
}

size_t box_select_copy_text(const box_selection_t *sel, const char *text, size_t text_len,
                            char *buf, size_t cap) {
    size_t n = box_select_length(sel);
    if (!text || !buf || !n || !cap) return 0;
    if (sel->off_end > text_len) return 0;            // 区间越界：宁可不拷 / refuse rather than clip
    if (n + 1 > cap) return 0;                        // 装不下（含 NUL）：不写半截 / need room for NUL
    memcpy(buf, text + sel->off_start, n);
    buf[n] = '\0';
    return n;
}
