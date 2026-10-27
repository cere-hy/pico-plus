/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：双指识别器的状态机、三条硬语义与冻结映射的主机测试（M4-A v2：抬手定轴）。
 * English: Host tests for the two-finger machine, its three hard rules and the
 * frozen mapping (M4-A v2: verdict on lift).
 * 冻结：仅用于主机测试。/ Frozen: Host tests only.
 *
 * v2 的核心不变量：**滑动过程中零判定、零事件**；只有抬手那一拍用最终净位移
 * 做一次比对（置信 1.6 / 兜底 1.15）。这直接消灭了「起手瞬间哪轴先占到便宜就定终身」的串扰。
 * The v2 invariant: **no verdict and no event while sliding**; only the lift tick
 * judges the final net travel (1.6 confidence / 1.15 fallback). That removes the old
 * failure where whichever axis won the opening instant decided the whole gesture.
 */
#include "ui_dualgesture.h"
#include <assert.h>
#include <stdio.h>

static ui_dual_t d;
static ui_dual_event_t ev;
static cst836u_touch_t touch;
static app_ctx_t ctx;

/// n=0/1/2 触点数；(x0,y0)/(x1,y1) 为两点坐标。/ n contacts at the given points.
static void put(int n, int x0, int y0, int x1, int y1) {
    touch = (cst836u_touch_t){0};
    touch.touched = n > 0;
    touch.count = (uint8_t)n;
    if (n >= 1) {
        touch.points[0] = (cst836u_point_t){ .active = true, .x = (uint16_t)x0, .y = (uint16_t)y0 };
        touch.x = (uint16_t)x0;
        touch.y = (uint16_t)y0;
    }
    if (n >= 2) {
        touch.points[1] = (cst836u_point_t){ .active = true, .x = (uint16_t)x1, .y = (uint16_t)y1 };
    }
}

static bool feed(int64_t t) {
    ev = (ui_dual_event_t){0};
    ctx = (app_ctx_t){ .touch = &touch, .now_ms = t };
    return ui_dual_feed(&d, &ctx, &ev);
}

/// 落下双指并越过融合窗，中点位于 (cx, cy)。/ Land two fingers and pass the fusion window.
static void land_and_track(int cx, int cy, int64_t t) {
    put(2, cx - 100, cy, cx + 100, cy);
    assert(feed(t) && ev.type == UI_DUAL_EVT_RETRACT);
    assert(!feed(t + UI_G_DUAL_FUSE_MS));
    assert(d.state == UI_DUAL_TRACK);
}

/// 把中点移到 (cx,cy) 并喂一拍（滑动途中）。/ Move the midpoint and feed one sliding tick.
static bool slide(int cx, int cy, int64_t t) {
    put(2, cx - 100, cy, cx + 100, cy);
    return feed(t);
}

/// 抬手并返回判定后的"是否有事件"。/ Lift and report whether an event was emitted.
static bool lift(int64_t t) {
    put(0, 0, 0, 0, 0);
    return feed(t);
}

