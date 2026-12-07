/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：35 批 —— PAGE 手势方向的纯几何（零 Android 依赖，宿主可断言）。
 *
 * 为什么单独成类：方向判据要能被宿主测试咬住，而 RemoteGestureService 继承
 * AccessibilityService（JVM 宿主没有 android.accessibilityservice 类）。把
 * 「param → 起止点」抽出来，服务只负责把这两点喂给 Path / dispatchGesture。
 *
 * 方向契约（35 批前置 2）：param u32 的 bit0 = 0 → 上滑（短视频下一条 / 阅读
 * 下一页）；bit0 = 1 → 下滑。其余位本批未定义，按 0 处理。
 *
 * English: pure geometry for the PAGE gesture direction. param bit0 selects the
 * direction (0 = swipe up, 1 = swipe down); the service only feeds the returned
 * segment into Path and dispatchGesture.
 */
package com.cere.readpico.wallpaper;

public final class RemoteSwipeGeometry {
    private RemoteSwipeGeometry() {}

    /**
     * 48 批 · 翻页跨度收口（三路共用：视频 ev7 / 鼠标 ev2 / 体感 ev10·11）。
     * 旧值 0.25h→0.75h（跨度 0.5h）+ 200ms 滑完 + 无末端驻留 →  ACTION_UP 瞬时速度大，
     * 阅读 App 判为 fling 惯性滚动，一次翻多页、内容断层。现改为短距 + 慢速 + 末端驻留三件套：
     * 全部参数集中于此（宿主可断言），服务侧只引用，禁止散落魔数。
     */
    /** 短距：总跨度 12% 屏高（旧 50%）；居中对称。 */
    public static final float SWIPE_SPAN_RATIO = 0.12f;
    /** 判据阈值：跨度比例上限（短距判据用，独立于实参，保留鉴别力）。 */
    public static final float SWIPE_MAX_SPAN_RATIO = 0.25f;
    /** x / y 的居中锚点比例。 */
    public static final float SWIPE_CENTER_RATIO = 0.5f;
    /** 慢速：滑动时长 500ms（旧 200ms）。 */
    public static final long SWIPE_DURATION_MS = 500L;
    /** 末端驻留：零位移 stroke 时长 150ms，把 ACTION_UP 速度归零、避免 fling。 */
    public static final long SWIPE_DWELL_MS = 150L;
    /** 慢速判据阈值：时长下限（独立于实参）。 */
    public static final long SWIPE_MIN_DURATION_MS = 400L;
    /** 驻留判据阈值：驻留下限（独立于实参）。 */
    public static final long SWIPE_MIN_DWELL_MS = 100L;

    /** bit0=1 → 下滑 / swipe down. */
    public static boolean isDown(long param) {
        return (param & 1L) != 0L;
    }

    /**
     * 返回 {x0, y0, x1, y1}：x 恒居中，y 以屏中点为轴、跨度为 SWIPE_SPAN_RATIO·h。
     * 上滑（param bit0=0）= 从下往上；下滑（bit0=1）= 从上往下。方向语义与 35/39 批一致，
     * 只收短跨度、不改方向。
     */
    public static float[] path(long param, int w, int h) {
        final boolean down = isDown(param);
        final float x = w * SWIPE_CENTER_RATIO;
        final float yc = h * SWIPE_CENTER_RATIO;
        final float half = h * SWIPE_SPAN_RATIO * 0.5f;
        final float y0 = down ? yc - half : yc + half;
        final float y1 = down ? yc + half : yc - half;
        return new float[]{x, y0, x, y1};
    }
}
