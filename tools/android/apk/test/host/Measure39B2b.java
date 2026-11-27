/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2b：温度串宽度与图标墨迹几何的宿主实测（调用生产常量与图标数据，
 * 不是平行实现——用的是同一个 Paint 替身度量 + MeteoIconPaths 的真实折线点）。
 */
import com.cere.readpico.wallpaper.*;
import android.graphics.Paint;

public class Measure39B2b {

    static void text(String s, float size) {
        Paint p = new Paint();
        p.setTextSize(size);
        System.out.printf("  measureText(\"%s\", %.0f) = %.1f%n", s, size, p.measureText(s));
    }

    /** 图标折线点集的 viewBox 包围盒 → 按 size 缩放的墨迹 bbox。 */
    static void icon(String name, float size) {
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (MeteoIconPaths.Stroke st : MeteoIconPaths.strokes(name)) {
            float[] pts = st.pts;
            for (int i = 0; i + 1 < pts.length; i += 2) {
                minX = Math.min(minX, pts[i]);
                maxX = Math.max(maxX, pts[i]);
                minY = Math.min(minY, pts[i + 1]);
                maxY = Math.max(maxY, pts[i + 1]);
            }
        }
        float scale = size / 64f;
        System.out.printf("  icon(%s, size=%.0f) viewBox x=[%.2f,%.2f] y=[%.2f,%.2f]"
                        + " -> ink %.1f x %.1f (scale %.3f)%n",
                name, size, minX, maxX, minY, maxY,
                (maxX - minX) * scale, (maxY - minY) * scale, scale);
        System.out.printf("    at left=%.1f -> ink x=[%.1f,%.1f]%n",
                0f, minX * scale, maxX * scale);
    }

    public static void main(String[] args) {
        System.out.println("== 温度串宽度 ==");
        text("19°", V3LayoutSpec.LAND_TEMP_HI_PX);
        text("10°", V3LayoutSpec.LAND_TEMP_LO_PX);
        text("-12°", V3LayoutSpec.landHiFontSize("-12°"));
        text("-9°", V3LayoutSpec.landHiFontSize("-9°"));
        text("阴", V3LayoutSpec.LAND_TODO_PX);
        text("杨浦", V3LayoutSpec.LAND_TOP_PX);
        text("2026-11-27  周五", V3LayoutSpec.LAND_TOP_PX);

        System.out.println("\n== 图标墨迹（viewBox 点集）==");
        String name = MeteoIconPaths.resolveIconName(104, "阴", 10);
        System.out.println("  resolveIconName(104,\"阴\",10) = " + name);
        icon(name, 160f);
        icon(name, 120f);
        icon(name, 112f);
        icon(name, 100f);

        System.out.println("\n== 组合宽（左起 padX=38）==");
        Paint p = new Paint();
        p.setTextSize(V3LayoutSpec.LAND_TEMP_HI_PX);
        float hi = p.measureText("19°");
        p.setTextSize(V3LayoutSpec.LAND_TEMP_LO_PX);
        float lo = p.measureText("10°");
        float gap = V3LayoutSpec.sublineGap(V3LayoutSpec.LAND_TEMP_LO_PX) * 0.5f;
        System.out.printf("  normal: 38 + %.1f + %.1f + %.1f = %.1f (right edge)%n",
                hi, gap, lo, 38 + hi + gap + lo);
        p.setTextSize(V3LayoutSpec.landHiFontSize("-12°"));
        float hi4 = p.measureText("-12°");
        p.setTextSize(V3LayoutSpec.LAND_TEMP_LO_PX);
        float lo2 = p.measureText("-9°");
        float gap2 = V3LayoutSpec.sublineGap(V3LayoutSpec.LAND_TEMP_LO_PX) * 0.5f;
        System.out.printf("  extreme: 38 + %.1f + %.1f + %.1f = %.1f (right edge)%n",
                hi4, gap2, lo2, 38 + hi4 + gap2 + lo2);
    }
}
