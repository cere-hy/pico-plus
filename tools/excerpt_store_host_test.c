/*
 * 中文：S26-1 摘抄落盘宿主测试。纪律逐一取证，不做「看起来通过」。
 * English: S26-1 host tests for excerpt storage; each discipline gets real evidence.
 *
 * 覆盖 / Coverage:
 *   1. 拒新不丢旧（队列满 + 11 连摘）/ refuse-new with 11 straight excerpts
 *   2. PSRAM 申请失败 = 拒新 + 按钮可正确 EXIT / allocation failure refuses
 *   3. UTF-8 四组边界（中文 3B、emoji 4B、混排、正好卡边界）/ boundary cases
 *   4. 目录缺失 → 首次冲账靠 f_mkdir 自愈 / missing dir self-heals via mkdir
 *   5. 写/同步失败 → 条目保留、不假亮「已存」/ failures keep the entry, no fake "saved"
 *   6. 挂载让行窗口（5 s 内不落）/ mount yield window
 *   7. 单家务片至多落一条 / at most one entry per slot
 *   8. 无内存泄漏（入队/落盘配平）/ no leaks
 *   9. 单行恒 ≤1,024B（长书名 + 长正文）/ the line always fits
 */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "excerpt_store.h"
#include "esp_heap_caps.h"
#include "ff.h"

// 常量冻结（防靶点漂移：用例若用宏写循环，宏一改用例跟着漂，变异就看不见）。
// Frozen constants: writing the loop with the macro makes the test drift with the mutation.
_Static_assert(EXCERPT_QUEUE_MAX == 10u, "S26-1 frozen: the queue holds ten excerpts");
_Static_assert(EXCERPT_TITLE_MAX == 160u, "S26-1 frozen: the title caps at 160 B");
_Static_assert(EXCERPT_TEXT_MAX == 700u, "S26-1 frozen: the text caps at 700 B");
_Static_assert(EXCERPT_LINE_MAX == 1024u, "S26-1 frozen: one line caps at 1,024 B");

// ---- 桩状态 / stub state ----------------------------------------------------
bool test_dir_missing = true; // 起始无目录：逼出 mkdir 先手 / start without the dir
bool test_write_fail;
bool test_sync_fail;
bool test_psram_fail;
int test_mkdir_calls, test_write_calls, test_psram_live;
int test_log_w, test_log_e;
char test_fs_buf[16384];
size_t test_fs_len;

int f_mkdir(const char *path) {
    (void)path;
    ++test_mkdir_calls;
    test_dir_missing = false;
    return FR_OK;
}
int f_open(FIL *f, const char *path, int mode) {
    (void)path;
    assert((mode & FA_OPEN_APPEND) && "追加写，不许覆盖 / must append, never truncate");
    if (test_dir_missing) return 1;
    f->open = 1;
    return FR_OK;
}
int f_write(FIL *f, const void *buf, UINT want, UINT *written) {
    assert(f->open);
    if (test_write_fail) { *written = 0; return 1; }
    if (test_fs_len + want < sizeof(test_fs_buf)) {
        memcpy(test_fs_buf + test_fs_len, buf, want);
        test_fs_len += want;
    }
    *written = want;
    ++test_write_calls;
    return FR_OK;
}
int f_sync(FIL *f) { (void)f; return test_sync_fail ? 1 : FR_OK; }
int f_close(FIL *f) { f->open = 0; return FR_OK; }

/// 整行 UTF-8 合法性：不许有孤立续字节、不许有被砍断的多字节序列。
/// Whole-line UTF-8 validity: no orphan continuation bytes, no truncated sequences.
static bool valid_utf8(const char *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        const unsigned char c = (unsigned char)s[i];
        unsigned need;
        if (c < 0x80u) { ++i; continue; }
        else if ((c & 0xE0u) == 0xC0u) need = 2;
        else if ((c & 0xF0u) == 0xE0u) need = 3;
        else if ((c & 0xF8u) == 0xF0u) need = 4;
        else return false; // 续字节开头或非法首字节 / a stray continuation or a bad lead byte
        if (i + need > n) return false; // 被砍断 / truncated
        for (unsigned k = 1; k < need; ++k) {
            if (((unsigned char)s[i + k] & 0xC0u) != 0x80u) return false;
        }
        i += need;
    }
    return true;
}

// ---- 用例 / cases ------------------------------------------------------------
static void reset_all(void) {
    excerpt_store_reset();
    test_dir_missing = true; test_write_fail = test_sync_fail = test_psram_fail = false;
    test_mkdir_calls = test_write_calls = 0;
    test_log_w = test_log_e = 0;
    test_fs_len = 0;
    memset(test_fs_buf, 0, sizeof(test_fs_buf));
}

