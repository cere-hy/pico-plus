/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：box_select 宿主测试——纯区间逻辑，无桩、无屏幕、无排版。
 * English: host test for box_select — pure interval logic, no stubs, no screen, no layout.
 */
#include <stdio.h>
#include <string.h>

#include "book_select.h"

static int s_fail;

#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            printf("FAIL: ");                             \
            printf(__VA_ARGS__);                          \
            printf("  (%s:%d)\n", __FILE__, __LINE__);    \
            ++s_fail;                                     \
        }                                                 \
    } while (0)

static void test_enter_and_wait(void) {
    box_selection_t sel;
    box_select_begin(&sel, 7, 1000);
    CHECK(box_select_active(&sel), "begin makes the mode active");
    CHECK(!box_select_ready(&sel), "begin is not a finished range");
    CHECK(sel.page == 7, "page is remembered");
    CHECK(box_select_length(&sel) == 0, "no range before the tail tap");

    // 首点只定锚，不产生完成态。
    CHECK(box_select_tap(&sel, 100, 103, 1500), "head tap accepted");
    CHECK(box_select_active(&sel), "still active after the head tap");
    CHECK(!box_select_ready(&sel), "E-R2: head only is not ready");
    CHECK(sel.off_start == 100 && sel.off_end == 103, "the head word is held as the anchor");
    char pre[8];
    CHECK(box_select_copy_text(&sel, "aaaaaaaaaa", 10, pre, sizeof(pre)) == 0,
          "a provisional range (head only) refuses to copy");
}

static void test_reverse_selection(void) {
    box_selection_t sel;
    box_select_begin(&sel, 3, 0);
    box_select_tap(&sel, 300, 303, 10);   // 先点第 3 行
    CHECK(box_select_tap(&sel, 100, 103, 20), "tail before the anchor is accepted");
    CHECK(box_select_ready(&sel), "E-R1: reverse selection completes");
    CHECK(sel.off_start == 100 && sel.off_end == 303,
          "E-R1: range becomes [100,303), got [%u,%u)", (unsigned)sel.off_start,
          (unsigned)sel.off_end);
}

static void test_same_word_twice(void) {
    box_selection_t sel;
    box_select_begin(&sel, 1, 0);
    box_select_tap(&sel, 500, 505, 0);
    CHECK(box_select_tap(&sel, 500, 505, 5), "E-R4: tapping the same word again is accepted");
    CHECK(box_select_ready(&sel), "E-R4: same word completes a single-word range");
    CHECK(sel.off_start == 500 && sel.off_end == 505, "E-R4: range stays the word itself");
}

static void test_forward_union(void) {
    box_selection_t sel;
    box_select_begin(&sel, 1, 0);
    box_select_tap(&sel, 100, 104, 0);
    CHECK(box_select_tap(&sel, 200, 206, 5), "tail after the anchor is accepted");
    CHECK(sel.off_start == 100 && sel.off_end == 206, "forward range unions to [100,206)");
}

static void test_timeout(void) {
    box_selection_t sel;
    box_select_begin(&sel, 1, 1000);
    CHECK(!box_select_expired(&sel, 1000 + BOX_SELECT_TIMEOUT_MS - 1), "not expired before the deadline");
    CHECK(box_select_expired(&sel, 1000 + BOX_SELECT_TIMEOUT_MS), "E-R3: expires exactly at the deadline");
    CHECK(!box_select_active(&sel), "E-R3: expiry drops the mode");
    CHECK(sel.off_start == 0 && sel.off_end == 0, "E-R3: expiry clears the range");

    // 每次有效点按重置计时：首点后再等 29.9 s 仍不超时。
    box_select_begin(&sel, 1, 0);
    box_select_tap(&sel, 10, 12, 0);
    CHECK(!box_select_expired(&sel, BOX_SELECT_TIMEOUT_MS - 1), "head tap restarts the deadline");
}

static void test_copy_text(void) {
    box_selection_t sel;
    const char *text = "Hello 世界, box selection.";
    box_select_begin(&sel, 1, 0);
    box_select_tap(&sel, 6, 12, 0);    // "世界" (6..12)
    box_select_tap(&sel, 6, 12, 1);
    char buf[32];
    memset(buf, 0x7f, sizeof(buf));
    size_t n = box_select_copy_text(&sel, text, strlen(text), buf, sizeof(buf));
    CHECK(n == 6, "copies the exact UTF-8 byte count, got %u", (unsigned)n);
    CHECK(strcmp(buf, "世界") == 0, "copies the selected text verbatim, got %s", buf);

    // 容量不足：一个字都不写，绝不给半截。
    char small[4];
    memset(small, 0x7f, sizeof(small));
    CHECK(box_select_copy_text(&sel, text, strlen(text), small, sizeof(small)) == 0,
          "short cap refuses instead of clipping");
    CHECK((unsigned char)small[0] == 0x7f, "short cap leaves the buffer untouched");

    // 区间越界：拒绝。
    CHECK(box_select_copy_text(&sel, text, 3, buf, sizeof(buf)) == 0, "out-of-range selection refuses");
}

static void test_cancel(void) {
    box_selection_t sel;
    box_select_begin(&sel, 1, 0);
    box_select_tap(&sel, 10, 14, 0);
    box_select_cancel(&sel);
    CHECK(!box_select_active(&sel), "cancel leaves the mode");
    box_select_cancel(&sel);
    CHECK(!box_select_active(&sel), "cancel is idempotent");

    // 未进入时点按无效（不凭空造出选区）。
    box_selection_t idle;
    memset(&idle, 0, sizeof(idle));
    CHECK(!box_select_tap(&idle, 1, 2, 0), "tap while OFF is ignored");
    CHECK(!box_select_active(&idle), "tap while OFF keeps it OFF");
}

static void test_zero_span(void) {
    box_selection_t sel;
    box_select_begin(&sel, 1, 0);
    CHECK(!box_select_tap(&sel, 50, 50, 0), "empty span (miss) is rejected");
    CHECK(sel.state == BOX_STATE_ARM, "a miss keeps waiting for the head tap");
}

int main(void) {
    test_enter_and_wait();
    test_reverse_selection();
    test_same_word_twice();
    test_forward_union();
    test_timeout();
    test_copy_text();
    test_cancel();
    test_zero_span();
    if (s_fail) {
        printf("BOXSEL_FAIL: %d check(s) failed\n", s_fail);
        return 1;
    }
    printf("BOXSEL_PASS\n");
    return 0;
}
