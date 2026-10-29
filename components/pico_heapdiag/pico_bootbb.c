/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：开机黑匣子的实现。设计理由见 include/pico_bootbb.h 的三条硬约束。
 * English: the boot blackbox. See the header for the three hard constraints.
 *
 * 26.9.16：整个实现由 `CONFIG_PICO_BOOTBB` 包住，默认 n 时本翻译单元只剩一个
 * `typedef`（ISO C 要求翻译单元非空），零代码零 RAM。
 * 26.9.16: the whole implementation sits behind `CONFIG_PICO_BOOTBB`. With the switch off
 * this translation unit keeps one typedef (ISO C wants a non-empty TU) and nothing else.
 */
#include "pico_bootbb.h"

#if CONFIG_PICO_BOOTBB

#include <string.h>

#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "bootbb";

// 事件码定义在头文件里（`PICO_BOOTBB_NOTE_*`），调用点不必自己包 `#if`。
// Event codes live in the header so call sites do not need their own `#if`.

// 单点 16 B：t / free / largest / blocks。刻意不存文本——一次 heap summary 的文本
// 约 800 B，64 点就是 50 KB，而这只为了回答「在哪一秒掉了多少」。
// 16 B per point: t / free / largest / blocks. Deliberately no text: one heap summary
// formatted as text is ~800 B, so 64 points would be 50 KB - all to answer "what fell,
// in which second".
typedef struct {
    uint32_t t_ms;
    uint32_t free_bytes;
    uint32_t largest;
    uint16_t blocks;
    uint16_t pad;
} bb_point_t;

// 事件记录 8 B：t / code / a / b。
//
// 审计 26.9.16 裁定写的是「4 B/条 × 16 条」。这里用 8 B，多出来的 4 B 是时间戳，
// 理由：没有时间戳就只能说「探测失败过」，说不出「第几秒失败」——而这恰恰是本次
// 事故的分辨点（0～4 s 的失明窗口 vs 4 s 之后的正常时序）。总量 128 B **全部在
// PSRAM**，池 A 一个字节都没占，所以「测量工具不能污染被测对象」这条纪律并未破。
// 8 B instead of the ruled 4 B: the extra 4 bytes are a timestamp. Without it we could
// only say "a probe failed", never "it failed at second N", which is exactly the
// distinction this incident turns on. All 128 bytes live in PSRAM; pool A is untouched,
// so the "the instrument must not sit inside the patient" rule still holds.
typedef struct {
    uint32_t t_ms;
    uint8_t code;
    uint8_t a;
    uint16_t b;
} bb_note_t;

// 点和事件共用一次分配：避免两次 malloc，也保证「要么全有、要么全无」。
// Points and notes share one allocation: one malloc, and all-or-nothing.
typedef struct {
    bb_point_t pts[PICO_BOOTBB_POINTS];
    bb_note_t notes[PICO_BOOTBB_NOTES];
} bb_blob_t;

static bb_blob_t *s_blob;      // PSRAM，绝不在内部 RAM / Never in internal RAM
static uint32_t s_n;           // 已存的点数 / stored points
static uint32_t s_notes;       // 已存的事件数 / stored notes
static uint32_t s_note_drops;  // 写满后丢弃的事件数 / notes dropped after overflow
static uint32_t s_samples;     // 采样次数（含被「没变化」跳过的）/ samples taken, incl. dropped
static uint32_t s_min_free;    // 堆自己的历史最低水位 / heap's own low-water mark
static uint32_t s_printed;     // 已经吐出去几个点 / how many points were spilled
static int64_t s_t0;           // 起点 / origin
static esp_timer_handle_t s_timer;
static bool s_active;
static bool s_gave_up;

