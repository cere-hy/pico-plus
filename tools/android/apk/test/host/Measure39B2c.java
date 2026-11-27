/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2c：温度块 180→150 后 baseline 锚点重算的宿主实测。
 *
 * 不猜 ascent（39B-2a 的教训：AWT ascent 含大量上方留白），直接用生产同款
 * Canvas/Paint 替身把字符串画到 Bitmap 上，读像素得到「相对 baseline 的墨迹 bbox」，
 * 再按 landTempLayout 的块内垂直居中规则解出新的 HI/YIN 锚点。
 */
import com.cere.readpico.wallpaper.*;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;

public class Measure39B2c {

    static final int W = 420, H = 320, BASE = 220, X = 20;

    /** 返回 {inkTop, inkBottom}（相对 baseline 的 y 偏移，负=上方）。 */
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
                int rgb = bm.getPixel(x, y);
                if (((rgb >>> 16) & 0xFF) < 0xFF) {
                    if (y < top) top = y;
                    if (y > bottom) bottom = y;
                    if (x < left) left = x;
                    if (x > right) right = x;
                }
            }
        }
        System.out.printf("  \"%s\" size=%.0f  ink x=[%d,%d] w=%d  y=[%d,%d] h=%d  (rel baseline: top=%d bottom=%d)%n",
                s, size, left - X, right - X, right - left + 1,
                top - BASE, bottom - BASE, bottom - top + 1, top - BASE, bottom - BASE);
        return new int[]{top - BASE, bottom - BASE};
    }

    public static void main(String[] args) {
        System.out.println("== 高温/低温/阴 墨迹（相对 baseline）==");
        int[] hi3 = ink("19°", V3LayoutSpec.LAND_TEMP_HI_PX);
        int[] hi4 = ink("-12°", V3LayoutSpec.LAND_TEMP_HI4_PX);
        int[] hiMin = ink("-12°", V3LayoutSpec.LAND_TEMP_HI_MIN_PX);
        int[] yin = ink("阴", V3LayoutSpec.LAND_TODO_PX);

        for (int blockH : new int[]{180, 150}) {
            int hiH = hi3[1] - hi3[0];
            int yinH = yin[1] - yin[0];
            int total = hiH + 12 + yinH;
            int padTop = (blockH - total) / 2;
            int hiBase = padTop - hi3[0];
            int yinTop = padTop + hiH + 12;
            int yinBase = yinTop - yin[0];
            System.out.printf("%n== blockH=%d ==%n", blockH);
            System.out.printf("  hiInkH=%d yinInkH=%d total=%d padTop=%d%n", hiH, yinH, total, padTop);
            System.out.printf("  -> HI_BASE_OFF=%d  YIN_BASE_OFF=%d%n", hiBase, yinBase);
            System.out.printf("     check: hi ink y=[%d,%d] yin ink y=[%d,%d] gap=%d%n",
                    hiBase + hi3[0], hiBase + hi3[1], yinBase + yin[0], yinBase + yin[1],
                    (yinBase + yin[0]) - (hiBase + hi3[1]));
            System.out.printf("     block 150 fit: hi4(88) inkH=%d, hiMin(80) inkH=%d%n",
                    hi4[1] - hi4[0], hiMin[1] - hiMin[0]);
        }
    }
}
