/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：摘抄落盘实现（S26-1；26.9.29 尾巴换血）。纪律见头文件；实现层面三件：
 * English: excerpt storage (S26-1; tail rewritten in 26.9.29). Three implementation notes:
 *   · 队列条目存的是**格式化后的整行**（PSRAM，每条 EXCERPT_LINE_MAX 字节）。队列
 *     深度 10，PSRAM 常量占用 ≈10 KB（台账已记）。
 *     Each queued item is the formatted line (PSRAM, EXCERPT_LINE_MAX bytes each); ten
 *     slots cost about 10 KB of PSRAM (logged in the budget ledger).
 *   · **落盘一律走 VFS/POSIX**（mkdir / fopen "ab" / fwrite / fflush / fsync / fclose），
 *     与全仓其余 42 处 fopen 同一套路径词汇。26.9.28 的事故恰恰是这里用了**裸 FatFs**
 *     却喂 VFS 路径：`f_open("/sdcard/...")` 恒 `FR_NO_PATH`，而栈上 `FIL f;` 未清零，
 *     `FF_USE_DYN_BUFFER=1` 的失败清理对野指针调 free → 断言重启。见 B38。
 *     All writes go through the VFS. The 26.9.28 crash was bare FatFs fed a VFS path,
 *     plus an uninitialised stack FIL whose error cleanup freed a wild pointer.
 *   · 落盘失败**不重试到底**：一次 tick 只试一次，失败按头文件那四档处置；这样失败
 *     既不阻塞 UI，也不会在拔卡时把主循环钉死在重试里。
 *     A failed flush retries once per tick only; failures never block the UI or pin the loop.
 */
#include "excerpt_store.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "pico_bootbb.h"

static const char *TAG = "excerpt";

// 极薄 IO 尾巴：生产走真 VFS（宏，零间接、零 .bss）；宿主测试把五个口换成可注入的桩。
// 桩必须**看每一个参数**——26.9.28 的宿主桩把 path `(void)` 掉，唯一错的就是它不看的那个。
// Thin IO tail: production uses the real VFS through macros; the host tests swap five
// entries for injectable stubs. The stubs must LOOK at every argument: the 26.9.28 stub
// voided `path`, and the path was the only thing that was wrong.
#ifdef EXCERPT_HOST_TEST
int ex_mkdir(const char *path);
FILE *ex_open_append(const char *path);
size_t ex_write(const void *buf, size_t len, FILE *f);
int ex_putc(int c, FILE *f);
int ex_flush(FILE *f);
int ex_sync(FILE *f);
int ex_close(FILE *f);
#else
#define ex_mkdir(p) mkdir((p), 0777)
#define ex_open_append(p) fopen((p), "ab")
#define ex_write(b, n, f) fwrite((b), 1, (n), (f))
#define ex_putc(c, f) fputc((c), (f))
#define ex_flush(f) fflush(f)
#define ex_sync(f) fsync(fileno(f))
#define ex_close(f) fclose(f)
#endif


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

// E-1（19.3）：冲账失败的固定三档退避。**此后维持末档，无递增律。**
// 19.3 收口过两种读法（「4×档」按递进 = 50/200/800，或按封顶 = 固定三档），两读并存不许进码；
// 取固定三档：值可静态断言、可入牙，且与判读报告原口径一致。
// E-1: three fixed backoff steps, then the last one is held. No growth law: section 19.3
// closed two competing readings of "4x step" and only the fixed table may enter code.
_Static_assert(EXCERPT_BACKOFF_STEPS == 3u, "E-1: the table is exactly three steps");
static const uint16_t k_backoff_ms[EXCERPT_BACKOFF_STEPS] = {50u, 200u, 1000u};

static excerpt_item_t s_q[EXCERPT_QUEUE_MAX];
static unsigned s_head;                  ///< 队首 / head slot
static unsigned s_count;                 ///< 积压条数 / queued entries
static bool s_saved_latch;               ///< 「已存 ✓」待取 / "saved" pending pickup
static uint32_t s_boot_seq;              ///< 当次开机序号（unix_now==0 时用）/ per-boot sequence
static unsigned s_dropped;               ///< 累计「弃」次数（诊断；reset 不清）/ cumulative drops

// **单一时间判据**（E-1）：让行窗口与失败退避共用这一个字段，绝不许两个字段各判各的。
// 0 = 立即可落。19.3 的代码表原来只有 s_ready_at_ms，失败档完全不参与——这就是风暴的根。
// The single time gate (E-1): the mount yield and the retry backoff share ONE field. Two
// fields judging separately is exactly how 389 retries went unnoticed in 4.7 s.
static uint32_t s_mount_epoch_seen;      ///< 已让过行的挂载代号（幂等锚）/ epoch already yielded
static uint32_t s_next_try_ms;           ///< 下次允许尝试的时刻；0 = 立即 / next allowed try; 0 = now
static uint32_t s_retry_since_ms;        ///< 本轮首次失败时刻（成功报 T ms 用）/ first failure of this run
static uint16_t s_retry_count;           ///< 本轮重试次数（验收行 N）/ retries in this run
static uint8_t  s_backoff_idx;           ///< 当前退避档，封顶末档 / current step, clamped to last
static uint8_t  s_logged_mask;           ///< 已留痕的档位（每档各一次）/ steps already logged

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
    s_mount_epoch_seen = 0; // 组件侧代号也从 0 起，两侧必须一起归零 / both sides restart at 0
    s_next_try_ms = 0;
    s_retry_since_ms = 0;
    s_retry_count = 0;
    s_backoff_idx = 0;
    s_logged_mask = 0;
}