// 采一个点。**只有数值变化才落点**：20 s 里通常只有 3～6 次变化，不会写满。
// 判据：largest 变、总块数变、或 free 变动 ≥ 512 B（512 是「不是抖一下」的量级）。
// Take one sample. A point is stored ONLY when the numbers change: 20 s usually holds
// 3-6 changes. Predicate: largest changed, block count changed, or free moved >= 512 B
// (512 is "not just noise").
static void bb_sample(void) {
    if (s_blob == NULL) return;

    multi_heap_info_t info;
    heap_caps_get_info(&info, MALLOC_CAP_INTERNAL);
    s_samples++;
    s_min_free = (uint32_t)info.minimum_free_bytes;

    if (s_n > 0) {
        const bb_point_t *prev = &s_blob->pts[s_n - 1];
        const uint32_t free_now = (uint32_t)info.total_free_bytes;
        const bool moved = (prev->largest != (uint32_t)info.largest_free_block) ||
                           (prev->blocks != (uint16_t)info.total_blocks) ||
                           (free_now + 512u <= prev->free_bytes) ||
                           (free_now >= prev->free_bytes + 512u);
        if (!moved) return;
    }

    if (s_n >= PICO_BOOTBB_POINTS) return;   // 满了就停，输出里会标 truncated

    s_blob->pts[s_n].t_ms = (uint32_t)((esp_timer_get_time() - s_t0) / 1000);
    s_blob->pts[s_n].free_bytes = (uint32_t)info.total_free_bytes;
    s_blob->pts[s_n].largest = (uint32_t)info.largest_free_block;
    s_blob->pts[s_n].blocks = (uint16_t)info.total_blocks;
    s_blob->pts[s_n].pad = 0;
    s_n++;
}

static void bb_tick(void *arg) {
    (void)arg;
    bb_sample();
}

void pico_bootbb_note(uint8_t code, uint8_t a, uint16_t b) {
    if (s_blob == NULL) return;   // 未武装或已禁用：静默丢弃是对的，没有更早的出口
    if (s_notes >= PICO_BOOTBB_NOTES) {
        // 记「丢过几条」而不是逐条刷屏——现场要的是「有没有漏」，不是漏了什么。
        // Count drops instead of spamming: the field question is "did we lose any",
        // not "which ones".
        s_note_drops++;
        return;
    }
    bb_note_t *n = &s_blob->notes[s_notes++];
    n->t_ms = (uint32_t)((esp_timer_get_time() - s_t0) / 1000);
    n->code = code;
    n->a = a;
    n->b = b;
}

static const char *note_name(uint8_t code) {
    switch (code) {
        case PICO_BOOTBB_NOTE_SD_STATE: return "sd-state";
        case PICO_BOOTBB_NOTE_SD_PROBE: return "sd-probe";
        case PICO_BOOTBB_NOTE_SD_DONE:  return "sd-done";
        case PICO_BOOTBB_NOTE_SD_STAGE: return "sd-stage";
        default:                        return "?";
    }
}