int main(void) {
    /* ---- 四态骨架 / State skeleton ---- */
    ui_dual_reset(&d);
    assert(d.state == UI_DUAL_IDLE && !ui_dual_engaged(&d));

    // DOWN2：双指落下即发静默撤销（硬语义 1——单指不挂起，只事后撤销）。
    // DOWN2: landing emits the retract (hard rule 1 - the single finger is never
    // suspended; the retract only happens afterwards).
    put(2, 100, 200, 300, 200);
    assert(feed(1000));
    assert(ev.type == UI_DUAL_EVT_RETRACT && d.state == UI_DUAL_DOWN2);
    assert(!feed(1000)); // 同一拍不重复发 / one event per tick
    assert(d.state == UI_DUAL_DOWN2);

    // 融合窗内抬手 = 误触，ABORT 零动作，且**没有做过判定**。
    // Lifting inside the window is a slip: abort, and no verdict was made.
    put(0, 0, 0, 0, 0);
    assert(!feed(1050));
    assert(d.state == UI_DUAL_ABORT && !ev.judged);

    /* ---- v2 核心不变量：滑动中零判定、零事件 ---- */
    // 即使位移早已满足 1.6，滑动途中也不得定轴、不得发事件。
    // Even with 1.6 long since satisfied, sliding must not decide or emit.
    ui_dual_reset(&d);
    land_and_track(200, 200, 2000);
    assert(!slide(400, 200, 2100)); // dx=200, dy=0：2:1 早就满足
    assert(d.axis == 0 && !ev.judged);
    assert(!slide(600, 200, 2200)); // 继续滑
    assert(d.axis == 0 && !ev.judged);
    assert(lift(2250));
    assert(ev.type == UI_DUAL_EVT_ORIENT && ev.dx == 400 && ev.dy == 0 && ev.judged);
    assert(d.axis == 1);

    /* ---- 横滑 = 切换横竖屏（不是翻页）/ Horizontal = orientation, not paging ---- */
    ui_dual_reset(&d);
    land_and_track(200, 200, 3000);
    assert(!slide(400, 200, 3100));
    assert(lift(3150) && ev.type == UI_DUAL_EVT_ORIENT);
    assert(ev.steps == 0 && d.axis == 1);

    /* ---- 竖滑 = 字号对偶（下滑加、上滑减）/ Vertical = font pair ---- */
    ui_dual_reset(&d);
    land_and_track(200, 200, 4000);
    assert(!slide(200, 320, 4100)); // 下移 120px = 一档
    assert(lift(4150) && ev.type == UI_DUAL_EVT_FONT_STEP && ev.steps == 1);
    assert(ev.dy == 120 && d.axis == 2);

    ui_dual_reset(&d);
    land_and_track(200, 200, 5000);
    assert(!slide(200, 80, 5100)); // 上移 120px = 减一档
    assert(lift(5150) && ev.type == UI_DUAL_EVT_FONT_STEP && ev.steps == -1);

    // 跨 3 档 / three steps
    ui_dual_reset(&d);
    land_and_track(200, 200, 6000);
    assert(!slide(200, 560, 6100)); // 下移 360px
    assert(lift(6150) && ev.steps == UI_G_DUAL_SWIPE_MAX_DZ);

    // 钳位：滑 720px 也不超过 3 档 / clamping: 720px still caps at 3
    ui_dual_reset(&d);
    land_and_track(200, 200, 7000);
    assert(!slide(200, 920, 7100));
    assert(lift(7150) && ev.steps == UI_G_DUAL_SWIPE_MAX_DZ);

    // 不足一档（40..119px）：定了纵轴但静默不做。
    // Vertical but under one step (40..119px): judged, silently dropped.
    ui_dual_reset(&d);
    land_and_track(200, 200, 8000);
    assert(!slide(200, 260, 8100)); // dy=60
    assert(!lift(8150));
    assert(ev.judged && ev.type == UI_DUAL_EVT_NONE && d.axis == 2 && d.peak_steps == 0);
    assert(d.state == UI_DUAL_ABORT);

    /* ---- 有效门槛 = 1.15：1.0–1.15 真模糊静默，≥1.15 按较大轴动作 ---- */
    // 置信 1.6（A）与兜底 1.15（C-guard）都取较大轴，行为并集落在 1.15；1.6 只区分
    // 「置信/兜底」，不改变结果——这正是不选 C-full 的代价被量化的地方。
    // The behavioural union of A (1.6) and C-guard (1.15) sits at 1.15; 1.6 only
    // labels confidence and does not change the outcome.

    // 45°（1:1，完全相等）→ 静默丢弃，但留下判定日志。
    ui_dual_reset(&d);
    land_and_track(200, 200, 9000);
    assert(!slide(400, 400, 9100)); // dx=dy=200（比值 1.00）
    assert(!lift(9150));
    assert(ev.judged && ev.type == UI_DUAL_EVT_NONE && d.axis == 0);
    assert(d.state == UI_DUAL_ABORT);

    // 1.01（69520 事故形态：73/72，45° 略偏横）→ 仍在 1.0–1.15，静默。
    // 这条专防 C 退化成 C-full：C-full 下会误开横屏（方向由 1px 决定）。
    ui_dual_reset(&d);
    land_and_track(200, 200, 9600);
    assert(!slide(301, 300, 9700)); // dx=101 dy=100 → 1.01
    assert(!lift(9750) && ev.type == UI_DUAL_EVT_NONE && d.axis == 0);

    // 1.14 横（<1.15）→ 静默；1.16 横（≥1.15，<1.6）→ C-guard 横。
    ui_dual_reset(&d);
    land_and_track(200, 200, 10000);
    assert(!slide(314, 300, 10100)); // dx=114 dy=100 → 1.14
    assert(!lift(10150) && ev.type == UI_DUAL_EVT_NONE && d.axis == 0);

    ui_dual_reset(&d);
    land_and_track(200, 200, 10200);
    assert(!slide(316, 300, 10300)); // dx=116 dy=100 → 1.16
    assert(lift(10350) && ev.type == UI_DUAL_EVT_ORIENT && d.axis == 1);

    // 1.59（<1.6 走 C-guard）与 1.61（≥1.6 走主锥）都必须是横——两条路都要绿。
    ui_dual_reset(&d);
    land_and_track(200, 200, 10500);
    assert(!slide(359, 300, 10600)); // dx=159 dy=100 → 1.59
    assert(lift(10650) && ev.type == UI_DUAL_EVT_ORIENT && d.axis == 1);

    ui_dual_reset(&d);
    land_and_track(200, 200, 10700);
    assert(!slide(361, 300, 10800)); // dx=161 dy=100 → 1.61
    assert(lift(10850) && ev.type == UI_DUAL_EVT_ORIENT && d.axis == 1);

    // 纵向 1.125（dx=160 dy=180，含 ≥1 档潜力）→ 静默；专钉纵向迟滞与兜底上限。
    // 若把纵向主锥或兜底任一侧放松到 ~1.0，此例会开火（M8 / M14 的靶子）。
    ui_dual_reset(&d);
    land_and_track(200, 200, 11000);
    assert(!slide(360, 380, 11100)); // dx=160 dy=180 → 1.125
    assert(!lift(11150) && ev.type == UI_DUAL_EVT_NONE && d.axis == 0);

    // 1.20 纵（≥1.15）→ C-guard 字；1.49 纵（80826 日志形态）→ C-guard 字。
    ui_dual_reset(&d);
    land_and_track(200, 200, 11300);
    assert(!slide(300, 320, 11400)); // dx=100 dy=120 → 1.20
    assert(lift(11450) && ev.type == UI_DUAL_EVT_FONT_STEP && ev.steps == 1);

    ui_dual_reset(&d);
    land_and_track(200, 200, 11600);
    assert(!slide(300, 349, 11700)); // dx=100 dy=149 → 1.49
    assert(lift(11750) && ev.type == UI_DUAL_EVT_FONT_STEP && ev.steps == 1);

    /* ---- 死区 40px 总位移 / 40px total-travel dead zone ---- */
    ui_dual_reset(&d);
    land_and_track(200, 200, 12000);
    assert(!slide(239, 200, 12100)); // dx=39（dist=39 <40）
    assert(!lift(12150) && ev.judged && ev.type == UI_DUAL_EVT_NONE && d.axis == 0);

    ui_dual_reset(&d);
    land_and_track(200, 200, 12300);
    assert(!slide(241, 200, 12400)); // dx=41（dist=41 ≥40）
    assert(lift(12450) && ev.type == UI_DUAL_EVT_ORIENT && d.axis == 1);

    /* ---- v2 关键收益：中途转向按最终净位移判定 ---- */
    // 先往下滑 300（若按旧实现"中途定轴"此刻已锁成纵向），再横向拖到净位移
    // dx=600 / dy=300（2:1）→ 必须判成横滑。旧实现在第一次满足时就锁死，会错判。
    // Slide down 300 first (the old per-tick lock would freeze "vertical" here),
    // then drag sideways to a net 600x300 (2:1) - the verdict must be horizontal.
    ui_dual_reset(&d);
    land_and_track(200, 200, 14000);
    assert(!slide(200, 500, 14100)); // dy=300 先占上风 / vertical leads first
    assert(d.axis == 0);
    assert(!slide(800, 500, 14200)); // 净 dx=600 dy=300 → 2:1 横
    assert(d.axis == 0);             // 滑动途中仍不得判定
    assert(lift(14250) && ev.type == UI_DUAL_EVT_ORIENT);
    assert(ev.dx == 600 && ev.dy == 300);

    // 反向同理：先横向再拉直为纵向 → 判为字号（并钳位到 ±3）。
    // The mirror case: horizontal first, then straighten vertically -> font step.
    ui_dual_reset(&d);
    land_and_track(200, 200, 15000);
    assert(!slide(500, 200, 15100)); // dx=300 先占上风
    assert(!slide(500, 500, 15200)); // 净 dx=300 dy=300 → 1:1 斜滑
    assert(!lift(15250) && ev.type == UI_DUAL_EVT_NONE && d.axis == 0);

    ui_dual_reset(&d);
    land_and_track(200, 200, 16000);
    assert(!slide(500, 200, 16100));
    assert(!slide(300, 800, 16200)); // 净 dx=100 dy=600 → 6:1 纵
    assert(lift(16250) && ev.type == UI_DUAL_EVT_FONT_STEP);
    assert(ev.steps == UI_G_DUAL_SWIPE_MAX_DZ); // 600/120=5，钳到 3
    assert(d.axis == 2);

    /* ---- 互斥：判定为横就绝不附带字号 / Exclusion: horizontal never carries steps ---- */
    ui_dual_reset(&d);
    land_and_track(200, 200, 17000);
    // dy 必须足够大（≥120，即至少一档），否则「横轴也累积档位」的变异观察不到。
    // dy must reach one step (>=120), or a mutation that also accumulates steps
    // on the horizontal axis stays invisible (this actually happened).
    assert(!slide(800, 400, 17100)); // dx=600 dy=200 → 3:1，仍判横
    assert(lift(17150) && ev.type == UI_DUAL_EVT_ORIENT);
    assert(ev.steps == 0 && d.peak_steps == 0);

    /* ---- 硬语义 2 · 单指恢复：抬起一指不复活成单指 ---- */
    ui_dual_reset(&d);
    land_and_track(200, 200, 18000);
    assert(!slide(200, 320, 18100));
    put(1, 200, 320, 0, 0); // 抬起一指 → 提交
    assert(feed(18150) && ev.type == UI_DUAL_EVT_FONT_STEP);
    // 提交后仍占用触摸：这一拍的单指不得被解释成点击/翻页。
    assert(ui_dual_engaged(&d));
    assert(!feed(18160)); // 收敛 FIRE → IDLE，但抑制保持
    assert(d.state == UI_DUAL_IDLE && ui_dual_engaged(&d));
    put(0, 0, 0, 0, 0);
    assert(!feed(18170));
    assert(!ui_dual_engaged(&d)); // 两指全抬才解除

    /* ---- 硬语义 3 · 刷新期丢弃 ---- */
    ui_dual_reset(&d);
    land_and_track(200, 200, 19000);
    assert(!slide(200, 320, 19100));
    assert(!slide(200, 320, 19300)); // 跳变 200ms > 冷却窗
    assert(d.state == UI_DUAL_ABORT);
    assert(!feed(19310));            // 丢弃后不因"看起来还在按"而复活
    assert(d.state == UI_DUAL_IDLE);

    /* ---- 冷却：一次手势只发一次 ---- */
    ui_dual_reset(&d);
    land_and_track(200, 200, 20000);
    assert(!slide(200, 320, 20100));
    assert(lift(20150) && ev.type == UI_DUAL_EVT_FONT_STEP);
    put(2, 100, 200, 300, 200);
    assert(!feed(20200)); // 冷却内不接受新手势
    assert(d.state == UI_DUAL_IDLE);
    put(2, 100, 200, 300, 200);
    assert(feed(20400));  // 冷却结束后照常
    assert(ev.type == UI_DUAL_EVT_RETRACT);

    /* ---- 单指完全不进本层 / A single finger never enters this layer ---- */
    ui_dual_reset(&d);
    put(1, 200, 200, 0, 0);
    assert(!feed(21000) && d.state == UI_DUAL_IDLE && !ui_dual_engaged(&d));
    assert(!feed(21100) && d.state == UI_DUAL_IDLE);

    /* ---- 健壮性 / Robustness ---- */
    ui_dual_reset(NULL);
    assert(!ui_dual_engaged(NULL));
    ui_dual_reset(&d);
    land_and_track(200, 200, 22000);
    ctx = (app_ctx_t){ .touch = NULL, .now_ms = 22100 };
    assert(!ui_dual_feed(&d, &ctx, &ev));
    assert(!ui_dual_feed(&d, NULL, &ev));
    assert(!ui_dual_feed(NULL, &ctx, &ev));
    assert(!ui_dual_feed(&d, &ctx, NULL));
    ui_dual_reset(&d);
    assert(d.state == UI_DUAL_IDLE && !ui_dual_engaged(&d));

    puts("dual gesture host tests passed");
    return 0;
}
