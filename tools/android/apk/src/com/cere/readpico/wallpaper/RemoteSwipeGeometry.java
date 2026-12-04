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

    /** bit0=1 → 下滑 / swipe down. */
    public static boolean isDown(long param) {
        return (param & 1L) != 0L;
    }

    /**
     * 返回 {x0, y0, x1, y1}：x 恒居中，起止 y 取 0.25h / 0.75h。
     * 上滑 = 从 0.75h 划到 0.25h；下滑反之。
     */
    public static float[] path(long param, int w, int h) {
        final boolean down = isDown(param);
        final float x = w * 0.5f;
        final float y0 = down ? h * 0.25f : h * 0.75f;
        final float y1 = down ? h * 0.75f : h * 0.25f;
        return new float[]{x, y0, x, y1};
    }
}
