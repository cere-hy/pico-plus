/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：双指状态机的实现（M4-A）。四态：DOWN2 → TRACK → FIRE / ABORT。
 * English: Two-finger state machine (M4-A). Four states: DOWN2 -> TRACK -> FIRE / ABORT.
 */
#include "ui_dualgesture.h"
#include <stddef.h> // NULL：不依赖 app.h 的传递包含 / NULL without relying on app.h

/// 钳位到 ±UI_G_DUAL_SWIPE_MAX_DZ。/ Clamp to +/-UI_G_DUAL_SWIPE_MAX_DZ.
static int clamp_steps(int n) {
    if (n > UI_G_DUAL_SWIPE_MAX_DZ) return UI_G_DUAL_SWIPE_MAX_DZ;
    if (n < -UI_G_DUAL_SWIPE_MAX_DZ) return -UI_G_DUAL_SWIPE_MAX_DZ;
    return n;
}

static int abs_i(int v) { return v < 0 ? -v : v; }

/// 整数平方根（无浮点、无 libm 依赖）：逐位法，O(log v)。两指间距只需整像素，
/// 完全不值得为一个日志字段把浮点拖进这个纯整数模块。
/// Integer square root (float- and libm-free) by the bitwise method, O(log v).
/// The contact gap only needs whole pixels - not worth dragging floating point into
/// this otherwise pure-integer module for one telemetry field.
static int isqrt_i(int v) {
    if (v <= 0) return 0;
    int r = 0;
    int bit = 1 << 30;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else r >>= 1;
        bit >>= 2;
    }
    return r;
}

/// 两指落下时的欧氏间距；不足两点退化为 0。M5-0 打点专用，不影响判定。
/// Euclidean gap at landing; degrades to 0 with fewer than two contacts. M5-0
/// telemetry only - never feeds the verdict.
///
/// 26.9.5：判据改为喊 ui_dual_two_valid()。此前这里自己抄一份「严格版」（count>=2
/// 且两个 active），状态机却用「宽松版」（只看 count>=2）——同一件事两套判据，
/// 同一份 fill 文件里两个真相源。这类双定义的代价已经在 round2 结账：48% 的判定走了
/// 归零帧。现在两处都喊同一个函数，改判据只有一处可改。
/// 26.9.5: the predicate now calls ui_dual_two_valid(). This spot used to carry its
/// own copy of the strict form (count>=2 AND both active) while the machine used the
/// loose one (count>=2 only) - one fact, two predicates, two sources of truth in one
/// file. Round 2 priced that mistake at 48% of all verdicts going through a zeroed
/// frame. Both call sites now share one function, so there is one place to change.
static int two_point_gap(const cst836u_touch_t *t) {
    if (ui_dual_two_valid(t)) {
        const int dx = (int)t->points[0].x - (int)t->points[1].x;
        const int dy = (int)t->points[0].y - (int)t->points[1].y;
        return isqrt_i(dx * dx + dy * dy);
    }
    return 0;
}

// 定轴阈值必须小于一档距离：否则会出现"已经定了纵向轴、却连一档都凑不满"的空窗，
// 用户滑了却什么也没发生。/ The axis threshold must be shorter than one step, or a
// swipe can lock the vertical axis without ever reaching a step - the user swipes
// and nothing happens.
_Static_assert(UI_G_DUAL_SWIPE_TRIGGER_PX < UI_G_SWIPE_STEP_PX,
               "axis lock must trigger before a full font step is possible");
// 迟滞必须大于 1：等于 1 就是"谁大谁赢"，45° 斜滑会随机定轴——本次真机串扰的
// 直接成因。/ Hysteresis must exceed 1: at exactly 1 it is "largest wins" and a
// 45-degree swipe picks an axis at random - the direct cause of the cross-talk.
_Static_assert(UI_G_DUAL_AXIS_RATIO_NUM > UI_G_DUAL_AXIS_RATIO_DEN,
               "axis hysteresis must be strictly greater than 1.0");