unsigned excerpt_store_pending(void) { return s_count; }

unsigned excerpt_store_dropped(void) { return s_dropped; }

bool excerpt_store_take_saved(void) {
    const bool v = s_saved_latch;
    s_saved_latch = false;
    return v;
}

void excerpt_store_mount_yield(uint32_t mount_epoch, uint32_t now_ms) {
    // E-2（§19.4）：让行的锚点从「状态位边沿」换成「挂载代号」。
    //
    // 旧接法 `if (gained) notify_mounted()` 里 `gained = !*mounted && ready` 是**状态差分**：
    // 拔插快于一次轮询时 app 侧的 `*mounted` 全程为 true，这条边沿一次都没成立。
    // 26.9.31 现场 100.977 挂载、100.994 就写卡（17 ms），而 `mounted=1` 到 101.863 才出现——
    // 那 886 ms 里的每一次家务片都在无让行的状态下冲账。
    // 代号是**事件**：挂载一次 +1 一次，不依赖任何快照的前后值。
    //
    // 幂等是必需的，不是保险：本函数被两个地方各调一次——`poll_media`（挂载发现的最早时机）
    // 和 `excerpt_footer_tick` 首行（写卡前一刻，与 `excerpt_store_tick` 相邻两行）。
    // 后者让「观测」与「写卡」之间物理上没有别的事情可插，窗口归零；前者让让行在最早处落下。
    // 同一代号到达两次只写一次让行，否则第二次会把窗口往后推 5 s（`if (ready)` 那种假接线）。
    // Idempotent by necessity: both poll_media and the footer tick call this. The tick's call
    // sits immediately before the write attempt, so nothing can run between observation and
    // write; the poll call lands the window as early as it is knowable. One epoch, one window.
    if (mount_epoch == s_mount_epoch_seen) return;
    s_mount_epoch_seen = mount_epoch;
    // 让行 5 s 与失败退避共用同一判据；挂载即新一轮，退避档从头起算。
    // The 5 s yield shares the one gate with the retry backoff; a mount starts a new run.
    s_next_try_ms = now_ms + EXCERPT_MOUNT_YIELD_MS;
    s_retry_since_ms = 0;
    s_retry_count = 0;
    s_backoff_idx = 0;
    s_logged_mask = 0;
}

