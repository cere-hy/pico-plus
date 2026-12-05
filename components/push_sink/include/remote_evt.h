/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：34 批 —— 纯按键遥控事件的 24 B 独立编码器（纯 C，无 ESP-IDF 依赖）。
 *
 * 为什么单独一个编码器：既有 STATUS 编解码上限是 `PUSH_STATUS_MAX = 16u`
 * （push_proto.h:680），24 B 帧走 `push_status_encode` 会被判超长直接拒绝——
 * 那正是「发了但手机没反应」的第二种形态。遥控帧因此**不复用** STATUS 编码器，
 * 也不复用其发送入口，只共用 STATUS 特征的裸 notify 通道。
 *
 * 帧契约（000-45 契约更正 + 34 批令，逐字节固定）：
 *   [0..1]  magic = 0x50 0x52 ('P''R')   STATUS 通道上的新帧族
 *   [2]     op    = 0x1F                 族内自解释，与 0x10..0x1E 零重叠
 *   [3]     ver   = 1                    不匹配由接收端拒收
 *   [4]     event (1 B, 1..255)
 *   [5]     flags (1 B)                  本批恒 0
 *   [6..13] ts    (u64 LE)               开机毫秒；低 4 字节来自 millis()，高 4 字节 0
 *   [14..17] param(u32 LE)               37 批起：倾斜事件携带「当前模式」0 视频 / 1 阅读；
 *                                        其余事件恒 0
 *   [18..21] seq  (u32 LE)               上电从 0 起、不写 NVS、32 位自然回绕
 *   [22..23] reserved = 0                接收端忽略不校验
 *
 * English: standalone 24 B encoder for pure-key remote events. The existing STATUS
 * codec caps at PUSH_STATUS_MAX = 16 u, so a 24 B frame through push_status_encode
 * is rejected as oversize - the second form of "sent but the phone does nothing".
 * The remote frame therefore keeps its own encoder and its own send entry, sharing
 * only the bare notify channel of the STATUS characteristic.
 */
#ifndef REMOTE_EVT_H
#define REMOTE_EVT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// 帧长（固定 24 B）/ Fixed frame length.
#define REMOTE_EVT_LEN 24u

#define REMOTE_EVT_MAGIC0 0x50u ///< 'P'
#define REMOTE_EVT_MAGIC1 0x52u ///< 'R'
#define REMOTE_EVT_OP 0x1Fu     ///< STATUS 通道新帧族 op
#define REMOTE_EVT_VER 1u       ///< 协议版本

/// 事件号基线（1..9 冻结语义；面板定稿后只追加，不改旧号）。
/// Event baseline: 1..9 are frozen; the panel may append, never renumber.
#define REMOTE_EV_PLAY 1u
#define REMOTE_EV_PAUSE 2u
#define REMOTE_EV_PREV 3u
#define REMOTE_EV_NEXT 4u
#define REMOTE_EV_VOL_UP 5u
#define REMOTE_EV_VOL_DOWN 6u
#define REMOTE_EV_PAGE 7u
#define REMOTE_EV_BACK 8u
#define REMOTE_EV_HOME 9u
/// 37 批体感：左倾 / 右倾。param 携带当前模式（0 视频 / 1 阅读），事件号本身
/// 不区分模式——「同一个倾角，在两种模式下做不同的事」由接收端按 param 路由。
/// Tilt left/right, 37th batch. The event never encodes the mode; param does.
#define REMOTE_EV_TILT_L 10u
#define REMOTE_EV_TILT_R 11u
/// 事件号上界（含）：发送前的合法性判据与测试共用这一个数，不各写一份。
#define REMOTE_EV_MAX REMOTE_EV_TILT_R

/**
 * 编码一帧。cap 不足 REMOTE_EVT_LEN 返回 0（不写越界）。
 * ts_ms 取开机毫秒，内部只写低 32 位、高 32 位填 0；param 本批恒 0 由调用方给。
 * 返回写入字节数（成功恒为 REMOTE_EVT_LEN）。
 */
size_t remote_evt_encode(uint8_t *out, size_t cap, uint8_t event, uint8_t flags,
                         uint32_t ts_ms, uint32_t param, uint32_t seq);

/**
 * 取下一个 seq：上电从 0 起，每帧 +1，32 位自然回绕，**不写 NVS**（设备重启归零，
 * 接收端首帧无条件接受 + diff==0 判重已覆盖）。
 */
uint32_t remote_evt_next_seq(void);

/// 仅测试用：把 seq 计数器置回指定值（生产路径不调用）。
void remote_evt_seq_reset_for_test(uint32_t seq);

#ifdef __cplusplus
}
#endif

#endif // REMOTE_EVT_H
