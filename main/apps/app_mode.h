/*
 * SPDX-License-Identifier: Apache-2.0
 * 64：传输功能模式隔离的启动标志（NVS）。阅读系统写标志后重启，app_main 最早期
 * 据此进入单功能传输分支；退出清标志再重启回阅读。计数用于崩溃逃生阀：
 * 进场前读到 >=2 → 只清标志回 normal；mode ready 或重新请求时计数清零。
 * 64: boot flag for transfer-mode isolation (NVS). The reading system writes the
 * flag and restarts; app_main branches into a single-purpose transfer scene at the
 * earliest point; exit clears the flag and restarts back to reading. A counter is
 * the crash escape valve: >=2 before entry clears only the flag and boots normal;
 * mode-ready or a fresh request resets the counter.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    APP_BOOT_NORMAL = 0,
    APP_BOOT_WIFI = 1,
    APP_BOOT_HOTSPOT = 2,
    APP_BOOT_USB = 3,
} app_boot_mode_t;

/// 启动决策：在 app_main 最早期调用。读标志与计数、维护逃生阀并落日志。
/// Boot decision at the earliest point of app_main: read flag + counter, apply the
/// escape valve, and log (boot mode: ... / mode forced clear (count=2)).
app_boot_mode_t app_boot_mode_begin(void);

/// 阅读系统请求重启进入某传输场：写标志并提交，成功才打 `mode flag: set <name>`。
/// 提交失败返回 false，调用方不得重启。
/// Request a restart into a transfer scene: write + commit; logs `mode flag: set`
/// only on success. False means the caller must not restart.
bool app_boot_mode_set(app_boot_mode_t mode);

/// 退出传输模式：清标志并提交（不重启，调用方负责重启）。
bool app_boot_mode_clear(void);

/// 传输场就绪：打 `mode ready: <name>` 并清零计数。
void app_boot_mode_ready(app_boot_mode_t mode);

/// 名称：normal / wifi / hotspot / usb。
const char *app_boot_mode_name(app_boot_mode_t mode);

/// 64 A1/B5：确认覆盖层「即将重启进入 XX 模式」。0=取消 1=确认 -1=未命中。
void app_boot_confirm_draw(uint8_t *fb, app_boot_mode_t mode);
int app_boot_confirm_hit(uint16_t x, uint16_t y);