static void case_refuse_new(void) {
    reset_all();
    for (unsigned i = 0; i < 10u; ++i) { // 字面 10，不用宏 / literal ten, not the macro
        assert(excerpt_store_enqueue("书", 1, 1000u + i, "摘抄", NULL) == EXCERPT_OK);
    }
    assert(excerpt_store_pending() == 10u);
    // 第 11 条：拒新 / the eleventh is refused
    assert(excerpt_store_enqueue("书", 2, 2000u, "第十一条", NULL) == EXCERPT_FULL);
    assert(excerpt_store_pending() == 10u); // 旧的十条一条不少 / nothing dropped
    assert(!excerpt_store_take_saved());   // 没落盘就不许亮勾 / no fake tick
    // 冲账后第十一条确实不在卡上 / the refused one never reaches the card
    for (unsigned i = 0; i < 10u; ++i) assert(excerpt_store_tick(1000u) == EXCERPT_FLUSH_OK);
    assert(strstr(test_fs_buf, "第十一条") == NULL);
    assert(strstr(test_fs_buf, "#") == NULL);            // 有时间戳时不该出现序号 / no seq when time is known
    assert(test_psram_live == 0);                        // 无泄漏 / no leak
    printf("  case_refuse_new ok\n");
}

static void case_no_mem(void) {
    reset_all();
    test_psram_fail = true;
    assert(excerpt_store_enqueue("书", 1, 1u, "内容", NULL) == EXCERPT_NO_MEM);
    assert(excerpt_store_pending() == 0);
    assert(!excerpt_store_take_saved());
    test_psram_fail = false;
    assert(excerpt_store_enqueue("书", 1, 1u, "内容", NULL) == EXCERPT_OK);
    printf("  case_no_mem ok\n");
}

static void case_utf8_boundaries(void) {
    reset_all();
    // 3 字节汉字卡在边界 / a 3-byte CJK char straddling the cap
    char big[4096];
    for (size_t i = 0; i + 3 < sizeof(big) - 1; i += 3) memcpy(big + i, "中", 3);
    big[sizeof(big) - 1] = 0;
    bool cut = false;
    assert(excerpt_store_enqueue("书", 1, 0u, big, &cut) == EXCERPT_OK);
    assert(cut);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    const char *line = test_fs_buf;
    assert(strstr(line, "[截]"));
    // 正文片段里不得出现被切开的续字节：截断标记前必须是完整字符
    // No orphan continuation byte before the marker.
    const char *mark = strstr(test_fs_buf, "[截]");
    assert(mark && mark > test_fs_buf);
    const char *nl1 = strchr(test_fs_buf, '\n');
    assert(nl1 && valid_utf8(test_fs_buf, (size_t)(nl1 - test_fs_buf))); // 整行合法 / whole line valid

    // 4 字节 emoji / 4-byte emoji
    reset_all();
    memset(big, 0, sizeof(big));
    for (size_t i = 0; i + 4 < sizeof(big) - 1; i += 4) memcpy(big + i, "\xF0\x9F\x98\x80", 4);
    cut = false;
    assert(excerpt_store_enqueue("书", 2, 0u, big, &cut) == EXCERPT_OK);
    assert(cut);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    mark = strstr(test_fs_buf, "[截]");
    assert(mark);
    const char *nl2 = strchr(test_fs_buf, '\n');
    assert(nl2 && valid_utf8(test_fs_buf, (size_t)(nl2 - test_fs_buf)));

    // 中英混排 + 正好等于上限 / mixed script, exactly at the cap
    reset_all();
    char exact[EXCERPT_TEXT_MAX + 1];
    memset(exact, 'a', sizeof(exact) - 1);
    exact[sizeof(exact) - 1] = 0;
    cut = false;
    assert(excerpt_store_enqueue("书", 3, 0u, exact, &cut) == EXCERPT_OK);
    assert(!cut); // 正好 699 + 结尾 0：不截 / exactly at the cap: no truncation
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    assert(strstr(test_fs_buf, "[截]") == NULL);

    // 混排：末尾放一个汉字，确保不把汉字切成两半 / mixed with a CJK char at the tail
    reset_all();
    memset(exact, 'b', sizeof(exact) - 4);
    memcpy(exact + sizeof(exact) - 4, "汉", 3);
    exact[sizeof(exact) - 1] = 0;
    cut = false;
    assert(excerpt_store_enqueue("书", 4, 0u, exact, &cut) == EXCERPT_OK);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    const char *nl3 = strchr(test_fs_buf, '\n');
    assert(nl3 && valid_utf8(test_fs_buf, (size_t)(nl3 - test_fs_buf)));
    printf("  case_utf8_boundaries ok\n");
}

static void case_missing_dir(void) {
    reset_all();
    assert(excerpt_store_enqueue("书", 1, 0u, "内容", NULL) == EXCERPT_OK);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK); // 首次即自愈 / heals on the first try
    assert(test_mkdir_calls >= 1);                      // mkdir 先手 / mkdir came first
    assert(excerpt_store_pending() == 0);
    assert(excerpt_store_take_saved());

    // 目录被删后重试仍从 mkdir 开始 / after the dir vanishes, the retry mkdirs again
    test_dir_missing = true;
    const int before = test_mkdir_calls;
    assert(excerpt_store_enqueue("书", 2, 0u, "再来", NULL) == EXCERPT_OK);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    assert(test_mkdir_calls > before);
    printf("  case_missing_dir ok\n");
}

