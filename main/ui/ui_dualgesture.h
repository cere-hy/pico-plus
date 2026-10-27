/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：双指手势识别器（M4-A）。只接管 count==2，单指路径零接触。
 * 由主循环喂入触摸快照，产出「方向切换 / 字号步进 / 静默撤销」三种意图，
 * 不直接改变任何页面状态——动作出口在各 app 的 on_dual_gesture 里。
 *
 * English: Two-finger recognizer (M4-A). It owns count==2 only and never touches
 * the single-finger path. Fed by the main loop with touch snapshots, it emits
 * three intents - orientation toggle, font step, silent retract - and never
 * mutates page state itself; the action lives in each app's on_dual_gesture.
 *
 * 冻结（回正版 spec，过审后不再决策）：
 *  1. 双指横滑 = 切换横屏/竖屏（**不做翻页**，翻页已有单指路径）；
 *  2. 双指竖滑 = 字号 −1/+1 档对偶（上滑减、下滑加），单次手势最多 ±3 档；
 *  3. 状态机只有 DOWN2 / TRACK / FIRE / ABORT 四态，单指的长按/滑动/单击不进本层；
 *  4. 驱动零改动——CST836U 本就上报两点，只是旧应用层把 count>1 当取消丢掉。
 *
 * Frozen (the corrected spec, no re-deciding after review):
 *  1. Horizontal two-finger swipe = toggle landscape/portrait (NOT paging, which
 *     already has a single-finger path);
 *  2. Vertical two-finger swipe = font size -1/+1 step (up shrinks, down grows),
 *     at most +/-3 steps per gesture;
 *  3. The machine has exactly four non-idle states; single-finger press/swipe/tap
 *     stays out of this layer;
 *  4. Zero driver changes - the CST836U already reports two points; the old app
 *     layer merely discarded count>1 as a cancel.
 */
#pragma once
#include "app.h"

/* ---- 常量：全部集中于此，禁止散落魔数 / All constants live here; no stray magic numbers ---- */

/// 双指融合窗：第二指在此窗内落下才算双指手势；窗内抬手视为误触。
/// Fusion window: the second contact must land inside it; lifting inside it is a slip.
#define UI_G_DUAL_FUSE_MS 100u

/// 双指滑动的**总位移**死区（欧氏距离）：没到这个距离不定轴、不发任何事件。
/// 48（单轴）→ 60（总位移）修掉了 45° 时门槛被 0.7 倍放宽的问题；60 → 40 是真机
/// 手感反馈：2.0 迟滞下短促干脆的滑动被判死区、「像卡了一样」。40px 仍是抖动
/// （<10px）的数十倍，不会误触。
/// Dead zone on **total travel** (euclidean): no axis decision and no event below
/// it. 48 (per-axis) -> 60 (total) fixed the 45-degree gate being 0.7x too wide;
/// 60 -> 40 is the hardware feel report: at 2.0 hysteresis crisp short swipes fell
/// into the dead zone and felt "stuck". 40px is still tens of times the jitter (<10px).
#define UI_G_DUAL_SWIPE_TRIGGER_PX 40

/// 速度门（M5-0 真机数据 · 2026-10-27）：抬手净位移 / 按下时长 < **0.42 px/ms**
/// 判为「按住/沉降」，不是滑动 → ABORT。双指按住做框选姿势时，手指微抖会产生
/// 187–425px 净位移，仅靠 40px 死区挡不住，过去会被判成横滑而误翻横屏。
/// 真机两群零重叠：按住 0.10–0.394、快滑 0.478–3.3，谷底 0.394→0.478，取 0.42。
/// 整数比 21/50 避免浮点；判据 `dist*50 < 21*dt` 数学等价于 `dist/dt < 0.42`。
/// Speed gate (M5-0 hardware data): net travel / press duration < **0.42 px/ms**
/// means a hold/settle, not a swipe -> ABORT. A two-finger framing pose drifts
/// 187-425px from jitter, which the 40px dead zone alone cannot stop; it used to be
/// judged as a horizontal swipe and flipped the screen. Hardware clusters do not
/// overlap: holds 0.10-0.394 vs swipes 0.478-3.3, valley 0.394->0.478, so 0.42.
/// Integer ratio 21/50 avoids floating point; `dist*50 < 21*dt` == `dist/dt < 0.42`.
#define UI_G_DUAL_MIN_SPEED_NUM 21
#define UI_G_DUAL_MIN_SPEED_DEN 50

