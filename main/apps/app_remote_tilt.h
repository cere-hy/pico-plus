/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：37 批 —— 体感（倾斜）采集任务。只做「采样 + 喂判定 + 回调事件」，
 * 判定规则全在 rm_tilt_logic.h（纯逻辑、宿主可测），本文件是唯一碰硬件的一层。
 *
 * 生命周期按令文：开关开才起任务；关 / 退页 / 断连一律 stop → 删任务 + 传感器
 * 下电（power-down）。不开着传感器空转，是这一批的电源纪律。
 *
 * English: the tilt sampling task. Pure judgement lives in rm_tilt_logic.h; this
 * file is the only hardware-touching layer. Start on switch-on; stop (delete the
 * task and power the sensor down) on switch-off, page exit or link loss.
 */
#ifndef APP_REMOTE_TILT_H
#define APP_REMOTE_TILT_H

#include <stdbool.h>
#include <stdint.h>

#include "sc7a20h.h"

#ifdef __cplusplus
extern "C" {
#endif

/// 采样周期 40 ms = 25 Hz（与判定里的保持/冷却同一时间基准）。
#define RM_TILT_PERIOD_MS 40u

/**
 * 起采集：上电 → 应用 25 Hz 配置 → 建任务。
 * on_event 在**任务上下文**被调用，只允许做「发帧 + 置一个待回执标记」这类
 * 短动作；画屏、改 NVS 一律回主循环做。
 * deg = 触发那一刻的滤波后倾角（带符号，竖屏直立为 0），只用于日志判读。
 * 返回 false：无传感器句柄 / 已在跑 / 配置失败。
 */
bool app_remote_tilt_start(sc7a20h_handle_t acc, void (*on_event)(uint8_t ev, float deg));

/// 停采集：删任务 → 传感器下电。重复调用安全（幂等）。
void app_remote_tilt_stop(void);

/// 是否在跑（供页面与判据读取；不表示传感器一定在采样，读取错误自会停帧）。
bool app_remote_tilt_running(void);

/// 模式记忆：41 批二态 0 = 视频 / 1 = 鼠标（阅读并入鼠标、网格下线）。持久化在 NVS（偏好项，非电源项）。
uint8_t app_remote_tilt_mode(void);
void app_remote_tilt_set_mode(uint8_t mode);

#ifdef __cplusplus
}
#endif

#endif // APP_REMOTE_TILT_H
