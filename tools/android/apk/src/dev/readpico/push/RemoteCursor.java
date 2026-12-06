/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：40 批 —— 鼠标态的光标几何（纯逻辑，零 Android 依赖）。
 *
 * 为什么抽出来：光标「会不会走出屏幕」「一步是不是恰好 80 px」是两条纯算术，
 * 真机上错了就是准星飘出屏/点不中，但在 JVM 上给一组宽高就能逐条咬住。
 * 壳（RemoteMouseSession）只负责画准星和 dispatchGesture。
 *
 * 三条口径：
 *   ① 初始在可用区中心；
 *   ② 四向移动按屏宽比例取步长（42 批：W/12、W/24、W/48，夹 20..320 px）。
 *      帧内 param 只带**档位编号** 0/1/2；像素由这里按实际可用宽换算，
 *      设备只显示档位名（大/中/小）——两端共用「档位」这一个真相；
 *   ③ 钳制 [left+36, right-36] × [top+36, bottom-36]——41 批光标外圈放大到 64 px
 *      （半径 32），留 36 px 一是保证放大的圈不出屏，二是贴边点击会被系统手势区
 *      吃掉（返回手势/底部条），不是美观问题。
 *
 * English: pure cursor geometry for the mouse mode. Centered start, fixed step from
 * the frame, clamped 16 px inside the usable screen bounds.
 */
package dev.readpico.push;

public final class RemoteCursor {

    /** 42 批：档位 0/1/2 各取屏宽的 1/12、1/24、1/48；夹在 [STEP_MIN, STEP_MAX]。 */
    public static final int STEP_MIN = 20;
    public static final int STEP_MAX = 320;

    /**
     * 档位 → 像素（42 批 · S9U 适配）。1080 → 90/45/22，2960 → 247/123/62。
     * 用 Math.rint（四舍六入五成双）：1080/48 = 22.5 → 22，与令文读数一致；
     * 若用 Math.round 会得到 23，手机默认档手感就和 41 批对不上。
     */
    public static int stepPx(int width, int tier) {
        if (width <= 0) return STEP_MIN;
        final int div = tier == 1 ? 24 : (tier == 2 ? 48 : 12);
        int px = (int) Math.rint(width / (double) div);
        if (px < STEP_MIN) px = STEP_MIN;
        if (px > STEP_MAX) px = STEP_MAX;
        return px;
    }
    /** 距可用区边缘的保底距离：41 批 64 px 外圈 + 4 px 余量，同时避开系统手势区。 */
    public static final int EDGE_MARGIN = 36;

    /* 41 批光标可见性（39g 的结构常量，CrossView 与宿主断言共用同一组数）。 */
    /** 外圈直径：64 px（40 批约 20 px，真机「看不见」）。 */
    public static final int RING_DIAMETER = 64;
    /** 外圈线宽：5 px 纯黑。 */
    public static final int RING_STROKE = 5;
    /** 中心十字臂长（从圆心向外）：20 px。 */
    public static final int CROSS_ARM = 20;
    /** 中心十字线宽：3 px。 */
    public static final int CROSS_STROKE = 3;

    private final int left, top, right, bottom;
    private int x, y;

    public RemoteCursor(int width, int height) {
        this(0, 0, width, height);
    }

    public RemoteCursor(int left, int top, int right, int bottom) {
        this.left = Math.min(left, right);
        this.right = Math.max(left, right);
        this.top = Math.min(top, bottom);
        this.bottom = Math.max(top, bottom);
        center();
    }

    public void center() {
        x = (left + right) / 2;
        y = (top + bottom) / 2;
        clamp();
    }

    private void clamp() {
        final int minX = left + EDGE_MARGIN;
        final int maxX = right - EDGE_MARGIN;
        if (maxX < minX) x = (left + right) / 2;
        else x = Math.max(minX, Math.min(maxX, x));

        final int minY = top + EDGE_MARGIN;
        final int maxY = bottom - EDGE_MARGIN;
        if (maxY < minY) y = (top + bottom) / 2;
        else y = Math.max(minY, Math.min(maxY, y));
    }

    /** 走一步（步长已按屏宽换算成像素）；step ≤ 0 按 STEP_MIN。返回是否真的改变坐标。 */
    public boolean move(RemoteGridNavigator.Direction d, int step) {
        final int s = step > 0 ? step : STEP_MIN;
        final int ox = x, oy = y;
        switch (d) {
            case LEFT:  x -= s; break;
            case RIGHT: x += s; break;
            case UP:    y -= s; break;
            case DOWN:  y += s; break;
            default:    break;
        }
        clamp();
        return ox != x || oy != y;
    }

    public int x() { return x; }
    public int y() { return y; }
    public int left() { return left; }
    public int top() { return top; }
    public int right() { return right; }
    public int bottom() { return bottom; }
    /** 可用区宽度：步长按它换算（不是物理屏宽，已排除系统栏）。 */
    public int width() { return right - left; }
}
