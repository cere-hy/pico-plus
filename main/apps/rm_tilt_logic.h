/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：37 批 —— 倾斜判定状态机（纯逻辑，零 ESP-IDF 依赖，可宿主编译）。
 *
 * 为什么把判定从驱动里抽出来：SC7A20H 只给三轴 mg，不给「左倾/右倾」这种业务量。
 * 阈值、保持时间、冷却、回中重新武装是一组**可被时间轴逐拍验证**的规则，宿主喂
 * 一串 (x,y,z,now) 就能把全路径走完；真机上唯一不可预测的只有「人手多抖」。
 * 与 35 批把方向几何抽成 RemoteSwipeGeometry 是同一个理由：判据要能被咬住。
 *
 * 角度：roll = atan2(ax, sqrt(ay²+az²))，用映射后的设备坐标（read_pico_accel_read
 * 已把芯片轴转成设备轴）。这个式子对俯仰不敏感——把设备从平放到立起来的过程中，
 * 分母跟着变，roll 仍然只反映「左右歪」。
 *
 * 四道闸，缺一道就有误触发：
 *   ① EMA 低通（轻晃不触发）
 *   ② 越阈值且**同侧**持续 ≥ hold_ms（甩一下不触发）
 *   ③ 触发后 CD cd_ms 内不触发
 *   ④ CD 到期还不够，必须回中 <rearm_deg 才重新武装（歪住不连发）
 *
 * English: pure tilt state machine - EMA, same-side hold, cooldown, re-arm on
 * return-to-centre. Zero ESP-IDF dependencies so the host can drive it tick by tick.
 */
#ifndef RM_TILT_LOGIC_H
#define RM_TILT_LOGIC_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "remote_evt.h"

/// 档位：初始 25°，真机三选（20/25/30）。改这一个常量就换档，不动判定逻辑。
#define RM_TILT_DEG_DEFAULT 25.0f
#define RM_TILT_DEG_MIN 20.0f
#define RM_TILT_DEG_MAX 30.0f
/// 越阈值后必须保持的时长。/ Must stay past the threshold this long.
#define RM_TILT_HOLD_MS 200u
/// 触发后的冷却。/ Cooldown after a fire.
#define RM_TILT_CD_MS 1500u
/// 回中判定：小于这个角度才算「回中」，才允许重新武装。
#define RM_TILT_REARM_DEG 15.0f
/// EMA 系数：25 Hz 下约 3 拍收敛，能压掉手抖又不拖慢 200 ms 的保持判定。
#define RM_TILT_EMA_ALPHA 0.35f

/// 符号：设备 +x 朝右。正 roll = 右倾 = event 11。真机若方向相反，只翻这一处，
/// 不动几何、不动阈值——35 批的教训是「方向错了别去改几何」。
#ifndef RM_TILT_SIGN
#define RM_TILT_SIGN (+1.0f)
#endif

typedef struct {
    float thresh_deg;
    float rearm_deg;
    uint32_t hold_ms;
    uint32_t cd_ms;
    bool ema_ready;
    float ax, ay, az;      ///< 滤波后的 mg / filtered mg
    int8_t lean;           ///< 0 未越阈；-1 左；+1 右
    uint32_t lean_since;
    bool cooling;
    uint32_t cool_until;
    bool centered;         ///< 冷却期内是否已回中（false = 仍歪着，不许重新武装）
} rm_tilt_t;

static inline void rm_tilt_init(rm_tilt_t* s, float thresh_deg) {
    if (!s) return;
    s->thresh_deg = thresh_deg > 0.0f ? thresh_deg : RM_TILT_DEG_DEFAULT;
    s->rearm_deg = RM_TILT_REARM_DEG;
    s->hold_ms = RM_TILT_HOLD_MS;
    s->cd_ms = RM_TILT_CD_MS;
    s->ema_ready = false;
    s->ax = s->ay = s->az = 0.0f;
    s->lean = 0;
    s->lean_since = 0;
    s->cooling = false;
    s->cool_until = 0;
    s->centered = true;
}

/// 左右倾角（度，带符号）。传入的是**设备坐标**的 mg 值。
static inline float rm_tilt_roll_deg(float ax, float ay, float az) {
    const float horiz = sqrtf(ay * ay + az * az);
    // 完全失重（自由落体）时 atan2(0,0)=0，判为回中——不会误触发。
    return atan2f(ax, horiz) * 57.2957795f * RM_TILT_SIGN;
}

/**
 * 喂一拍。返回 0（无事件）或 REMOTE_EV_TILT_L / REMOTE_EV_TILT_R。
 * 时间由调用方给（毫秒，允许 32 位回绕），所以宿主可以用假时钟走完整条时间轴。
 */
static inline uint8_t rm_tilt_step(rm_tilt_t* s, float ax, float ay, float az, uint32_t now_ms) {
    if (!s) return 0u;

    if (!s->ema_ready) {
        s->ax = ax;
        s->ay = ay;
        s->az = az;
        s->ema_ready = true;
    } else {
        s->ax += (ax - s->ax) * RM_TILT_EMA_ALPHA;
        s->ay += (ay - s->ay) * RM_TILT_EMA_ALPHA;
        s->az += (az - s->az) * RM_TILT_EMA_ALPHA;
    }

    const float roll = rm_tilt_roll_deg(s->ax, s->ay, s->az);
    const float mag = fabsf(roll);

    // 回中：清掉候选侧，并给冷却期留一个「可以重新武装」的凭据。
    if (mag < s->rearm_deg) {
        s->lean = 0;
        s->centered = true;
    }

    if (s->cooling) {
        if ((int32_t)(now_ms - s->cool_until) < 0) return 0u;
        if (!s->centered) return 0u; // 时间到了但人还歪着：继续等回中
        s->cooling = false;
    }

    if (mag < s->thresh_deg) {
        s->lean = 0;
        return 0u;
    }

    const int8_t side = roll > 0.0f ? 1 : -1;
    if (s->lean != side) {
        s->lean = side;
        s->lean_since = now_ms;
        return 0u; // 换边 / 刚越阈：重新计时
    }
    if ((int32_t)(now_ms - s->lean_since) < (int32_t)s->hold_ms) return 0u;

    s->lean = 0;
    s->cooling = true;
    s->cool_until = now_ms + s->cd_ms;
    s->centered = false;
    return side > 0 ? (uint8_t)REMOTE_EV_TILT_R : (uint8_t)REMOTE_EV_TILT_L;
}

#endif // RM_TILT_LOGIC_H