/// 主轴迟滞（置信层）：主轴位移必须比副轴大 **1.6 倍**才认轴（偏角 32° 锥内）。
/// 用整数比（分子 8 / 分母 5）避免浮点。
/// Axis hysteresis (confidence tier): the dominant axis must be at least **1.6x**
/// the other (a 32-degree cone). Integer ratio 8/5 keeps it float-free.
///
/// 历史：1.5（3/2）真机偶发串扰；2.0 收紧后串扰消失但手感"卡"（12 次滑动被丢，
/// 8 次是 dy 600-1000 的大纵滑）。1.6 是数据定的折中：32° 锥、真 45° 仍不达。
/// History: 1.5 (3/2) cross-talked on hardware; 2.0 killed the cross-talk but felt
/// "stuck" (12 swipes dropped, 8 of them big 600-1000px verticals). 1.6 is the
/// data-driven middle: 32-degree cone, true 45 degrees still excluded.
#define UI_G_DUAL_AXIS_RATIO_NUM 8
#define UI_G_DUAL_AXIS_RATIO_DEN 5

/// 模糊带兜底下限（C-guard）：主/副比 **≥1.15** 时按较大轴动作，把 1.15–1.6 这段
/// 「略偏大轴」的真实意图捞回来；1.0–1.15（含 45°）视为真模糊，静默丢弃（宁可不做）。
/// 整数比 23/20 = 1.15。
/// Fallback floor (C-guard): when the dominant/secondary ratio is **>= 1.15** act on
/// the dominant axis, recovering the "slightly dominant" real intents in 1.15-1.6;
/// 1.0-1.15 (including 45 degrees) stays truly ambiguous and is silently dropped.
/// Integer ratio 23/20 = 1.15.
#define UI_G_DUAL_FALLBACK_RATIO_NUM 23
#define UI_G_DUAL_FALLBACK_RATIO_DEN 20

/// 滑动距离 → 字号档位映射：每 120px 一档。**与 app_settings 的字号取值表是两个概念**：
/// 本常量只做手势位移的量化，落到字号时再按 BOOK_PX_STEP 换算。
/// Distance-to-step mapping: one font step per 120px. **A different concept from
/// app_settings' font size values**: this only quantifies gesture travel; the
/// conversion to pixels goes through BOOK_PX_STEP.
#define UI_G_SWIPE_STEP_PX 120

/// 单次手势最多跨 ±3 个字号档（防一划到底）。
/// At most +/-3 font steps per gesture (no one-slide-to-the-end).
#define UI_G_DUAL_SWIPE_MAX_DZ 3

/// FIRE 后冷却，防一次手势连发；同时兼作刷新期丢弃的时间跳变阈值。
/// Post-FIRE cooldown against repeat firing; also the refresh-gap threshold.
#define UI_G_COOLDOWN_MS 150u

/* ---- 状态 / States ---- */

typedef enum {
    UI_DUAL_IDLE,  ///< 静止 / At rest
    UI_DUAL_DOWN2, ///< 双指已落下，融合窗内 / Two contacts down, inside the fusion window
    UI_DUAL_TRACK, ///< 融合窗已过，跟踪位移 / Past the window, tracking travel
    UI_DUAL_FIRE,  ///< 提交动作（终止态，只存在一拍）/ Committed (terminal, one tick)
    UI_DUAL_ABORT, ///< 静默取消（终止态，只存在一拍）/ Silently dropped (terminal, one tick)
} ui_dual_state_t;

/* ---- 事件 / Events ---- */

typedef enum {
    UI_DUAL_EVT_NONE = 0,
    /// 静默撤销：双指成立瞬间发出，让已打开的词卡/浮层无声关掉，不触发查词、不落生词本。
    /// 单指**不挂起**——它照常即时派发，撤销只是把已经发生的事收回去。
    /// Silent retract: emitted the moment two fingers are established so an open
    /// card/sheet closes without a lookup or a vocab entry. The single finger is
    /// never suspended - it dispatches as usual; the retract only undoes it.
    UI_DUAL_EVT_RETRACT,
    /// 双指横滑：切换横屏/竖屏。/ Horizontal two-finger swipe: toggle orientation.
    UI_DUAL_EVT_ORIENT,
    /// 双指竖滑：字号步进，steps 为 ±1..±3。/ Vertical swipe: font step, +/-1..+/-3.
    UI_DUAL_EVT_FONT_STEP,
} ui_dual_evt_t;

