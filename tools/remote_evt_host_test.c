/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：34 批 —— 遥控事件 24 B 编码器宿主用例（独立二进制，不改既有 push_sink
 * 宿主用例与门禁脚本；13 冻结件一字未动）。
 *
 * 咬四件事：逐字节布局 / seq 上电 0 起与 32 位回绕 / 24 B 超过 STATUS 16 B 上限
 * （"必须独立入口"的硬理由）/ 既有 STATUS 帧首字节不受影响（0x1A、0x12、0x13）。
 */
#include <stdio.h>
#include <string.h>

#include "push_proto.h"
#include "remote_evt.h"

static int s_checks;
static int s_red;

#define CHECK(cond)                                                          \
    do {                                                                     \
        ++s_checks;                                                          \
        if (!(cond)) {                                                       \
            ++s_red;                                                         \
            printf("[FAIL] %s:%d  %s\n", __FILE__, __LINE__, #cond);         \
        }                                                                    \
    } while (0)

int main(void) {
    uint8_t f[REMOTE_EVT_LEN];
    const size_t n = remote_evt_encode(f, sizeof f, REMOTE_EV_BACK, 0u, 0x12345678u, 0u, 0u);
    CHECK(n == REMOTE_EVT_LEN);
    CHECK(f[0] == 0x50u && f[1] == 0x52u);            // magic 'P''R'
    CHECK(f[2] == 0x1Fu && f[3] == 1u);               // op 0x1F / ver 1
    CHECK(f[4] == REMOTE_EV_BACK && f[5] == 0u);      // event 8 / flags 0
    CHECK(f[6] == 0x78u && f[7] == 0x56u && f[8] == 0x34u && f[9] == 0x12u);
    CHECK(f[10] == 0u && f[11] == 0u && f[12] == 0u && f[13] == 0u); // ts 高 4 字节恒 0
    CHECK(f[14] == 0u && f[17] == 0u);                                // param 占位
    CHECK(f[18] == 0u && f[21] == 0u);                                // seq 首帧 0
    CHECK(f[22] == 0u && f[23] == 0u);                                // reserved

    // 先测「上电首帧 = 0」：此时计数器还没被 reset 过，测的才是 BSS 初值本身。
    CHECK(remote_evt_next_seq() == 0u);
    CHECK(remote_evt_next_seq() == 1u);
    remote_evt_seq_reset_for_test(0xFFFFFFFEu);
    CHECK(remote_evt_next_seq() == 0xFFFFFFFEu);
    CHECK(remote_evt_next_seq() == 0xFFFFFFFFu);
    CHECK(remote_evt_next_seq() == 0u); // 32 位自然回绕

    uint8_t small[REMOTE_EVT_LEN - 1];
    memset(small, 0xAA, sizeof small);
    CHECK(remote_evt_encode(small, sizeof small, REMOTE_EV_PLAY, 0u, 0u, 0u, 0u) == 0);
    CHECK(small[0] == 0xAAu); // 拒绝时不越界写

    // 回归：既有 STATUS 帧编码一字未动
    uint8_t st[PUSH_STATUS_MAX];
    CHECK(push_status_encode(PUSH_ST_DONE, NULL, 0u, st, sizeof st) >= 1u && st[0] == PUSH_ST_DONE);
    CHECK(push_status_encode(PUSH_ST_ERR, NULL, 0u, st, sizeof st) >= 1u && st[0] == PUSH_ST_ERR);
    CHECK(PUSH_ST_AI_SCENE == 0x1Au && PUSH_ST_DONE == 0x12u && PUSH_ST_ERR == 0x13u);

    // 35 批 32d（固件半）：Page 键固定 param=0 —— 方向编码留给后续事件号，
    // 不改 1..9 语义。帧内 [14..17] 必须是四个零。
    const size_t np = remote_evt_encode(f, sizeof f, REMOTE_EV_PAGE, 0u, 0x11223344u, 0u, 1u);
    CHECK(np == REMOTE_EVT_LEN && f[4] == REMOTE_EV_PAGE);
    CHECK(f[14] == 0u && f[15] == 0u && f[16] == 0u && f[17] == 0u);

    // 硬理由：24 B 放不进 16 B STATUS 上限 → 必须独立入口
    CHECK(REMOTE_EVT_LEN > PUSH_STATUS_MAX);
    CHECK(push_status_encode(PUSH_ST_DONE, NULL, 0u, st, sizeof st) <= PUSH_STATUS_MAX);

    printf("remote_evt_host_test: %d checks, %d red\n", s_checks, s_red);
    return s_red == 0 ? 0 : 1;
}
