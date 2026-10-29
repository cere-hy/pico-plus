/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：开机黑匣子（26.9.15 B1，26.9.17 重新启用）。把开机前 20 秒的**内部堆水位**
 * 先存进 PSRAM，等 USB 连上再吐出来——因为这台机器的日志通道会在 RST 时物理消失。
 * English: boot blackbox (26.9.15 B1, re-armed in 26.9.17). Records the internal heap
 * watermark over the first 20 seconds into PSRAM and spills it once USB is back - this
 * board's log channel physically disappears on reset.
 *
 * 为什么需要它（三条都查过，不是推测）：
 *   1. `CONFIG_ESP_CONSOLE_UART_NUM=-1` + `SECONDARY_NONE=y`：日志只有 USB-Serial-JTAG
 *      一条通道，RST 后主机侧 COM 口随之消失；
 *   2. `usb_storage.c` 里 SD 卡的 `d0 = GPIO_NUM_44`，而 GPIO44 是 U0RXD——
 *      「接个 USB-UART 桥抓 UART0」这条路被 TF 卡占死了；
 *   3. `usb_serial_jtag_vfs.c` 的 write 在未连接时直接 `errno=EIO; return -1`，
 *      **一个字节都不进 FIFO**，所以那些日志不是「丢了」，是从未写出。
 * 结果：真机上永远看不到 `app_main` 第一秒，而「吃掉 10 KB 的那个分配」恰好在那里。
 *
 * Why it exists (all three verified, none inferred):
 *   1. Console is USB-Serial-JTAG only (UART disabled); the host COM port vanishes on reset.
 *   2. The SD card owns GPIO44, which is U0RXD - an external UART bridge cannot be wired in.
 *   3. The VFS write path returns EIO without touching the FIFO when disconnected, so those
 *      lines were never emitted at all.
 *
 * 设计三条硬约束（审计 26.9.15 裁定）：
 *   A. **缓冲必须放 PSRAM**。放 .bss 就从池 A 里吃掉 1 KB——为了测 21,504 而把它变成
 *      20,480，数据当场作废。拿不到 PSRAM 就**整个关掉**，绝不降级到内部 RAM。
 *   B. **只存数字，不存文本**。20 个点的文本约 16 KB；数字每点 16 B。打印时再格式化。
 *   C. **连上就吐，不定死 4 秒**。实测 RST→COM7 回来约 4 s，正好卡在边界上；等多久
 *      取决于用户的手速，不取决于固件。
 *
 * Three hard constraints from the 26.9.15 ruling:
 *   A. The buffer MUST live in PSRAM. In .bss it would eat 1 KB out of pool A - measuring
 *      21,504 by turning it into 20,480 invalidates the measurement. No PSRAM, no blackbox;
 *      never fall back to internal RAM.
 *   B. Numbers only, never text: 20 text points cost ~16 KB, a numeric point costs 16 B.
 *      Formatting happens at print time.
 *   C. Spill when the host is heard, not at a fixed 4 s: the observed reconnect is ~4 s,
 *      right on the boundary, and the wait depends on the user's hands, not the firmware.
 *
 * ⚠️ 26.9.16 起整个模块由 `CONFIG_PICO_BOOTBB` 控制，**默认 n**。原因写在 Kconfig 的
 * help 里：26.9.15 把 `pico_bootbb_start()` 插在 `app_main` 第一条，真机上 TF 卡
 * 完全不挂载。关掉时下面全部退化成空 inline，**一个字节代码、一个字节 RAM 都不生成**。
 * ⚠️ Since 26.9.16 the whole module sits behind `CONFIG_PICO_BOOTBB`, **default n**,
 * because 26.9.15 called start() before usb_storage_phy_init() and the field unit stopped
 * mounting the TF card. With the switch off every entry point below is an empty inline:
 * zero bytes of code, zero bytes of RAM.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#if defined(__has_include)
