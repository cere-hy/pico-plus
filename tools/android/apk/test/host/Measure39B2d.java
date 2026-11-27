/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2d：宿主实测——纯日程条目/轴标墨迹相对 baseline 的偏移，
 * 用于第 4 项「小 count 垂直居中」公式定参，以及第 3 项 P3′ 轴标最深 y 定参。
 * 不猜 ascent（AWT ascent 含大量上方留白），直接画像素读 bbox。
 */
import com.cere.readpico.wallpaper.*;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;

public class Measure39B2d {

    static final int W = 480, H = 120, BASE = 80, X = 20;

    /** 返回 {inkTop, inkBottom, inkLeft, inkRight}（相对 baseline/起点）。 */
    static int[] ink(String s, float size) {
        Bitmap bm = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(bm);
        c.drawColor(0xFFFFFFFF);
        Paint p = new Paint();
        p.setAntiAlias(true);
        p.setTextSize(size);
        p.setColor(0xFF000000);
        p.setTextAlign(Paint.Align.LEFT);
        c.drawText(s, X, BASE, p);
        int top = Integer.MAX_VALUE, bottom = -1, left = Integer.MAX_VALUE, right = -1;
        for (int y = 0; y < H; y++) {
            for (int x = 0; x < W; x++) {
                if (((bm.getPixel(x, y) >>> 16) & 0xFF) < 0xFF) {
                    if (y < top) top = y;
                    if (y > bottom) bottom = y;
                    if (x < left) left = x;
                    if (x > right) right = x;
                }
            }
        }
        int[] r = {top - BASE, bottom - BASE, left - X, right - X};
        System.out.printf("  \"%s\" size=%.0f  inkY=[%d,%d] h=%d  inkX=[%d,%d] w=%d%n",
                s, size, r[0], r[1], r[1] - r[0] + 1, r[2], r[3], r[3] - r[2] + 1);
        return r;
    }

    public static void main(String[] args) throws Exception {
        System.out.println("== 纯日程条目 22px 墨迹 ==");
        int[] item = ink("09:00 晨会", V3LayoutSpec.LAND_TODO_PX);
        ink("其余 1 项", V3LayoutSpec.LAND_TODO_PX);
        System.out.println("== 轴标 16px 数字墨迹 ==");
        int[] axis = ink("09:00", V3LayoutSpec.LAND_AXIS_PX);

        int rowH = Math.max(1, Math.round(V3LayoutSpec.LAND_TODO_PX * V3LayoutSpec.TODO_LINE_SPACING));
        int itemsTop = V3LayoutSpec.pureItemsTop();
        int itemsBottom = itemsTop + V3LayoutSpec.LAND_PURE_ITEMS_PX;
        System.out.printf("%n条目区 y=[%d,%d) 高=%d  rowH=%d  条目墨迹 [%d,%d] 高=%d%n",
                itemsTop, itemsBottom, V3LayoutSpec.LAND_PURE_ITEMS_PX, rowH,
                item[0], item[1], item[1] - item[0] + 1);

        // 居中：N 行（含可能的汇总行）内容块顶=firstBase+item[0]，底=lastBase+item[1]
        // 令 topGap==bottomGap：
        //   (firstBase+item[0]) - itemsTop = itemsBottom - (firstBase+(N-1)*rowH+item[1])
        //   => firstBase = (itemsTop+itemsBottom - item[0] - item[1] - (N-1)*rowH)/2
        System.out.println("== 垂直居中 firstBaseline（令 topGap==bottomGap）==");
        for (int N : new int[]{1, 2, 3, 4, 5, 6}) {
            float firstBase = (itemsTop + itemsBottom - item[0] - item[1] - (N - 1) * rowH) / 2f;
            int topGap = Math.round(firstBase + item[0]) - itemsTop;
            int lastBase = Math.round(firstBase + (N - 1) * rowH);
            int bottomGap = itemsBottom - (lastBase + item[1]);
            System.out.printf("  N=%d firstBase=%.1f topGap=%d bottomGap=%d diff=%d%n",
                    N, firstBase, topGap, bottomGap, Math.abs(topGap - bottomGap));
        }

        // 轴标最深 y：curveBottom = curveTop + curveH；axisBase = curveBottom - descent
        // descent 由 getFontMetrics 取；墨迹底 = axisBase + axisInkBottom
        Paint p = new Paint();
        p.setTextSize(V3LayoutSpec.LAND_AXIS_PX);
        float descent = p.getFontMetrics().descent;
        int curveTop = V3LayoutSpec.landCurveTop();
        int curveBottom = curveTop + 270; // 第3项曲线区扩到 270
        float axisBase = curveBottom - descent;
        System.out.printf("%n轴标: descent=%.1f curveTop=%d curveBottom=%d axisBase=%.1f 墨迹底≈%d%n",
                descent, curveTop, curveBottom, axisBase, Math.round(axisBase + axis[1]));
        System.out.printf("P3′ 要求曲线墨迹最深 ≥505；P2 要求 y∈[519,552) 无墨迹%n");
    }
}