// 把尚未吐出的点打出去。`full` = 从第 0 点重来（replay 用）。
// Spill the not-yet-printed points. `full` restarts from point 0 (used by replay).
static void bb_spill(bool full) {
    const uint32_t from = full ? 0u : s_printed;
    if (from >= s_n) return;

    if (from == 0) {
        ESP_LOGW(TAG,
                 "===== [DELAYED-BOOT] 0~%u ms | sampled %u | stored %u%s =====",
                 (unsigned)s_blob->pts[s_n - 1].t_ms, (unsigned)s_samples, (unsigned)s_n,
                 s_n >= PICO_BOOTBB_POINTS ? " (TRUNCATED)" : "");
    }

    for (uint32_t i = from; i < s_n; ++i) {
        ESP_LOGW(TAG, "[DELAYED-BOOT] t=%5u ms  free=%u  largest=%u  blocks=%u%s",
                 (unsigned)s_blob->pts[i].t_ms, (unsigned)s_blob->pts[i].free_bytes,
                 (unsigned)s_blob->pts[i].largest, (unsigned)s_blob->pts[i].blocks,
                 i == 0 ? "" : "   <- change");
    }

    if (from == 0) {
        // ---- 26.9.18 S2-b：逐段列，不只报最大一次 ---------------------------
        // 26.9.15 的 delta 只报「最大的一次跌幅」。可 26.9.17 真机上那两块 1 KB 是
        // **先后两次**掉的（词典一次、开书清场一次），只报最大那块等于把另一次藏起来
        // ——正是这个盲区让 26.9.17 的账得手算才知道是 −2,048。
        // 现在列出所有 ≥ 512 B 的跌幅，再给一行合计。
        // 26.9.18 S2-b: list EVERY cut, not just the biggest. The two 1 KB drops in the
        // 26.9.17 field log were two separate events (dictionary, then the book-open
        // teardown); reporting only the largest hid the other, which is why that ledger had
        // to be reconciled by hand to see the -2,048. Now every cut >= 512 B gets a line.
        uint32_t cuts = 0, total = 0;
        for (uint32_t i = 1; i < s_n; ++i) {
            const uint32_t prev_l = s_blob->pts[i - 1].largest;
            const uint32_t cur_l = s_blob->pts[i].largest;
            if (cur_l + 512u > prev_l) continue;
            const uint32_t d = prev_l - cur_l;
            cuts++;
            total += d;
            ESP_LOGW(TAG,
                     "[DELAYED-BOOT] cut %u: largest %u -> %u at t=%u ms (-%u B, blocks %u -> %u)",
                     (unsigned)cuts, (unsigned)prev_l, (unsigned)cur_l,
                     (unsigned)s_blob->pts[i].t_ms, (unsigned)d,
                     (unsigned)s_blob->pts[i - 1].blocks, (unsigned)s_blob->pts[i].blocks);
        }
        if (cuts == 0) {
            ESP_LOGI(TAG, "[DELAYED-BOOT] delta: none - largest held at %u the whole way",
                     (unsigned)s_blob->pts[0].largest);
        } else {
            ESP_LOGW(TAG, "[DELAYED-BOOT] delta: %u cut(s), largest %u -> %u, total -%u B",
                     (unsigned)cuts, (unsigned)s_blob->pts[0].largest,
                     (unsigned)s_blob->pts[s_n - 1].largest, (unsigned)total);
        }
        // 200 ms 采样会漏掉瞬时峰值；`minimum_free_bytes` 是 heap 自己记的，漏不掉。
        // 200 ms sampling can miss a transient peak; `minimum_free_bytes` is the heap's own
        // record and cannot be missed.
        ESP_LOGI(TAG, "[DELAYED-BOOT] floor: min_free=%u (heap's own low-water mark, "
                      "immune to a missed sample)",
                 (unsigned)s_min_free);

        // 26.9.16 R2：非堆事件。26.9.15 缺的就是这段——TF 卡的每次探测尝试都发生在
        // 0～4 s 的失明窗口里，普通 ESP_LOG 一个字节都进不了 FIFO。
        // 26.9.16 R2: non-heap events. This is the part 26.9.15 was missing - every SD
        // probe attempt landed inside the 0-4 s deaf window, where a plain ESP_LOG never
        // reaches the FIFO.
        if (s_notes > 0 || s_note_drops > 0) {
            ESP_LOGW(TAG, "[DELAYED-BOOT] events: %u stored%s%u",
                     (unsigned)s_notes, s_note_drops ? ", dropped " : "",
                     (unsigned)s_note_drops);
            for (uint32_t i = 0; i < s_notes; ++i) {
                const bb_note_t *n = &s_blob->notes[i];
                // 26.9.18 S3：`sd-stage` 的 a 是「阶段号 | 0x80 表示成功」，b 是绝对
                // 毫秒。用 0x%04x 印出来是给人添堵，所以单独一条格式。
                // 26.9.18 S3: for sd-stage, `a` is "stage | 0x80 on success" and `b` is an
                // absolute millisecond count; printing that as 0x%04x would be cruel.
                if (n->code == PICO_BOOTBB_NOTE_SD_STAGE) {
                    ESP_LOGW(TAG, "[DELAYED-BOOT] t=%5u ms  %-8s stage=%u%s  at=%u ms",
                             (unsigned)n->t_ms, note_name(n->code),
                             (unsigned)(n->a & 0x7Fu), (n->a & 0x80u) ? " ok" : " FAIL",
                             (unsigned)n->b);
                    continue;
                }
                ESP_LOGW(TAG,
                         "[DELAYED-BOOT] t=%5u ms  %-8s a=%u b=0x%04x",
                         (unsigned)n->t_ms, note_name(n->code), (unsigned)n->a,
                         (unsigned)n->b);
            }
        }

        ESP_LOGI(TAG, "===== end of buffered data - everything below is LIVE, not history =====");
    }

    s_printed = s_n;
}

