/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：40 批前置 2 —— 可用屏幕区与全屏判定（Android 薄壳）。
 *
 * 两件事都只有 Android 能回答：
 *   ① 可用区：API 30+ 用 WindowMetrics + systemBars insets；26..29 用
 *      getRealMetrics 再减状态栏/导航栏。光标钳制用这块矩形，不用整屏——
 *      贴边 16 px 会被系统返回/底部条吃掉。
 *   ② 全屏媒体：焦点窗口覆盖可用区（宽 98%、高 90%，允许状态栏/导航栏）**且**
 *      窗口内有 Video/Surface/Texture 类节点。只看 bounds 会把所有正常 App 都判成
 *      全屏；只看类名会把列表里的预览播放器判进去。两个条件同时成立才算。
 *
 * API 30 的类单独放进 Api30 内部类，只在版本判断通过后加载：老机器上直接引用
 * 新版类会在校验期炸（VerifyError），隔离一层是最便宜的保险。
 *
 * English: usable screen bounds (WindowMetrics on 30+, real metrics minus bars on
 * 26..29) and fullscreen detection. API-30 types are isolated so older devices
 * never verify against missing classes.
 */
package dev.readpico.push;

import android.content.res.Resources;
import android.graphics.Rect;
import android.os.Build;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.WindowManager;

public final class RemoteScreenMetrics {

    private RemoteScreenMetrics() { }

    /** 可用区（屏幕坐标，已扣除系统栏）。 */
    public static final class Bounds {
        public final int left, top, right, bottom;
        Bounds(int l, int t, int r, int b) { left = l; top = t; right = r; bottom = b; }
        public int width() { return right - left; }
        public int height() { return bottom - top; }
    }

    public static Bounds usable(WindowManager wm, Resources res) {
        if (wm == null) return new Bounds(0, 0, 0, 0);
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                return Api30.usable(wm);
            } catch (Throwable ignored) {
                // 落到老路径：拿不到 WindowMetrics 时宁可多算一点系统栏，也不要 0 尺寸。
            }
        }
        final DisplayMetrics dm = new DisplayMetrics();
        final Display d = wm.getDefaultDisplay();
        if (d == null) return new Bounds(0, 0, 0, 0);
        d.getRealMetrics(dm);
        int top = 0, bottom = dm.heightPixels, right = dm.widthPixels;
        final int status = dimen(res, "status_bar_height");
        final int nav = dimen(res, "navigation_bar_height");
        top += status;
        if (dm.widthPixels > dm.heightPixels) {
            // 横屏导航栏通常在侧边；减宽度而不是高度。
            right -= nav;
        } else {
            bottom -= nav;
        }
        return new Bounds(0, top, right, bottom);
    }

    private static int dimen(Resources res, String name) {
        if (res == null) return 0;
        try {
            final int id = res.getIdentifier(name, "dimen", "android");
            return id == 0 ? 0 : res.getDimensionPixelSize(id);
        } catch (Throwable t) {
            return 0;
        }
    }

    /** API 30+ 分支：单独成类，老系统不加载。 */
    private static final class Api30 {
        static Bounds usable(WindowManager wm) {
            final android.view.WindowMetrics m = wm.getCurrentWindowMetrics();
            final Rect r = m.getBounds();
            final android.graphics.Insets ins = m.getWindowInsets().getInsetsIgnoringVisibility(
                    android.view.WindowInsets.Type.systemBars());
            return new Bounds(r.left + ins.left, r.top + ins.top,
                    r.right - ins.right, r.bottom - ins.bottom);
        }
    }
}