static void case_write_failures(void) {
    reset_all();
    assert(excerpt_store_enqueue("书", 1, 0u, "内容", NULL) == EXCERPT_OK);
    test_write_fail = true;
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_FAILED);
    assert(excerpt_store_pending() == 1);           // 条目保留 / kept
    assert(!excerpt_store_take_saved());            // 不许亮勾 / no fake tick
    test_write_fail = false;
    test_sync_fail = true;
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_FAILED);
    assert(excerpt_store_pending() == 1);           // sync 失败同样保留 / a failed sync keeps it too
    assert(!excerpt_store_take_saved());
    test_sync_fail = false;
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    assert(excerpt_store_pending() == 0);
    assert(excerpt_store_take_saved());
    printf("  case_write_failures ok\n");
}

static void case_mount_yield(void) {
    reset_all();
    assert(excerpt_store_enqueue("书", 1, 0u, "内容", NULL) == EXCERPT_OK);
    excerpt_store_notify_mounted(10000u);
    assert(excerpt_store_tick(10000u) == EXCERPT_FLUSH_YIELD); // 窗口内不落 / inside the window
    assert(excerpt_store_tick(14999u) == EXCERPT_FLUSH_YIELD);
    assert(excerpt_store_pending() == 1);
    assert(excerpt_store_tick(15000u) == EXCERPT_FLUSH_OK);    // 窗口结束 / window over
    printf("  case_mount_yield ok\n");
}

static void case_one_per_slot(void) {
    reset_all();
    for (unsigned i = 0; i < 3; ++i) assert(excerpt_store_enqueue("书", i, 0u, "内容", NULL) == EXCERPT_OK);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    assert(excerpt_store_pending() == 2); // 一个片只落一条 / one per slot, no more
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    assert(excerpt_store_pending() == 1);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_IDLE);
    assert(test_psram_live == 0);
    printf("  case_one_per_slot ok\n");
}

static void case_line_budget(void) {
    reset_all();
    char title[1024], body[4096];
    memset(title, 'T', sizeof(title) - 1); title[sizeof(title) - 1] = 0;
    memset(body, 'x', sizeof(body) - 1); body[sizeof(body) - 1] = 0;
    bool cut = false;
    assert(excerpt_store_enqueue(title, 4294967295u, 4294967295u, body, &cut) == EXCERPT_OK);
    assert(cut);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    const char *nl = strchr(test_fs_buf, '\n');
    assert(nl);
    const size_t line_len = (size_t)(nl - test_fs_buf);
    assert(line_len <= EXCERPT_LINE_MAX - 1); // 单行恒在上限内 / one line never exceeds the cap
    assert(valid_utf8(test_fs_buf, line_len)); // 截断后仍是合法 UTF-8 / still valid after truncation
    printf("  case_line_budget ok (line=%zu B)\n", line_len);
}

static void case_seq_and_fields(void) {
    reset_all();
    assert(excerpt_store_enqueue("书名", 7, 0u, "甲", NULL) == EXCERPT_OK);
    assert(excerpt_store_enqueue("书名", 8, 0u, "乙", NULL) == EXCERPT_OK);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    // 开机序号是当次开机单调累加（跨用例也累积），所以断言「连续 +1」而不是绝对值。
    // The per-boot sequence only ever grows, so assert +1 rather than an absolute value.
    const char *p1 = strstr(test_fs_buf, "[书名]\tp=7\t#");
    const char *p2 = strstr(test_fs_buf, "[书名]\tp=8\t#");
    assert(p1 && p2);
    assert(strstr(p1, "\t甲\n") && strstr(p2, "\t乙\n"));
    unsigned a = 0, b = 0;
    assert(sscanf(p1 + strlen("[书名]\tp=7\t#"), "%u", &a) == 1);
    assert(sscanf(p2 + strlen("[书名]\tp=8\t#"), "%u", &b) == 1);
    assert(b == a + 1); // 开机内递增 / per-boot sequence
    printf("  case_seq_and_fields ok\n");
}

int main(void) {
    case_refuse_new();
    case_no_mem();
    case_utf8_boundaries();
    case_missing_dir();
    case_write_failures();
    case_mount_yield();
    case_one_per_slot();
    case_line_budget();
    case_seq_and_fields();
    // 空文本防御 / defensive refusal on empty text
    reset_all();
    assert(excerpt_store_enqueue("书", 1, 0u, "", NULL) == EXCERPT_EMPTY);
    assert(excerpt_store_enqueue("书", 1, 0u, NULL, NULL) == EXCERPT_EMPTY);
    assert(excerpt_store_pending() == 0);
    printf("excerpt_store host tests: all green\n");
    return 0;
}