#  if __has_include("sdkconfig.h")
#    include "sdkconfig.h"
#  endif
#endif
#ifndef CONFIG_PICO_BOOTBB
#  define CONFIG_PICO_BOOTBB 0
#endif

#ifdef __cplusplus
extern "C" {
#endif

// 事件码（26.9.16 R2）。放在开关外面，因为调用点不该被 `#if` 包两层——常量本身零成本。
// Event codes (26.9.16 R2). Defined outside the switch so call sites do not need their own
// `#if`: the constants themselves cost nothing.
enum {
    PICO_BOOTBB_NOTE_SD_STATE = 1,  // poll_media 看到的状态 / what poll_media observed
    PICO_BOOTBB_NOTE_SD_PROBE = 2,  // 发起探测 / a probe was started
    PICO_BOOTBB_NOTE_SD_DONE  = 3,  // 探测结束 / a probe finished
    // 26.9.18 S3：挂载内部的三段耗时。`a` = 阶段号（1 host / 2 card / 3 vfs），
    // `b` = 该阶段返回时距 `start_probe()` 的毫秒数（低 16 位，65 s 内够用）。
    // 26.9.17 真机上插回到挂载完成固定是 4.0 s，而 `input line delay` 只出现一次，
    // 说明四档降速重试一次都没走——4 s 全在一次成功的挂载内部。这三条 note 就是去分它。
    // 26.9.18 S3: the three stages inside a mount. `a` = stage (1 host / 2 card / 3 vfs),
    // `b` = milliseconds since `start_probe()` when that stage returned (low 16 bits).
    // The 26.9.17 unit took 4.0 s from reinsert to mounted while `input line delay` printed
    // only once - so no clock-fallback retry happened, and all 4 s sat inside ONE successful
    // mount. These three notes split it.
    PICO_BOOTBB_NOTE_SD_STAGE = 4,
};

#if CONFIG_PICO_BOOTBB

/// 采样点数上限。26.9.18 起周期降到 50 ms，20 s 是 400 个「时刻」，但只在数值变化时
/// 才真正落一个点。128 点 × 16 B = 2 KB，全部在 PSRAM，池 A 一字节不占。
/// 写满则停止记录并在输出里标 truncated。
/// Upper bound on stored points. Since 26.9.18 the period is 50 ms, i.e. 400 instants over
/// 20 s, but a point is stored only when the numbers CHANGE. 128 points cost 2 KB of PSRAM
/// and zero bytes of pool A. When full, recording stops and the output says truncated.
#define PICO_BOOTBB_POINTS 128

/// 事件记录条数上限。用来把「日志还没人听的那几秒」里发生的**非堆事件**也搬出盲区：
/// TF 卡探测的每次尝试、每个错误码。26.9.15 的 TF 卡事故里，最缺的就是这 5 行。
/// Upper bound on event records. Carries non-heap events out of the deaf window - mainly
/// every SD probe attempt and its error code, which is exactly what was missing when the
/// card vanished in 26.9.15.
#define PICO_BOOTBB_NOTES 16

/// 采样周期（µs）。26.9.18 由 200 ms 降到 **50 ms**：200 ms 抓不住连续分配，
/// 而 26.9.17 真机上「开书清场」那 1 KB 是在 **1 毫秒内**掉的，200 ms 只能看到
/// 「有过这么一回事」，看不到它和谁相邻。50 ms 会让 heap 锁每 50 ms 被摸一次，
/// 单次几微秒，代价可忽略。
/// Sampling period. Lowered from 200 ms to 50 ms in 26.9.18: 200 ms cannot resolve
/// consecutive allocations, and the field unit dropped its 1 KB in ONE millisecond.
/// 50 ms touches the heap lock for a few microseconds at a time - negligible.
#define PICO_BOOTBB_PERIOD_US 50000

/// 首次允许打印的时刻（µs）。实测 RST→COM7 回来约 4 s，在这之前打也是白打。
/// Earliest instant we may print. The measured RST→COM7 reconnect is about 4 s; printing
/// before that would be writing into a disconnected port.
#define PICO_BOOTBB_FIRST_US 4000000LL

/// 放弃等待的时刻（µs）。60 s 还没人听就记一行 GAVE UP——但缓冲不释放，`replay()` 仍可用。
/// Give-up instant. With nobody listening for 60 s we log one GAVE UP line, but keep the
/// buffer so `replay()` still works.
#define PICO_BOOTBB_GIVEUP_US 60000000LL

/// 心跳间隔（ms）。26.9.19 S5-d 新增：没有新数据时每 20 s 报一次「采样器还活着」，
/// 带 `sampled`（采样次数）与 `stored`（落点数）。26.9.18 的「t=140 s 之后安静 104 秒」
/// 之所以定不了因，就是因为「缓冲满了」「堆没变」「定时器停摆」在日志里长得一样。
/// Heartbeat interval. Since 26.9.19 every 20 s of silence reports `sampled` (ticks) and
/// `stored` (points), which is the only way to tell "ring full" from "heap flat" from
/// "timer died" - 26.9.18 could not.
#define PICO_BOOTBB_HB_MS 20000

/// 启动黑匣子。**必须排在 `usb_storage_phy_init()` 之后**（26.9.16 R1）。
/// 26.9.15 把它放在第一条，真机 TF 卡直接不挂载；那几十毫秒里没有任何堆分配，
/// 挪后不损失任何数据。
/// Start it. MUST sit AFTER `usb_storage_phy_init()` (26.9.16 R1). 26.9.15 called it
/// first and the field unit stopped mounting the TF card; those few dozen milliseconds
/// contain no heap allocations, so moving it later costs nothing measurable.
void pico_bootbb_start(void);

/// 1 Hz 轮询：host 一连上就把还没吐的点打出去。幂等，可高频调用（内部自己判时机）。
/// 1 Hz poll: spill whatever is not yet printed as soon as the host is heard. Idempotent
/// and cheap enough to call at any rate; it gates itself.
void pico_bootbb_poll(void);

/// 无条件重放一次（`boot-post` 时兜底：用户 40 s 后才开电脑也能看到）。
/// Force one full replay (`boot-post` backstop for a user who opens the terminal late).
void pico_bootbb_replay(void);

/// 记一条非堆事件（26.9.16 R2）。`code` 见 `pico_bootbb.c` 里的 BB_NOTE_*；
/// `a` 放错误码低 8 位，`b` 放位域（present / mounted / invalidated / probe_state）。
/// 定时器还没武装时是空操作；写满则丢弃并计数（输出里打印 dropped）。
/// Record one non-heap event (26.9.16 R2). `code` is a BB_NOTE_* constant; `a` carries
/// the low byte of an error code, `b` a bitfield (present / mounted / invalidated /
/// probe_state). No-op before the timer is armed; overflow is counted and reported.
void pico_bootbb_note(uint8_t code, uint8_t a, uint16_t b);

/// 是否真的在记录（false = 没拿到 PSRAM，已自我禁用）。
/// Whether recording is actually live (false = no PSRAM, self-disabled).
bool pico_bootbb_active(void);

/// 本次已经存了几个点（含第 0 点）。用于结构牙与宿主测试。
/// How many points were stored (including point 0). For structural teeth and host tests.
unsigned pico_bootbb_count(void);

#else  // !CONFIG_PICO_BOOTBB —— 全部退化成空 inline / everything is an empty inline

static inline void pico_bootbb_start(void) {}
static inline void pico_bootbb_poll(void) {}
static inline void pico_bootbb_replay(void) {}
static inline void pico_bootbb_note(uint8_t code, uint8_t a, uint16_t b) {
    (void)code; (void)a; (void)b;
}
static inline bool pico_bootbb_active(void) { return false; }
static inline unsigned pico_bootbb_count(void) { return 0; }

#endif  // CONFIG_PICO_BOOTBB

#ifdef __cplusplus
}
#endif
