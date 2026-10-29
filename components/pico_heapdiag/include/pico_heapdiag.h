/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：内部堆取证（26.9.13 P0-d）。把「内部堆的块分布」在**事件发生的那一刻**
 * 打到串口，而不是等到事后猜。
 * English: Internal-heap evidence (26.9.13 P0-d). Prints the internal heap's block
 * layout at the instant the event happens instead of guessing about it later.
 *
 * 为什么要有这个组件：26.9.12 的取证函数埋在 ble_page_turner.c 里且是 static，
 * 只在「翻页器 BLE 起栈被拒」那条路上触发；而真机上失败的是手机推送那条路
 * （push_sink），两条路两套闸门。结果就是：面板说红（14.0 K）、闸门一行输出都
 * 没有、广播却起来了——手里没有一个数字能回答「谁放行的」。
 * 于是把同一份实现提成公共组件，所有相关站点共用一份口径、一份限额。
 * Why this component exists: 26.9.12's dump lived as a static function inside
 * ble_page_turner.c and fired only on the page-turner's start-gate refusal - while
 * the field failure was on the phone-push path (push_sink), which has its own gate.
 * The result: the panel read red (14.0 K), the gate printed nothing, and the radio
 * came up anyway - not one number on the wire could answer "who let it through".
 * One implementation, shared by every relevant site, one format, one budget.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/// 每个站点最多打几份（含逐块清单的那一份）。退避重试可能 30 s 一次，不限额会
/// 把串口刷满、把真正的上下文冲掉——取证的价值在于「第一次」，不在于「每一次」。
/// Per-site dump budget (including the one carrying the block list). Retries back
/// off 30 s at a time; without a cap the dumps would bury the surrounding context,
/// and the value of evidence is in the FIRST occurrence, not in every one.
#define PICO_HEAP_DUMP_PER_SITE 2

/// 全系统最多几份。四个站点各两份正好 8；多出来的站点不会挤掉前面已经打过的。
/// System-wide cap. Four sites at two each is exactly eight; extra sites can never
/// push out dumps that already went out.
#define PICO_HEAP_DUMP_TOTAL 8

/// 打一份内部堆证据。
///
/// @param site 站点名，稳定不改（离线统计按它分组）：`ble-start` / `push-precheck`
///             / `push-bypass` / `push-adv` / `push-connect` / `push-disc` /
///             `transfer-enter`。
/// @param who  调用方路径，形如 `app_transfer:push_button_action`。**这是 26.9.13
///             要抓的那个字段**：闸门被跳过时，只有它能说明「谁放行的」。
///
/// 输出两段：
///   1) 一行摘要（永远打）：站点、调用方、内部 free/largest/碎片率、PSRAM free/largest；
///   2) 逐块清单（只用 `heap_caps_print_heap_info`，每站点第一份打，且受总限额约束）。
///
/// @param site Stable site name used by offline grouping.
/// @param who  Caller path, e.g. `app_transfer:push_button_action` - the field this
///             round exists for: when a gate is skipped, only this says who skipped it.
void pico_heap_dump(const char *site, const char *who);

/// 本次开机已经打了几份（含被限额挡掉的调用？不含——只数真正打出去的）。
/// How many dumps actually went out this boot (blocked calls are not counted).
unsigned pico_heap_dump_count(void);

#ifdef __cplusplus
}
#endif
