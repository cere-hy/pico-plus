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
 *   ② 四向移动固定步长（80/40/20，由帧内 param 携带，不在手机侧记状态）；
 *   ③ 钳制 [left+36, right-36] × [top+36, bottom-36]——41 批光标外圈放大到 64 px
 *      （半径 32），留 36 px 一是保证放大的圈不出屏，二是贴边点击会被系统手势区
 *      吃掉（返回手势/底部条），不是美观问题。
 *
 * English: pure cursor geometry for the mouse mode. Centered start, fixed step from
 * the frame, clamped 16 px inside the usable screen bounds.
 */
package dev.readpico.push;

public final class RemoteCursor {

    /** 默认步长；帧没带（老固件）时用它。 */
    public static final int STEP_DEFAULT = 80;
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

    /** 走一步。step ≤ 0 按默认 80；返回是否真的改变了坐标（贴边时为 false）。 */
    public boolean move(RemoteGridNavigator.Direction d, int step) {
        final int s = step > 0 ? step : STEP_DEFAULT;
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
}