// 兜底下限必须大于 1（否则 45° 也会开火，等于退回 C-full），且必须严格小于置信
// 迟滞（否则置信层永远走不到、1.6 形同虚设）。
// The fallback floor must exceed 1 (else 45 degrees fires, i.e. C-full), and must sit
// strictly below the confidence hysteresis (else the confidence tier is unreachable).
_Static_assert(UI_G_DUAL_FALLBACK_RATIO_NUM > UI_G_DUAL_FALLBACK_RATIO_DEN,
               "fallback floor must be strictly greater than 1.0 (no C-full)");
_Static_assert(UI_G_DUAL_AXIS_RATIO_NUM * UI_G_DUAL_FALLBACK_RATIO_DEN >
                   UI_G_DUAL_FALLBACK_RATIO_NUM * UI_G_DUAL_AXIS_RATIO_DEN,
               "fallback floor must sit below the confidence hysteresis");

/// 两指中点的整数坐标；**返回是否真的算出了中点**（26.9.5 起带返回值）。
/// Integer midpoint of the two contacts; now also reports whether it really computed
/// one (since 26.9.5).
///
/// 旧行为是「点数不足就退化成首点」——这条退化路径正是归零事故的传送带：抬手帧
/// count 仍是 2 但两个触点都已 inactive，它把中点算成 (0,0)，调用方照单全收写进
/// x_last。现在没有有效两点就**返回 false、一个字节都不写**，退化行为从「静默产出
/// 一个看起来合法的值」变成「显式报错」—— call site 必须决定怎么办，而不是假装
/// (0,0) 是一次正常观测。（(0,0) 是合法的左上角坐标，靠它做哨兵值本来就站不住。）
/// The old form degraded to the first contact when fewer than two were valid - and
/// that fallback was the conveyor belt of the zero-drift accident: on the lift tick
/// count is still 2 while both contacts are inactive, so it computed (0,0) and the
/// caller stored it as the last valid midpoint. Now a missing pair returns false and
/// writes nothing: the degenerate case becomes an explicit "cannot answer" instead of
/// silently producing a plausible value, forcing the caller to decide. ((0,0) is a
/// legal top-left coordinate, so using it as a sentinel was never sound.)
static bool midpoint(const cst836u_touch_t *t, int *mx, int *my) {
    if (!ui_dual_two_valid(t)) return false;
    *mx = ((int)t->points[0].x + (int)t->points[1].x) / 2;
    *my = ((int)t->points[0].y + (int)t->points[1].y) / 2;
    return true;
}

void ui_dual_reset(ui_dual_t *dual) {
    if (dual == NULL) return;
    *dual = (ui_dual_t){0};
}

bool ui_dual_engaged(const ui_dual_t *dual) {
    return dual != NULL && (dual->state != UI_DUAL_IDLE || dual->suppress);
}

