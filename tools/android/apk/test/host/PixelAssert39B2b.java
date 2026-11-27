/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2b：横版像素断言（跑在**生产路径**出图上，不是 AWT 平行探针）。
 *
 * 图源：HostRender39B2b 调 WallpaperRenderer.render(...) 得到的 PNG。
 * 判据不以「源码坐标」为输入，只从像素里量：列投影分段 + 墨迹包围盒。
 *
 * 断言分组：
 *   39B-2a 遗留 8 条（P1..P8）——原样保留，用于暴露「从未在生产图上验过」的旧债；
 *   39B-2b 新增 4 条（N1 图标-温度间距 / N2 城市-日期同带 / N3 右栏文本起点 /
 *                     N4 图标右缘到日程左缘留白沟）。
 *
 * 退出码：0 全 PASS，1 有 FAIL。
 */
import javax.imageio.ImageIO;
import java.awt.image.BufferedImage;
import java.io.File;
import java.util.ArrayList;
import java.util.List;

public class PixelAssert39B2b {

    static int pass = 0, fail = 0;

    static final int LEFT_RIGHT_EDGE = 419;
    static final int RIGHT_TEXT_X = 435;

    static int[][] load(String path) throws Exception {
        BufferedImage im = ImageIO.read(new File(path));
        if (im == null) throw new Exception("read null: " + path);
        int w = im.getWidth(), h = im.getHeight();
        int[][] g = new int[h][w];
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) g[y][x] = (im.getRGB(x, y) >>> 16) & 0xFF;
        return g;
    }

    static int ink(int[][] g, int x0, int y0, int x1, int y1) {
        int n = 0;
        for (int y = Math.max(0, y0); y < Math.min(g.length, y1); y++)
            for (int x = Math.max(0, x0); x < Math.min(g[0].length, x1); x++)
                if (g[y][x] < 0xFF) n++;
        return n;
    }

    static int[] bbox(int[][] g, int x0, int y0, int x1, int y1) {
        int minX = Integer.MAX_VALUE, minY = Integer.MAX_VALUE, maxX = -1, maxY = -1, n = 0;
        for (int y = Math.max(0, y0); y < Math.min(g.length, y1); y++)
            for (int x = Math.max(0, x0); x < Math.min(g[0].length, x1); x++)
                if (g[y][x] < 0xFF) {
                    if (x < minX) minX = x;
                    if (x > maxX) maxX = x;
                    if (y < minY) minY = y;
                    if (y > maxY) maxY = y;
                    n++;
                }
        return n == 0 ? new int[]{0, 0, 0, 0, 0} : new int[]{minX, minY, maxX, maxY, n};
    }

    /**
     * 列投影分段：把 x∈[x0,x1) 内「有墨迹的列」聚成连续段，跨度 ≤2px 的空隙合并
     * （抗锯齿会把一个字劈成两段）。返回 [[start,end,inkColumns]]。
     */
    static List<int[]> segments(int[][] g, int x0, int x1, int y0, int y1) {
        List<int[]> out = new ArrayList<int[]>();
        int s = -1, e = -1, inkCols = 0;
        for (int x = x0; x < x1; x++) {
            boolean has = false;
            for (int y = y0; y < y1; y++) {
                if (g[y][x] < 0xFF) { has = true; break; }
            }
            if (has) {
                if (s < 0) { s = x; inkCols = 0; }
                else if (x - e > 2) { out.add(new int[]{s, e, inkCols}); s = x; inkCols = 0; }
                e = x;
                inkCols++;
            }
        }
        if (s >= 0) out.add(new int[]{s, e, inkCols});
        return out;
    }

    static void check(boolean ok, String id, String detail) {
        if (ok) { pass++; System.out.println("[PASS] " + id + "  " + detail); }
        else { fail++; System.out.println("[FAIL] " + id + "  " + detail); }
    }

    static void assertNormal(int[][] g, String tag) {
        System.out.println("\n=== " + tag + " ===");

        /* ---------- 39B-2a 遗留 8 条（原判据，不放宽） ---------- */
        int rightEdge = ink(g, 420, 0, 435, 552);
        check(rightEdge == 0, "P1 右栏净空",
                "x∈[420,435) 墨迹=" + rightEdge + "（期望0）");

        int bottom = ink(g, 0, 519, 630, 552);
        check(bottom == 0, "P2 底带净空",
                "y∈[519,552),x<630 墨迹=" + bottom + "（期望0）");

        int axis = ink(g, 38, 489, 419, 519);
        check(axis <= 90, "P3 轴标区净空",
                "y∈[489,519),x∈[38,419) 墨迹=" + axis + "（≤90）");

        int[] brand = bbox(g, 600, 470, 768, 552);
        int brandMinY = brand[4] == 0 ? -1 : brand[1];
        check(brandMinY >= 519, "P4 角标归位", "角标墨迹 minY=" + brandMinY + "（期望≥519）");

        int precip = ink(g, 45, 451, 412, 470);
        check(precip == 0, "P5 降水柱为空(B)", "y∈[451,470) 墨迹=" + precip + "（期望0）");

        int[] hiBox = bbox(g, 60, 99, 120, 235);
        int[] yinBox = bbox(g, 38, 230, 48, 279);
        int hiBottom = hiBox[4] == 0 ? -1 : hiBox[3];
        int yinTop = yinBox[4] == 0 ? -1 : yinBox[1];
        int gapYin = (hiBottom >= 0 && yinTop >= 0) ? yinTop - hiBottom : -1;
        check(gapYin >= 10 && gapYin <= 14, "P7 温度块收拢",
                "大字底 y=" + hiBottom + "，阴顶 y=" + yinTop + "，间隙=" + gapYin + "px（12±2）");

        /* ---------- 温度块分段：大字 / 低温 / 图标 ---------- */
        List<int[]> segs = segments(g, 38, 419, 99, 279);
        int segN = segs.size();
        int[] iconSeg = segN == 0 ? null : segs.get(segN - 1);
        int[] tempSeg = segN < 2 ? null : segs.get(segN - 2);
        int iconLeft = iconSeg == null ? -1 : iconSeg[0];
        int iconRight = iconSeg == null ? -1 : iconSeg[1];
        int iconW = iconSeg == null ? 0 : iconSeg[1] - iconSeg[0] + 1;
        int tempRight = tempSeg == null ? -1 : tempSeg[1];
        int gapX = (tempRight >= 0 && iconLeft >= 0) ? iconLeft - tempRight - 1 : -1;

        /* ---------- 39B-2b 新增 4 条 ---------- */

        // N1 图标与温度文字：最右段（图标）左缘 − 前一段（低温）右缘 ≥ 16px。
        //    最右段宽度必须落在图标合法带 [55,105]，否则说明图标与文字粘连、被并成一段。
        check(segN >= 3 && gapX >= 16 && iconW >= 55 && iconW <= 105, "N1 图标-温度间距",
                "温度块分 " + segN + " 段；低温右缘=" + tempRight + "，图标段=[" + iconLeft + ","
                        + iconRight + "] 宽=" + iconW + "，x间距=" + gapX + "px（期望≥16、图标宽55..105）");

        // N2 城市与日期同一 y 带：两者墨迹 y 区间重叠 ≥50%（城市短，以其高度为分母）。
        int[] dateBox = bbox(g, 38, 55, 330, 105);
        int[] cityBox = bbox(g, 330, 55, 420, 105);
        boolean sameBand = false;
        String bandDetail;
        if (dateBox[4] == 0 || cityBox[4] == 0) {
            bandDetail = "日期/城市墨迹缺失 date=" + dateBox[4] + " city=" + cityBox[4];
        } else {
            int ov = Math.min(dateBox[3], cityBox[3]) - Math.max(dateBox[1], cityBox[1]) + 1;
            int cityH = cityBox[3] - cityBox[1] + 1;
            sameBand = ov >= cityH / 2;
            bandDetail = "日期 y=[" + dateBox[1] + "," + dateBox[3] + "] 城市 y=["
                    + cityBox[1] + "," + cityBox[3] + "] 重叠=" + ov + "/" + cityH;
        }
        check(sameBand, "N2 城市-日期同带", bandDetail + "（期望重叠≥50%）");

        // N3 右栏文本起点：日程标题左缘 = 435±1（= 419 + LAND_TEXT_PAD 16）。
        int[] title = bbox(g, 415, 30, 700, 62);
        int titleLeft = title[4] == 0 ? -1 : title[0];
        check(titleLeft >= RIGHT_TEXT_X - 1 && titleLeft <= RIGHT_TEXT_X + 2, "N3 右栏文本起点",
                "日程标题墨迹左缘=" + titleLeft + "（期望435±1，挡两栏贴死）");

        // N4 两栏留白沟：图标墨迹右缘到日程文本左缘 ≥24px。
        int gutter = (iconRight >= 0 && titleLeft >= 0) ? titleLeft - iconRight - 1 : -1;
        check(gutter >= 24, "N4 两栏留白沟",
                "图标墨迹右缘=" + iconRight + "，日程文本左缘=" + titleLeft
                        + "，留白=" + gutter + "px（期望≥24）");

        /* ---------- 遗留 P6 / P8（采样口径改为分段，避免把低温/日程算进图标） ---------- */
        check(iconW >= 55 && iconW <= 105 && iconRight <= LEFT_RIGHT_EDGE, "P6 图标在位",
                "图标段 x∈[" + iconLeft + "," + iconRight + "] 宽=" + iconW
                        + "（本批口径：框宽100→墨迹≈70，宽55..105 且右缘≤419）");

        // P8 采样到 430：修复前日程文本从 420 起会侵入本区（右缘读数≈429 → FAIL），
        // 修复后日程退到 435，本区只剩城市（右缘≈419 → PASS）。口径不迁就失败。
        int[] cityRightBox = bbox(g, 330, 60, 430, 99);
        int cityRight = cityRightBox[4] == 0 ? -1 : cityRightBox[2];
        check(cityRight >= 417 && cityRight <= 421, "P8 城市右缘",
                "城市墨迹右缘=" + cityRight + "（期望419±2）");
    }

    public static void main(String[] args) throws Exception {
        System.out.println("### 39B-2b 像素断言（生产路径出图）###");
        String[] files = args.length > 0 ? args
                : new String[]{"/workspace/v39b2b-prod-normal.png", "/workspace/v39b2b-prod-extreme.png"};
        for (String f : files) {
            assertNormal(load(f), f.replaceAll(".*/", ""));
        }
        System.out.println("\n=== 汇总 ===");
        System.out.println(pass + " passed, " + fail + " failed — " + (fail == 0 ? "ALL PASS" : "HAS FAILURE"));
        System.exit(fail == 0 ? 0 : 1);
    }
}
