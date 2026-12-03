/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：34 批 —— 遥控事件 24 B 编码器实现（纯 C，零 ESP-IDF 依赖，可宿主编译）。
 * 只做字节布局与 seq 计数，不发包、不碰 BLE、不读写 NVS。
 *
 * English: implementation of the 24 B remote-event encoder. Byte layout and the
 * seq counter only - no BLE, no NVS, no sending.
 */
#include "remote_evt.h"

#include <string.h>

static uint32_t s_seq; // BSS 清零：上电首帧 seq = 0 / starts at 0 after power-on

static void put_u32le(uint8_t *b, uint32_t v) {
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
}

size_t remote_evt_encode(uint8_t *out, size_t cap, uint8_t event, uint8_t flags,
                         uint32_t ts_ms, uint32_t param, uint32_t seq) {
    if (out == NULL || cap < REMOTE_EVT_LEN) return 0;
    memset(out, 0, REMOTE_EVT_LEN); // reserved[22..23] 恒 0 由清零保证
    out[0] = (uint8_t)REMOTE_EVT_MAGIC0;
    out[1] = (uint8_t)REMOTE_EVT_MAGIC1;
    out[2] = (uint8_t)REMOTE_EVT_OP;
    out[3] = (uint8_t)REMOTE_EVT_VER;
    out[4] = event;
    out[5] = flags;
    put_u32le(out + 6, ts_ms);  // ts 低 4 字节
    put_u32le(out + 10, 0u);    // ts 高 4 字节恒 0（开机毫秒不会溢出 32 位）
    put_u32le(out + 14, param);
    put_u32le(out + 18, seq);
    return REMOTE_EVT_LEN;
}

uint32_t remote_evt_next_seq(void) {
    const uint32_t seq = s_seq;
    s_seq = seq + 1u; // 32 位自然回绕
    return seq;
}

void remote_evt_seq_reset_for_test(uint32_t seq) {
    s_seq = seq;
}
