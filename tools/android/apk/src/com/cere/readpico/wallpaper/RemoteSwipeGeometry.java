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
 * 48-R4 定档：速度锁死（单 stroke / 500ms / 无驻留，驻留是系统重启元凶、永久删除），
 * 只放「距离」一个变量。三档 A/B/C = {0.4h, 0.5h, 0.6h} 运行时可切；真机实测
 * 小红书卡片界面 0.5h 会跨过一页多、漏中间卡片，故**默认 A（0.4h）**——默认取小
 * 是安全边界：翻不够能补按，翻过头是内容永久漏看。档位持久化到 SharedPreferences，
 * 冷启动恢复；面板切档常驻，不隐藏另两档。
 *
 * English: pure geometry for the PAGE gesture direction. 48-R4 locks speed
 * (single stroke, 500ms, no dwell) and exposes only span: A/B/C = {0.4,0.5,0.6}
 * of screen height, default A=0.4 (safe side), persisted via SharedPreferences.
 */
package com.cere.readpico.wallpaper;

public final class RemoteSwipeGeometry {
    private RemoteSwipeGeometry() {}

    /**
     * 48-R4 · 翻页跨度三档（屏高比例，居中对称）：A=0.4h / B=0.5h / C=0.6h。
     * 面板「翻页跨度」按钮 A→B→C 循环切换，常驻不隐藏；默认 A（0.4h）。
     */
    public static final float[] SWIPE_SPANS = { 0.4f, 0.5f, 0.6f };
    /** 默认档下标：A（0.4h）。默认取小是安全边界。 */
    public static final int SWIPE_SPAN_DEFAULT = 0;
    /** 跨度合法国界（判据用，独立于实参，保证三档都落在 [0.35h, 0.65h]）。 */
    public static final float SWIPE_SPAN_MIN_BOUND = 0.35f;
    public static final float SWIPE_SPAN_MAX_BOUND = 0.65f;

    /** 持久化键：SharedPreferences 文件名与档位键（纯字符串，不引入 android 依赖）。 */
    public static final String PREF_NAME = "remote";
    public static final String PREF_SPAN_KEY = "page_span_idx";

    /** x / y 的居中锚点比例。 */
    public static final float SWIPE_CENTER_RATIO = 0.5f;
    /** 慢速：滑动时长 500ms（旧 200ms）。速度锁死，不再随档变化。 */
    public static final long SWIPE_DURATION_MS = 500L;
    /** 时长合法区间（判据用）：[400, 600] ms。 */
    public static final long SWIPE_MIN_DURATION_MS = 400L;
    public static final long SWIPE_MAX_DURATION_MS = 600L;

    /** 当前选中的档位下标（0=A / 1=B / 2=C），volatile 供 UI 线程切换。 */
    private static volatile int sSpanIdx = SWIPE_SPAN_DEFAULT;

    /** 当前档位下标。 */
    public static int spanIndex() { return sSpanIdx; }

    /** 切档（越界忽略）。 */
    public static void setSpanIndex(int i) {
        if (i >= 0 && i < SWIPE_SPANS.length) sSpanIdx = i;
    }

    /** 当前档位对应的屏高比例（0.4 / 0.5 / 0.6）。 */
    public static float spanRatio() { return SWIPE_SPANS[sSpanIdx]; }

    /** 档位显示名：A / B / C。 */
    public static String spanLabel() { return String.valueOf((char) ('A' + sSpanIdx)); }

    /** bit0=1 → 下滑 / swipe down. */
    public static boolean isDown(long param) {
        return (param & 1L) != 0L;
    }

    /**
     * 返回 {x0, y0, x1, y1}：x 恒居中，y 以屏中点为轴、跨度为当前档 spanRatio()·h。
     * 上滑（param bit0=0）= 从下往上；下滑（bit0=1）= 从上往下。方向语义与 35/39 批一致，
     * 只调跨度、不改方向。
     */
    public static float[] path(long param, int w, int h) {
        final boolean down = isDown(param);
        final float x = w * SWIPE_CENTER_RATIO;
        final float yc = h * SWIPE_CENTER_RATIO;
        final float half = h * spanRatio() * 0.5f;
        final float y0 = down ? yc - half : yc + half;
        final float y1 = down ? yc + half : yc - half;
        return new float[]{x, y0, x, y1};
    }
}
