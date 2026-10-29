/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：开机黑匣子的实现。设计理由见 include/pico_bootbb.h 的三条硬约束。
 * English: the boot blackbox. See the header for the three hard constraints.
 */
#include "pico_bootbb.h"

#include <string.h>

#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "bootbb";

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

static bb_point_t *s_pts;      // PSRAM，绝不在内部 RAM / Never in internal RAM
static uint32_t s_n;           // 已存的点数 / stored points
static uint32_t s_samples;     // 采样次数（含被「没变化」跳过的）/ samples taken, incl. dropped
static uint32_t s_min_free;    // 堆自己的历史最低水位 / heap's own low-water mark
static uint32_t s_printed;     // 已经吐出去几个点 / how many points were spilled
static int64_t s_t0;           // 起点（app_main 第一行）/ origin: first statement of app_main
static esp_timer_handle_t s_timer;
static bool s_active;
static bool s_gave_up;

// 采一个点。**只有数值变化才落点**：20 s 里通常只有 3～6 次变化，不会写满。
// 判据：largest 变、总块数变、或 free 变动 ≥ 512 B（512 是「不是抖一下」的量级）。
// Take one sample. A point is stored ONLY when the numbers change: 20 s usually holds
// 3-6 changes. Predicate: largest changed, block count changed, or free moved >= 512 B
// (512 is "not just noise").
static void bb_sample(void) {
    if (s_pts == NULL) return;

    multi_heap_info_t info;
    heap_caps_get_info(&info, MALLOC_CAP_INTERNAL);
    s_samples++;
    s_min_free = (uint32_t)info.minimum_free_bytes;

    if (s_n > 0) {
        const bb_point_t *prev = &s_pts[s_n - 1];
        const uint32_t free_now = (uint32_t)info.total_free_bytes;
        const bool moved = (prev->largest != (uint32_t)info.largest_free_block) ||
                           (prev->blocks != (uint16_t)info.total_blocks) ||
                           (free_now + 512u <= prev->free_bytes) ||
                           (free_now >= prev->free_bytes + 512u);
        if (!moved) return;
    }

    if (s_n >= PICO_BOOTBB_POINTS) return;   // 满了就停，输出里会标 truncated

    s_pts[s_n].t_ms = (uint32_t)((esp_timer_get_time() - s_t0) / 1000);
    s_pts[s_n].free_bytes = (uint32_t)info.total_free_bytes;
    s_pts[s_n].largest = (uint32_t)info.largest_free_block;
    s_pts[s_n].blocks = (uint16_t)info.total_blocks;
    s_pts[s_n].pad = 0;
    s_n++;
}

static void bb_tick(void *arg) {
    (void)arg;
    bb_sample();
}

// 把尚未吐出的点打出去。`full` = 从第 0 点重来（replay 用）。
// Spill the not-yet-printed points. `full` restarts from point 0 (used by replay).
static void bb_spill(bool full) {
    const uint32_t from = full ? 0u : s_printed;
    if (from >= s_n) return;

    if (from == 0) {
        ESP_LOGW(TAG,
                 "===== [DELAYED-BOOT] 0~%u ms | sampled %u | stored %u%s =====",
                 (unsigned)s_pts[s_n - 1].t_ms, (unsigned)s_samples, (unsigned)s_n,
                 s_n >= PICO_BOOTBB_POINTS ? " (TRUNCATED)" : "");
    }

    for (uint32_t i = from; i < s_n; ++i) {
        ESP_LOGW(TAG, "[DELAYED-BOOT] t=%5u ms  free=%u  largest=%u  blocks=%u%s",
                 (unsigned)s_pts[i].t_ms, (unsigned)s_pts[i].free_bytes,
                 (unsigned)s_pts[i].largest, (unsigned)s_pts[i].blocks,
                 i == 0 ? "" : "   <- change");
    }

    if (from == 0) {
        // delta：全篇最值钱的一行——把「什么时候掉的、掉了多少、切了几刀」算好。
        // The single most valuable line: when it fell, by how much, and in how many cuts.
        uint32_t best = 0, at = 0, before = 0, after = 0;
        uint16_t blk0 = 0, blk1 = 0;
        for (uint32_t i = 1; i < s_n; ++i) {
            if (s_pts[i].largest < s_pts[i - 1].largest) {
                const uint32_t d = s_pts[i - 1].largest - s_pts[i].largest;
                if (d > best) {
                    best = d;
                    at = s_pts[i].t_ms;
                    before = s_pts[i - 1].largest;
                    after = s_pts[i].largest;
                    blk0 = s_pts[i - 1].blocks;
                    blk1 = s_pts[i].blocks;
                }
            }
        }
        if (best == 0) {
            ESP_LOGI(TAG, "[DELAYED-BOOT] delta: none - largest held at %u the whole way",
                     (unsigned)s_pts[0].largest);
        } else {
            ESP_LOGW(TAG,
                     "[DELAYED-BOOT] delta: largest %u -> %u at t=%u ms (-%u B, blocks %u -> %u)",
                     (unsigned)before, (unsigned)after, (unsigned)at, (unsigned)best,
                     (unsigned)blk0, (unsigned)blk1);
        }
        // 200 ms 采样会漏掉瞬时峰值；`minimum_free_bytes` 是 heap 自己记的，漏不掉。
        // 200 ms sampling can miss a transient peak; `minimum_free_bytes` is the heap's own
        // record and cannot be missed.
        ESP_LOGI(TAG, "[DELAYED-BOOT] floor: min_free=%u (heap's own low-water mark, "
                      "immune to a missed sample)",
                 (unsigned)s_min_free);
        ESP_LOGI(TAG, "===== end of buffered data - everything below is LIVE, not history =====");
    }

    s_printed = s_n;
}

void pico_bootbb_start(void) {
    if (s_active || s_pts != NULL) return;

    // t0 取在函数入口：这是 app_main 的第一条语句，也是目前能拿到的最早时刻。
    // t0 is taken at entry: this is the first statement of app_main, the earliest instant
    // app code can reach.
    s_t0 = esp_timer_get_time();

    const size_t bytes = sizeof(bb_point_t) * PICO_BOOTBB_POINTS;
    s_pts = (bb_point_t *)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_pts == NULL) {
        // 拿不到 PSRAM 就**整个关掉**。降级到内部 RAM 会直接从池 A 里吃掉 1 KB，把
        // 「21,504」测成「20,480」——宁可没有数据，也不给一份污染过的数据。
        // No PSRAM means NO blackbox. Falling back to internal RAM would eat 1 KB out of
        // pool A and measure 21,504 as 20,480 - better no data than poisoned data.
        ESP_LOGW(TAG, "DISABLED: no PSRAM for %u B - refusing to steal internal RAM "
                      "(that would corrupt the very number being measured)",
                 (unsigned)bytes);
        return;
    }
    memset(s_pts, 0, bytes);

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
        heap_caps_free(s_pts);
        s_pts = NULL;
        ESP_LOGW(TAG, "DISABLED: esp_timer_create failed");
        return;
    }

    bb_sample();   // 第 0 点 / point 0
    s_active = true;
    esp_timer_start_periodic(s_timer, PICO_BOOTBB_PERIOD_US);

    ESP_LOGW(TAG, "armed: %u pts in PSRAM (%u B), %u ms period, spill at >=%u ms or on host",
             (unsigned)PICO_BOOTBB_POINTS, (unsigned)bytes,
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