/// 记一次失败：推进退避档（封顶末档）、设下次时刻、按档留痕（每档各一次）。
/// 留痕只降频不静音——「失败而不留痕」是 26.9.28 的原罪，这行注释本身就是给它立的钉子。
/// Record a failure: advance the step (clamped), set the next try, and log once per step.
/// Throttled, never silenced: failing without a trace is the original 26.9.28 defect.
static void backoff_on_fail(uint32_t now_ms, const char *what, int err) {
    if (s_retry_count == 0) s_retry_since_ms = now_ms;
    ++s_retry_count;

    const uint8_t step = s_backoff_idx;
    s_next_try_ms = now_ms + k_backoff_ms[step];
    if (s_backoff_idx + 1u < (uint8_t)EXCERPT_BACKOFF_STEPS) ++s_backoff_idx;

    const uint8_t bit = (uint8_t)(1u << step);
    if (!(s_logged_mask & bit)) {
        s_logged_mask = (uint8_t)(s_logged_mask | bit);
        ESP_LOGW(TAG, "%s: errno=%d, keeping %u queued (retry #%u in %u ms, step %u/%u)",
                 what, err, s_count, (unsigned)s_retry_count,
                 (unsigned)k_backoff_ms[step], (unsigned)(step + 1u), (unsigned)EXCERPT_BACKOFF_STEPS);
    }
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

/// 出队一条（成功或弃，共用）。调用方负责判成败。/ Pop the head slot (success or drop).
static void pop_head(void) {
    heap_caps_free(s_q[s_head].line);
    s_q[s_head].line = NULL;
    s_q[s_head].len = 0;
    s_head = (s_head + 1u) % EXCERPT_QUEUE_MAX;
    --s_count;
}

excerpt_flush_t excerpt_store_tick(uint32_t now_ms) {
    if (s_count == 0) return EXCERPT_FLUSH_IDLE;
    // 单一判据：让行与退避都落在这里。/ One gate for both the yield and the backoff.
    if (s_next_try_ms && now_ms < s_next_try_ms) return EXCERPT_FLUSH_YIELD;

    const excerpt_item_t *it = &s_q[s_head];

    // 细化账一.5：重试第一步恒为 mkdir，目录被删也能自愈。EEXIST 是常态，其它错误
    // 照样往下走一步——让 open 报出真正的 errno；26.9.28 那次连一行错误日志都没有，
    // 「失败而不留痕」本身就是缺陷。
    // Item one point five: every retry starts with mkdir. EEXIST is normal; other errors
    // still fall through to open(), which reports the real errno. In 26.9.28 not a single
    // error line was printed - failing without a trace is a defect of its own.
    if (ex_mkdir(EXCERPT_DIR) != 0 && errno != EEXIST) {
        const int err = errno;
        backoff_on_fail(now_ms, "mkdir(" EXCERPT_DIR ")", err);
        return EXCERPT_FLUSH_FAILED;
    }
    FILE *f = ex_open_append(EXCERPT_PATH);
    if (!f) {
        // ① 零字节写入 → 留队重试是免费的。/ Nothing written yet: keeping the head is free.
        const int err = errno;
        backoff_on_fail(now_ms, "open(" EXCERPT_PATH ")", err);
        return EXCERPT_FLUSH_FAILED;
    }

    const size_t wr = ex_write(it->line, it->len, f);
    if (wr != it->len || ex_flush(f) != 0) {
        // ② 卡上已经有半行：留队重试 = 追加重复整行。补一个 `\n` 把残行锁死在本行内
        //    （下一行摘抄因此仍是干净单行），然后**弃**并在页脚亮红。
        // A half line is already on the card, so a retry would duplicate it. Terminate the
        // fragment with a newline (the next excerpt therefore still starts on a clean line),
        // then drop the entry and go red on the footer.
        const int err = errno;
        (void)ex_putc('\n', f);
        (void)ex_flush(f);
        (void)ex_close(f);
        ++s_dropped;
        pico_bootbb_note(PICO_BOOTBB_NOTE_EXCERPT_FAIL, (uint8_t)(err & 0xFF), (uint16_t)s_dropped);
        ESP_LOGE(TAG, "write %u/%u / flush failed (errno=%d): fragment terminated, entry dropped (%u so far)",
                 (unsigned)wr, (unsigned)it->len, err, s_dropped);
        pop_head();
        // 本条已了结：退避归零，下一条立即可以试（卡刚写进过字节，说明它是可写的）。
        // This entry is finished: clear the backoff so the next one may try at once.
        s_next_try_ms = 0;
        s_retry_since_ms = 0;
        s_retry_count = 0;
        s_backoff_idx = 0;
        s_logged_mask = 0;
        return EXCERPT_FLUSH_DROPPED;
    }

    const int sy = ex_sync(f);
    const int sy_errno = errno;
    const int cl = ex_close(f);

    if (sy != 0 && cl != 0) {
        // ③ 目录项长度未回写，且 fclose 的 f_sync 也没成 → 可见内容不含本行 → 留队。
        //    拔卡主场景走这一档：卡回来了，同一时间窗口内重试，行不重复。
        // fsync failed and close's own f_sync failed too: the line is not visible, so the
        // entry stays queued. This is the pull-the-card branch, and retrying is safe.
        backoff_on_fail(now_ms, "fsync+close", sy_errno);
        return EXCERPT_FLUSH_FAILED;
    }
    if (sy != 0) {
        // ③' fsync 失败但 fclose 内部的 f_sync 成功：这一行其实已经持久。再留队就会写
        //     重复——按不变式（可见内容已含本行）算成功。
        // fsync failed but fclose's internal f_sync succeeded: the line IS durable. Keeping
        // it would duplicate the line, so by the invariant this counts as a save.
        ESP_LOGW(TAG, "fsync errno=%d but close synced: line is durable", sy_errno);
    } else if (cl != 0) {
        // ④ 数据已由 fsync 确认，close 只是收尾失败 → 算成功，只记日志。
        // The data is already durable; a close failure is only a teardown error.
        ESP_LOGW(TAG, "close failed after fsync (data is durable), errno=%d", errno);
    }

    pop_head();
    s_saved_latch = true; // 「已存 ✓」的唯一来源 / the only source of "saved"

    // 验收行（19.3）：N 与 T 都要能直接从日志读出，不用回推时间戳。
    // Acceptance line: both N and T are printed, never reconstructed from wall clock.
    if (s_retry_count != 0) {
        ESP_LOGI(TAG, "flushed after %u retries (%u ms)", (unsigned)s_retry_count,
                 (unsigned)(now_ms - s_retry_since_ms));
    }
    s_next_try_ms = 0;
    s_retry_since_ms = 0;
    s_retry_count = 0;
    s_backoff_idx = 0;
    s_logged_mask = 0;
    return EXCERPT_FLUSH_OK;
}