typedef struct ui_dual_event_s {
    ui_dual_evt_t type; ///< 事件类型 / Event type
    int steps;          ///< UI_DUAL_EVT_FONT_STEP 的档位数（带符号，其余为 0）
                        ///< Steps for FONT_STEP (signed; 0 otherwise)
    /// 诊断：抬手判定用的最终净位移与判定结论。仅 type==NONE 且 judged 时表示
    /// 「判了但丢弃」（斜滑/死区），调用方据此打日志——本轮修的「偶尔串扰」正是
    /// 因为这里过去完全无打点，只能靠猜。
    /// Diagnostics: the final net travel and the verdict. type==NONE with judged
    /// set means "judged and dropped" (diagonal or dead zone) - the caller logs it.
    /// The cross-talk bug persisted precisely because nothing here was observable.
    int dx, dy;         ///< 抬手时的最终净位移 / final net travel at lift
    bool judged;        ///< 这一拍做了一次抬手判定 / a lift verdict happened this tick
} ui_dual_event_t;

/* ---- 识别器状态 / Recognizer state ---- */

typedef struct {
    ui_dual_state_t state; ///< 当前状态 / Current state
    int64_t t0_ms;         ///< 双指落下的时刻 / When the two contacts landed
    int64_t last_ms;       ///< 上一次喂入的时刻，用于刷新期丢弃 / Last feed time, for refresh gaps
    int64_t fire_ms;       ///< 上次 FIRE 的时刻，用于冷却 / Last FIRE time, for the cooldown
    int x0, y0;            ///< 落下时两指的中点 / Midpoint of the two contacts on landing
    /// 落下时两指的**欧氏间距**（px）。M5-0 打点：框选与双指手势的分界要靠它说话——
    /// 手势两指靠拢（间距小），框选两指分开按句首句尾（间距大）。**只记录、不参与
    /// 判定**：本轮只收分布，SEL_DIST 定值由真机数据说话，绝不预先写死。
    /// Euclidean gap between the two contacts at landing (px). M5-0 telemetry: the
    /// framing-vs-gesture split must be data-driven - gesture fingers sit close, a
    /// framing pair spreads wide. **Recorded only, never part of the verdict**: this
    /// round collects the distribution; SEL_DIST is set from hardware data, not guessed.
    int gap0;
    /// 最后一个**有效**两指中点。抬手那一拍驱动已清空 points（cst836u_touch_t 只保留
    /// x/y 单点），若在抬手时现算中点会得到 (0,0)、净位移全错——所以滑动期间必须
    /// 自己记住最后位置，抬手指令用这份记录判定。
    /// The last **valid** two-finger midpoint. On the lift tick the driver has already
    /// cleared points (cst836u_touch_t keeps only the single x/y), so computing the
    /// midpoint there would yield (0,0) and a nonsense net travel - hence the track
    /// keeps the last position and the lift verdict reads it.
    int x_last, y_last;
    int peak_steps;        ///< 判定出的档位数（带符号）/ Steps decided at the lift verdict
    int axis;              ///< 0=未定轴 1=横向 2=纵向 / 0=undecided 1=horizontal 2=vertical
    bool suppress;         ///< 吞掉后续单指，直到两指全部抬起（硬语义 2）
                           ///< Swallow later single-finger input until both lift (hard rule 2)
} ui_dual_t;

/// 清除状态；进出页面时调用。/ Clear state when entering or leaving a page.
void ui_dual_reset(ui_dual_t *dual);

/// 喂入一拍触摸快照；返回 true 表示 out 里有一个事件。
/// 每次最多一个事件；无触摸快照时返回 false 且不改状态。
/// Feed one tick; true means out carries an event. At most one event per call;
/// a missing snapshot returns false and leaves the state alone.
bool ui_dual_feed(ui_dual_t *dual, const app_ctx_t *ctx, ui_dual_event_t *out);

/// 本层是否正在占用触摸。为真时主循环**不得**把这一拍喂给单指识别器——
/// 这既保证「单指零接触」，也实现「抬起一指不恢复成单指」。
/// Whether this layer owns the touch. When true the loop must NOT feed this tick
/// to the single-finger recognizer - that keeps the single path untouched and
/// stops a lifted finger from reverting to single-finger semantics.
bool ui_dual_engaged(const ui_dual_t *dual);
