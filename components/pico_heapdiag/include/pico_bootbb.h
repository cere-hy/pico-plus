/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：开机黑匣子（26.9.15 B1）。把开机前 20 秒的**内部堆水位**先存进 PSRAM，
 * 等 USB 连上再吐出来——因为这台机器的日志通道会在 RST 时物理消失。
 * English: boot blackbox (26.9.15 B1). Records the internal heap watermark over the
 * first 20 seconds into PSRAM and spills it once USB is back - this board's log
 * channel physically disappears on reset.
 *
 * 为什么需要它（三条都查过，不是推测）：
 *   1. `CONFIG_ESP_CONSOLE_UART_NUM=-1` + `SECONDARY_NONE=y`：日志只有 USB-Serial-JTAG
 *      一条通道，RST 后主机侧 COM 口随之消失；
 *   2. `usb_storage.c` 里 SD 卡的 `d0 = GPIO_NUM_44`，而 GPIO44 正是 U0TXD——
 *      「接个 USB-UART 桥抓 UART0」这条路被 TF 卡占死了；
 *   3. `usb_serial_jtag_vfs.c` 的 write 在未连接时直接 `errno=EIO; return -1`，
 *      **一个字节都不进 FIFO**，所以那些日志不是「丢了」，是从未写出。
 * 结果：真机上永远看不到 `app_main` 第一秒，而「吃掉 10 KB 的那个分配」恰好在那里。
 *
 * Why it exists (all three verified, none inferred):
 *   1. Console is USB-Serial-JTAG only (UART disabled); the host COM port vanishes on reset.
 *   2. The SD card owns GPIO44, which is U0TXD - an external UART bridge cannot be wired in.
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
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/// 采样点数上限。20 s / 200 ms = 100 个「时刻」，但只在数值变化时才真正落一个点，
/// 所以 64 个点通常够用；写满则停止记录并在输出里标 truncated。
/// Upper bound on stored points. 100 instants over 20 s, but a point is stored only when
/// the numbers CHANGE; 64 is normally plenty. When full, recording stops and the output
/// says so.
#define PICO_BOOTBB_POINTS 64

/// 采样周期（µs）。200 ms 足够分辨「在哪一秒掉的」，又不至于把 heap 锁抢坏。
/// Sampling period. 200 ms resolves "which second" without hammering the heap lock.
#define PICO_BOOTBB_PERIOD_US 200000

/// 首次允许打印的时刻（µs）。实测 RST→COM7 回来约 4 s，在这之前打也是白打。
/// Earliest instant we may print. The measured RST→COM7 reconnect is about 4 s; printing
/// before that would be writing into a disconnected port.
#define PICO_BOOTBB_FIRST_US 4000000LL

/// 放弃等待的时刻（µs）。60 s 还没人听就记一行 GAVE UP——但缓冲不释放，`replay()` 仍可用。
/// Give-up instant. With nobody listening for 60 s we log one GAVE UP line, but keep the
/// buffer so `replay()` still works.
#define PICO_BOOTBB_GIVEUP_US 60000000LL

/// 启动黑匣子。**必须在 `app_main` 的第一条语句调用**——早于 `usb_storage_phy_init()`，
/// 也就是早于 `fw:` 版本串，那是目前能拿到的最早时刻。
/// Start it. Call it as the FIRST statement of `app_main`, before `usb_storage_phy_init()`
/// and therefore before the `fw:` banner - the earliest instant reachable from app code.
void pico_bootbb_start(void);

/// 1 Hz 轮询：host 一连上就把还没吐的点打出去。幂等，可高频调用（内部自己判时机）。
/// 1 Hz poll: spill whatever is not yet printed as soon as the host is heard. Idempotent
/// and cheap enough to call at any rate; it gates itself.
void pico_bootbb_poll(void);

/// 无条件重放一次（`boot-post` 时兜底：用户 40 s 后才开电脑也能看到）。
/// Force one full replay (`boot-post` backstop for a user who opens the terminal late).
void pico_bootbb_replay(void);

/// 是否真的在记录（false = 没拿到 PSRAM，已自我禁用）。
/// Whether recording is actually live (false = no PSRAM, self-disabled).
bool pico_bootbb_active(void);

/// 本次已经存了几个点（含第 0 点）。用于结构牙与宿主测试。
/// How many points were stored (including point 0). For structural teeth and host tests.
unsigned pico_bootbb_count(void);

#ifdef __cplusplus
}
#endif