void pico_bootbb_start(void) {
    if (s_active || s_blob != NULL) return;

    // t0 取在函数入口。**注意它现在不是 app_main 的第一条语句**——26.9.16 R1 把它挪到
    // `usb_storage_phy_init()` 之后。这几十毫秒里没有堆分配（PHY 交还只动寄存器），
    // 所以丢掉的只是时间轴起点，不是任何一个采样点。
    // t0 is taken at entry. NOTE it is no longer the first statement of app_main - R1 moved
    // it after usb_storage_phy_init(). Those milliseconds hold no heap allocation (the PHY
    // hand-back only touches registers), so all we lose is the time origin, not a sample.
    s_t0 = esp_timer_get_time();

    const size_t bytes = sizeof(bb_blob_t);
    s_blob = (bb_blob_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_blob == NULL) {
        // 拿不到 PSRAM 就**整个关掉**。降级到内部 RAM 会直接从池 A 里吃掉 1 KB，把
        // 「21,504」测成「20,480」——宁可没有数据，也不给一份污染过的数据。
        // No PSRAM means NO blackbox. Falling back to internal RAM would eat 1 KB out of
        // pool A and measure 21,504 as 20,480 - better no data than poisoned data.
        ESP_LOGW(TAG, "DISABLED: no PSRAM for %u B - refusing to steal internal RAM "
                      "(that would corrupt the very number being measured)",
                 (unsigned)bytes);
        return;
    }
    memset(s_blob, 0, bytes);

    // 先建 timer 再采第 0 点：timer 对象本身要几十字节内部 RAM，让它落在基线里，
    // 不污染 delta。
    // Create the timer BEFORE point 0: the timer object itself costs a few dozen bytes of
    // internal RAM, and taking point 0 afterwards keeps it inside the baseline.
    const esp_timer_create_args_t args = {
        .callback = bb_tick,
        .arg = NULL,
        .name = "bootbb",
        .dispatch_method = ESP_TIMER_TASK,
        .skip_unhandled_events = true,
    };
    if (esp_timer_create(&args, &s_timer) != ESP_OK) {
        heap_caps_free(s_blob);
        s_blob = NULL;
        ESP_LOGW(TAG, "DISABLED: esp_timer_create failed");
        return;
    }

    bb_sample();   // 第 0 点 / point 0
    s_active = true;
    esp_timer_start_periodic(s_timer, PICO_BOOTBB_PERIOD_US);

    ESP_LOGW(TAG, "armed: %u pts + %u notes in PSRAM (%u B), %u ms period, "
                  "spill at >=%u ms or on host",
             (unsigned)PICO_BOOTBB_POINTS, (unsigned)PICO_BOOTBB_NOTES, (unsigned)bytes,
             (unsigned)(PICO_BOOTBB_PERIOD_US / 1000),
             (unsigned)(PICO_BOOTBB_FIRST_US / 1000));
}

void pico_bootbb_poll(void) {
    if (!s_active || s_gave_up) return;
    if (s_printed >= s_n) return;

    const int64_t dt = esp_timer_get_time() - s_t0;
    if (dt < PICO_BOOTBB_FIRST_US) return;

    // 未连接时 VFS 的 write 直接返回 EIO，打也是白打（一个字节都不进 FIFO）。
    // When disconnected the VFS write returns EIO without touching the FIFO, so printing
    // would be writing into a void.
    if (!usb_serial_jtag_is_connected()) {
        if (dt > PICO_BOOTBB_GIVEUP_US) {
            s_gave_up = true;
            ESP_LOGW(TAG, "GAVE UP at %u ms: host never heard; %u pts still buffered",
                     (unsigned)(dt / 1000), (unsigned)s_n);
        }
        return;
    }

    bb_spill(false);
}

void pico_bootbb_replay(void) {
    // 只在「一次都没吐出去」时兜底：已经吐过就不重复刷屏。
    // Backstop ONLY when nothing was ever spilled: no repeat spam otherwise.
    if (!s_active || s_printed != 0 || s_n == 0) return;
    if (!usb_serial_jtag_is_connected()) return;
    bb_spill(true);
}

bool pico_bootbb_active(void) { return s_active; }

unsigned pico_bootbb_count(void) { return s_n; }

#else  // !CONFIG_PICO_BOOTBB

// ISO C 要求翻译单元至少有一个声明；开关关掉时本文件只留这一行。
// ISO C requires a non-empty translation unit; with the switch off this is all there is.
typedef int pico_bootbb_disabled_t;

#endif  // CONFIG_PICO_BOOTBB
