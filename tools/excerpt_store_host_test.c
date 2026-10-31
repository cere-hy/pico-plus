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
 *   6b. S26-4 对抗：插卡 + 9 条积压 + 立即回书架 / mount with a nine-deep backlog
 *   6c. S26-4 两拍时序：存后立翻 / 落盘后翻，回执都不许跑在 f_sync 前 / two beats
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

// S26-4 对抗用例：**插卡 + 9 条积压 + 立即回书架**。
// 剪卡期间攒下 9 条，卡插回来那一拍挂载成功 → 让行 5 s。用户不等，按返回回书架；
// 家务片（on_tick）与视图无关，照跑。窗口内一个字节都不许写（书架扫描正在读卡），
// 窗口一过按「一片一条」冲完，九行按序、无重复、无丢失。
// S26-4 adversarial case: card inserted, nine entries backlogged, user leaves for the shelf
// immediately. Inside the window not one byte is written; afterwards the queue drains one
// entry per slot, in order, without duplicates or losses.
static void case_mount_backlog(void) {
    reset_all();
    for (unsigned i = 1; i <= 9; ++i) { // 字面 9，不用宏 / literal nine, not the macro
        char t[32];
        snprintf(t, sizeof(t), "摘抄%u", i);
        assert(excerpt_store_enqueue("书", i, 0u, t, NULL) == EXCERPT_OK);
    }
    assert(excerpt_store_pending() == 9);

    excerpt_store_notify_mounted(1000u); // 插卡 → 让行到 6000 / mounted at 1000, armed to 6000
    for (uint32_t t = 1000u; t < 6000u; t += 250u)
        assert(excerpt_store_tick(t) == EXCERPT_FLUSH_YIELD);
    assert(test_write_calls == 0); // 窗口内一个字节都没写 / not a byte inside the window
    assert(test_fs_len == 0);
    assert(excerpt_store_pending() == 9);
    assert(!excerpt_store_take_saved()); // 没落盘就不许亮勾 / no receipt yet

    for (unsigned i = 0; i < 9; ++i) {
        assert(excerpt_store_tick(6000u) == EXCERPT_FLUSH_OK); // 一片一条 / one per slot
        assert(excerpt_store_pending() == 9u - i - 1u);
    }
    assert(excerpt_store_tick(6000u) == EXCERPT_FLUSH_IDLE);

    // 九行都在，且严格按入队顺序（用换行收口的锚串，避开「摘抄1」是「摘抄10」前缀）。
    // All nine present, strictly in order (anchors end with the newline so 摘抄1 cannot
    // match 摘抄10).
    const char *p = test_fs_buf;
    for (unsigned i = 1; i <= 9; ++i) {
        char want[32];
        snprintf(want, sizeof(want), "摘抄%u\n", i);
        const char *hit = strstr(p, want);
        assert(hit != NULL);
        p = hit + strlen(want);
    }
    assert(test_psram_live == 0); // 九条全部出队，无泄漏 / all nine left the queue, no leak

    // 拔了又插：窗口重新起算——「第二张卡不算新挂载」是这类窗口最容易写漏的一句。
    // Pull and reinsert: the window restarts, because a second mount is still a mount.
    assert(excerpt_store_enqueue("书", 10, 0u, "再插", NULL) == EXCERPT_OK);
    excerpt_store_notify_mounted(9000u);
    assert(excerpt_store_tick(9000u) == EXCERPT_FLUSH_YIELD);
    assert(excerpt_store_tick(13999u) == EXCERPT_FLUSH_YIELD);
    assert(excerpt_store_tick(14000u) == EXCERPT_FLUSH_OK);

    // 队列空时插卡：让行窗口不制造「空转」的刷新请求。
    // Mounting with an empty queue must not manufacture a redraw request.
    excerpt_store_notify_mounted(20000u);
    assert(excerpt_store_tick(20000u) == EXCERPT_FLUSH_IDLE);
    printf("  case_mount_backlog ok\n");
}

// S26-4：两拍时序。「存后立翻」与「落盘后翻」都不许让回执跑在 f_sync 前面。
// 页面那一半（回执只在本页显示）是 UI 静态状态，由结构牙 B36 与真机两步兜住。
// S26-4: the two beats. Neither order may put the receipt ahead of f_sync; the page half of
// the contract lives in static UI state and is held by tooth B36 plus the on-device steps.
static void case_two_beats(void) {
    // 第一拍：点击即入队，用户立刻翻页（页已变），第二拍还没到。
    reset_all();
    assert(excerpt_store_enqueue("书", 1, 0u, "甲", NULL) == EXCERPT_OK);
    assert(!excerpt_store_take_saved());  // 卡上还没有 → 不许有「已存 ✓」
    assert(excerpt_store_pending() == 1); // 但「待落盘 1」是真的
    // 第二拍：家务片落盘（f_sync 回 FR_OK），回执这才有资格出现。
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
    assert(excerpt_store_take_saved());
    assert(!excerpt_store_take_saved()); // 一次消费即清，不许挂到下一拍
    assert(excerpt_store_pending() == 0);

    // 反序：先落盘后翻页——回执已在本页亮过，翻页只按页作废；落盘事实不受影响。
    // 三条积压 + 一片一条：每个「已存 ✓」只对应刚刚写下去的那一条。
    // Reverse order: the receipt was shown on its page, flipping only expires it by page.
    // Three queued, one per slot: each "saved" corresponds to exactly the entry just written.
    reset_all();
    for (unsigned i = 0; i < 3; ++i) assert(excerpt_store_enqueue("书", i, 0u, "乙", NULL) == EXCERPT_OK);
    for (unsigned i = 0; i < 3; ++i) {
        assert(excerpt_store_pending() == 3u - i);
        assert(!excerpt_store_take_saved()); // 落盘之前一次都不许亮
        assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_OK);
        assert(excerpt_store_take_saved());  // 落盘之后每一次都能亮
    }
    assert(excerpt_store_tick(0u) == EXCERPT_FLUSH_IDLE); // 空队列不产生第二拍
    printf("  case_two_beats ok\n");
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
    case_mount_backlog();
    case_two_beats();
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