bool ui_dual_feed(ui_dual_t *dual, const app_ctx_t *ctx, ui_dual_event_t *out) {
    if (dual == NULL || ctx == NULL || ctx->touch == NULL || out == NULL) return false;
    out->type = UI_DUAL_EVT_NONE;
    out->steps = 0;

    const cst836u_touch_t *t = ctx->touch;
    const int64_t now = ctx->now_ms;

    // FIRE / ABORT 是终止态，只存在一拍——下一次喂入先收敛回 IDLE。
    // FIRE and ABORT are terminal and last one tick - the next feed settles to IDLE.
    if (dual->state == UI_DUAL_FIRE || dual->state == UI_DUAL_ABORT) dual->state = UI_DUAL_IDLE;

    // 硬语义 3 · 刷新期丢弃：app_present() 阻塞期间采样点丢失，恢复后时间跳变超过
    // 冷却窗 → 直接 ABORT 回 IDLE，绝不把跨刷新的两段采样当成一次手势。
    // Hard rule 3 - refresh gaps: sampling stops while app_present() blocks; if the
    // resumed timestamp jumps past the cooldown window, abort rather than stitching
    // two samples across a refresh into one gesture.
    if (dual->state != UI_DUAL_IDLE && dual->last_ms != 0 &&
        now - dual->last_ms > (int64_t)UI_G_COOLDOWN_MS) {
        const bool swallowed = dual->suppress;
        dual->state = UI_DUAL_ABORT;
        dual->last_ms = now;
        dual->axis = 0;
        dual->peak_steps = 0;
        // 抑制属于「这一次触摸」，不因刷新期丢弃而解除——否则抬手后单指会复活。
        // The swallow belongs to this contact, so a refresh abort keeps it; lifting
        // it would let a single finger resurrect after the refresh.
        dual->suppress = swallowed;
        return false;
    }

    // 两指全部抬起：解除单指抑制（硬语义 2 到此结束）。
    // Both lifted: release the single-finger swallow (the end of hard rule 2).
    if (t->count == 0) {
        dual->suppress = false;
        if (dual->state == UI_DUAL_IDLE) {
            dual->last_ms = now;
            return false;
        }
    }

    // 26.9.5 归零修复：**状态机的 two 与 two_point_gap 共用同一个判据**。
    // `count` 是驱动透传的芯片字段——抬手那一拍坐标已报 0、active 已假，count 却仍是
    // 2（cst836u.c 里 count = data[2] & 0x0F）。只看 count 会把抬手帧当成「两指还在」，
    // 于是下面的记录拿到 (0,0)、最后的 x_last 变成 0、抬手净位移 = −落点坐标。
    // 26.9.5 zero-drift repair: the machine's `two` now shares one predicate with
    // two_point_gap. `count` is a pass-through of a chip field - on the lift tick the
    // coordinates are already 0 and active already false while count stays 2 (see
    // count = data[2] & 0x0F in cst836u.c). Trusting count alone reads a lift frame as
    // "still two fingers", the record below picks up (0,0), and the lift travel turns
    // into minus the landing point.
    const bool two = ui_dual_two_valid(t);
    // 只在**真有两个有效触点**时刷新「最后有效中点」：抬手那一拍 points 已被驱动清空，
    // 此时算中点没有意义（midpoint 直接回 false），旧代码却把 (0,0) 收进来。
    // 判定统一读这份记录。
    // Refresh the last valid midpoint ONLY when two contacts really are valid: on the
    // lift tick the driver has cleared points and a midpoint is meaningless (midpoint()
    // now says so), yet the old code stored its (0,0) anyway.
    if (two) {
        int mx = 0, my = 0;
        if (midpoint(t, &mx, &my)) {
            dual->x_last = mx;
            dual->y_last = my;
        }
    }

    switch (dual->state) {
        case UI_DUAL_IDLE: {
            // 抑制期（上一次手势还没完全抬手、或刚被刷新期丢弃）不接受新手势——
            // 手一直按着时不重开，否则一次长按会在每次刷新后被重新识别一遍，
            // 用户手没动却可能连发撤销甚至误切方向。
            // No new gesture while suppressed (the previous one has not fully
            // lifted, or a refresh gap just dropped it): a held contact must not
            // restart, or one long hold would be re-recognized after every refresh
            // and could fire retracts - or an orientation flip - with a still hand.
            if (!two || dual->suppress) {
                dual->last_ms = now;
                return false;
            }
            // 冷却：上次 FIRE 后的一小段时间内不接受新手势，防一次手势连发。
            // Cooldown: ignore new gestures briefly after a FIRE so one gesture
            // cannot fire twice.
            if (dual->fire_ms != 0 && now - dual->fire_ms < (int64_t)UI_G_COOLDOWN_MS) {
                dual->last_ms = now;
                return false;
            }
            dual->state = UI_DUAL_DOWN2;
            dual->t0_ms = now;
            dual->last_ms = now;
            dual->axis = 0;
            dual->peak_steps = 0;
            // two 已为真 → 中点必然算得出来；回 false 意味着判据被改坏了，此时绝不能
            // 落一个 x0=y0=0 的假基准。/ two is already true here, so a midpoint must
            // exist; false would mean the predicate was broken - never plant a
            // zeroed fake origin instead.
            if (!midpoint(t, &dual->x0, &dual->y0)) { dual->last_ms = now; return false; }
            dual->gap0 = two_point_gap(t); // M5-0：落定间距打点（不参与判定）
            dual->x_last = dual->x0;
            dual->y_last = dual->y0;
            dual->suppress = true;
            // 硬语义 1 · 不挂起 + 撤销：单指早已照常派发（可能已弹出词卡），
            // 这里只在双指成立瞬间请求静默撤销，绝不为了等第二指而延迟单指。
            // Hard rule 1 - no suspension, just retract: the single finger already
            // dispatched (maybe opening a card); we only ask for a silent retract
            // the moment two fingers are established, never delaying the first.
            out->type = UI_DUAL_EVT_RETRACT;
            return true;
        }
        case UI_DUAL_DOWN2: {
            if (!two) {
                // 融合窗内抬手 = 误触，零动作；抑制保持到两指全抬。
                // Lifting inside the fusion window is a slip: no action, and the
                // swallow holds until both contacts are gone.
                dual->state = UI_DUAL_ABORT;
                dual->last_ms = now;
                return false;
            }
            if (now - dual->t0_ms >= (int64_t)UI_G_DUAL_FUSE_MS) dual->state = UI_DUAL_TRACK;
            dual->last_ms = now;
            return false;
        }
        case UI_DUAL_TRACK: {
            if (!two) {
                // 抬手才判定（M4-A v2 核心）：滑动过程中只累计位置，**这一拍**用最终
                // 净位移做一次判定。旧实现每拍尝试定轴、首次满足即锁死——起手瞬间
                // 哪一轴先占到便宜就定终身，斜滑因此「偶尔」跑到错误动作上（用户
                // 实测反馈）。改成净位移判定后，中途怎么拐都不影响结论。
                // The verdict happens HERE and only here (M4-A v2): the swipe merely
                // accumulates, and this tick judges the **final net travel**. The old
                // form tried to lock an axis every tick and froze on the first hit -
                // whichever axis won the opening instant decided the gesture, which is
                // exactly how a diagonal "occasionally" landed on the wrong action.
                // Judging net travel means mid-gesture turns cannot change the verdict.
                // 用滑动期间记下的最后有效中点（见上面 x_last/y_last 的注释）。
                // Use the last valid midpoint recorded while tracking.
                const int dx = dual->x_last - dual->x0;
                const int dy = dual->y_last - dual->y0;
                const int ax = abs_i(dx), ay = abs_i(dy);
                out->dx = dx;
                out->dy = dy;
                out->judged = true;
                // 这一拍 two 为假才走到这里：若驱动仍报 count>=2，说明它是「坐标归零
                // 但 count 没降」的抬手帧（cst836u.c 的 count = data[2] & 0x0F）。这条
                // 不再污染 x_last（two 已收紧），留下打标供日志肉眼核对出现率。
                // two is false here. If the driver still reports count>=2 this is the
                // zeroing lift frame (coordinates cleared, count not yet). It no longer
                // poisons x_last (two is strict now); the flag lets the log count them.
                out->lift0 = t->count >= 2;

                const long dist2 = (long)dx * dx + (long)dy * dy;
                // 速度门用的欧氏距离与按下时长；只在抬手判定处求值一次。
                // Euclidean travel and hold duration for the speed gate (once, at lift).
                const int dist_px = isqrt_i((int)dist2);
                const int64_t hold_ms = now - dual->t0_ms;
                if (dist2 < (long)UI_G_DUAL_SWIPE_TRIGGER_PX * UI_G_DUAL_SWIPE_TRIGGER_PX) {
                    // 死区：轻触或抖动，什么都不做 / dead zone: a light touch or jitter
                    dual->state = UI_DUAL_ABORT;
                } else if (hold_ms > 0 &&
                           (long)dist_px * UI_G_DUAL_MIN_SPEED_DEN < (long)UI_G_DUAL_MIN_SPEED_NUM * hold_ms) {
                    // 速度门（26.9.4）：净位移够大但走得太慢 = 按住/沉降，不是滑动。
                    // 真机：双指按住框选姿势 0.10–0.394 px/ms，快滑 0.478–3.3，零重叠。
                    // 判据 dist/dt < 21/50；若放行，2 秒按住会被判成横滑而误翻屏。
                    // Speed gate: enough travel but too slow = a hold, not a swipe. On
                    // hardware holds run 0.10-0.394 px/ms vs swipes 0.478-3.3 (no
                    // overlap). Without it a 2s framing pose flipped the screen.
                    dual->state = UI_DUAL_ABORT;
                } else if ((long)ax * UI_G_DUAL_AXIS_RATIO_DEN >=
                           (long)ay * UI_G_DUAL_AXIS_RATIO_NUM) {
                    // 横轴（|dx| ≥ 1.6|dy|，置信层）→ 切横竖屏 / horizontal (1.6) → orientation.
                    // 互斥：此分支只发 ORIENT，绝不碰字号。/ Exclusive: ORIENT only.
                    dual->axis = 1;
                    dual->state = UI_DUAL_FIRE;
                    out->type = UI_DUAL_EVT_ORIENT;
                } else if ((long)ay * UI_G_DUAL_AXIS_RATIO_DEN >=
                           (long)ax * UI_G_DUAL_AXIS_RATIO_NUM) {
                    // 纵轴（|dy| ≥ 1.6|dx|，置信层）→ 字号 ±档。下滑 dy>0 = 加档，上滑 = 减档；
                    // UI_G_SWIPE_STEP_PX 只是「距离→档位」的量化，不是字号取值本身。
                    // Vertical → font step; down grows, up shrinks. The 120px constant
                    // quantifies travel, it is not a font value.
                    dual->axis = 2;
                    dual->peak_steps = clamp_steps(dy / UI_G_SWIPE_STEP_PX);
                    if (dual->peak_steps != 0) {
                        dual->state = UI_DUAL_FIRE;
                        out->type = UI_DUAL_EVT_FONT_STEP;
                        out->steps = dual->peak_steps;
                    } else {
                        // 定了纵轴却不足一档（40..119px）：静默不做。
                        // Vertical, but under one step (40..119px): silently nothing.
                        dual->state = UI_DUAL_ABORT;
                    }
                } else if ((long)ax * UI_G_DUAL_FALLBACK_RATIO_DEN >=
                           (long)ay * UI_G_DUAL_FALLBACK_RATIO_NUM) {
                    // 模糊带（1.15 ≤ |dx|/|dy| < 1.6）→ 按较大轴（横）动作（C-guard）。
                    // 把「略偏横」的真实意图捞回来，但 1.0–1.15 仍静默（见末支）。
                    // Ambiguous (1.15-1.6), horizontal dominant -> act on it (C-guard);
                    // 1.0-1.15 stays silent (see the final branch).
                    dual->axis = 1;
                    dual->state = UI_DUAL_FIRE;
                    out->type = UI_DUAL_EVT_ORIENT;
                } else if ((long)ay * UI_G_DUAL_FALLBACK_RATIO_DEN >=
                           (long)ax * UI_G_DUAL_FALLBACK_RATIO_NUM) {
                    // 模糊带（1.15 ≤ |dy|/|dx| < 1.6）→ 按较大轴（纵）动作（C-guard）。
                    // Ambiguous (1.15-1.6), vertical dominant -> act on it (C-guard).
                    dual->axis = 2;
                    dual->peak_steps = clamp_steps(dy / UI_G_SWIPE_STEP_PX);
                    if (dual->peak_steps != 0) {
                        dual->state = UI_DUAL_FIRE;
                        out->type = UI_DUAL_EVT_FONT_STEP;
                        out->steps = dual->peak_steps;
                    } else {
                        dual->state = UI_DUAL_ABORT;
                    }
                } else {
                    // 真模糊带（1.0 ≤ ratio < 1.15，含 45°）→ 静默丢弃（铁律：宁可不做）。
                    // Truly ambiguous (1.0-1.15, incl. 45 degrees) - silently dropped.
                    dual->state = UI_DUAL_ABORT;
                }
                dual->fire_ms = now;
                dual->last_ms = now;
                return out->type != UI_DUAL_EVT_NONE;
            }
            // 滑动中：只更新心跳，**不做任何判定、不发任何事件**。
            // While sliding: heartbeat only - no verdict, no event.
            dual->last_ms = now;
            return false;
        }
        default:
            dual->state = UI_DUAL_IDLE;
            dual->last_ms = now;
            return false;
    }
}
