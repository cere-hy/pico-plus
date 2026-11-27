/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2d：横版像素断言（跑在**生产路径**出图上）。
 *
 * 图源：HostRender39B2d 调 WallpaperRenderer.render(...) 得到的 PNG。
 *
 * 判据分组（33 条 = 正常档 14 × 2 图 + 纯日程档 5）：
 *   正常档 14：P1..P8（P3→P3′）、N1..N6；
 *   纯日程档 5：S1..S4 + 新增 S5（小 count 垂直居中）。
 *
 * 本批判据变更（阈值全程固定，不因「调整断言」放宽）：
 *   - P3 → P3′：曲线区墨迹最深 ≥505（旧 30px 空带消失，轴标贴新区间底 519）；
 *   - S3 换样本为 pure5：判据仍是「两栏条数差 ≤1」（去掉 2c pure20 专用的「左栏≥8」）；
 *   - S5 新增：pure5 首行墨迹顶/末行墨迹底到条目区上下缘之差 ≤4px。
 *
 * pure20/pure25/pure30 另做「分栏形态诊断」打印（不计入 33 条），供回执与目视核对。
 * 退出码：0 全 PASS，1 有 FAIL。
 */
import javax.imageio.ImageIO;
import java.awt.image.BufferedImage;
import java.io.File;
import java.util.ArrayList;
import java.util.List;

public class PixelAssert39B2d {

    static int pass = 0, fail = 0;

    static final int LEFT_RIGHT_EDGE = 419;
    static final int CITY_RIGHT_EDGE = 403;
    static final int RIGHT_TEXT_X = 435;
    static final int PURE_LEFT_X0 = 38, PURE_LEFT_X1 = 376;
    static final int PURE_RIGHT_X0 = 392, PURE_RIGHT_X1 = 730;
    static final int ITEMS_TOP = 92, ITEMS_BOTTOM = 502; // pureItemsTop=92, +410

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

    /** 列投影分段：x∈[x0,x1) 内有墨迹的列聚段，空隙 ≤2px 合并。 */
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

    /** 行投影分段：y∈[y0,y1) 内有墨迹的行聚段，空隙 ≤gap 合并。返回 [[start,end]]。 */
    static List<int[]> rows(int[][] g, int x0, int y0, int x1, int y1, int gap) {
        List<int[]> out = new ArrayList<int[]>();
        int s = -1, e = -1;
        for (int y = Math.max(0, y0); y < Math.min(g.length, y1); y++) {
            boolean has = false;
            for (int x = Math.max(0, x0); x < Math.min(g[0].length, x1); x++) {
                if (g[y][x] < 0xFF) { has = true; break; }
            }
            if (has) {
                if (s < 0) s = y;
                else if (y - e > gap) { out.add(new int[]{s, e}); s = y; }
                e = y;
            }
        }
        if (s >= 0) out.add(new int[]{s, e});
        return out;
    }

    static void check(boolean ok, String id, String detail) {
        if (ok) { pass++; System.out.println("[PASS] " + id + "  " + detail); }
        else { fail++; System.out.println("[FAIL] " + id + "  " + detail); }
    }

    /* ============================ 正常档 14 条 ============================ */

    static void assertNormal(int[][] g, String tag) {
        System.out.println("\n=== " + tag + " ===");

        int rightEdge = ink(g, 420, 0, 435, 552);
        check(rightEdge == 0, "P1 右栏净空", "x∈[420,435) 墨迹=" + rightEdge + "（期望0）");

        int bottom = ink(g, 0, 519, 630, 552);
        check(bottom == 0, "P2 底带净空", "y∈[519,552),x<630 墨迹=" + bottom + "（期望0）");

        // P3 → P3′：旧 30px 轴标区（489..519）已并入曲线区，轴标贴新区间底 519。
        // 判曲线区 [249,519) 最深墨迹 ≥505（挡「轴标停在旧 489」）。
        int[] curveInk = bbox(g, 38, 249, 419, 519);
        int curveDeepest = curveInk[4] == 0 ? -1 : curveInk[3];
        check(curveDeepest >= 505, "P3′ 曲线区下探",
                "曲线区 y∈[249,519) 最深墨迹 y=" + curveDeepest + "（期望≥505；旧轴标底≈483）");

        int[] brand = bbox(g, 600, 470, 768, 552);
        int brandMinY = brand[4] == 0 ? -1 : brand[1];
        check(brandMinY >= 519, "P4 角标归位", "角标墨迹 minY=" + brandMinY + "（期望≥519）");

        int precip = ink(g, 45, 451, 412, 470);
        check(precip == 0, "P5 降水柱为空(B)", "y∈[451,470) 墨迹=" + precip + "（期望0）");

        List<int[]> hiRows = rows(g, 60, 99, 200, 240, 4);
        List<int[]> yinRows = rows(g, 38, 185, 42, 300, 4);
        int hiBottom = hiRows.isEmpty() ? -1 : hiRows.get(0)[1];
        int yinTop = yinRows.isEmpty() ? -1 : yinRows.get(yinRows.size() - 1)[0];
        int gapYin = (hiBottom >= 0 && yinTop >= 0) ? yinTop - hiBottom : -1;
        check(gapYin >= 10 && gapYin <= 14, "P7 温度块收拢",
                "大字底 y=" + hiBottom + "，阴顶 y=" + yinTop + "，间隙=" + gapYin + "px（12±2）");

        List<int[]> segs = segments(g, 38, 419, 99, 249);
        int segN = segs.size();
        int[] iconSeg = segN == 0 ? null : segs.get(segN - 1);
        int[] tempSeg = segN < 2 ? null : segs.get(segN - 2);
        int iconLeft = iconSeg == null ? -1 : iconSeg[0];
        int iconRight = iconSeg == null ? -1 : iconSeg[1];
        int iconW = iconSeg == null ? 0 : iconSeg[1] - iconSeg[0] + 1;
        int tempRight = tempSeg == null ? -1 : tempSeg[1];
        int gapX = (tempRight >= 0 && iconLeft >= 0) ? iconLeft - tempRight - 1 : -1;

        check(segN >= 3 && gapX >= 16 && iconW >= 55 && iconW <= 105, "N1 图标-温度间距",
                "温度块分 " + segN + " 段；低温右缘=" + tempRight + "，图标段=[" + iconLeft + ","
                        + iconRight + "] 宽=" + iconW + "，x间距=" + gapX + "px（期望≥16、图标宽55..105）");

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

        int[] title = bbox(g, 415, 30, 700, 62);
        int titleLeft = title[4] == 0 ? -1 : title[0];
        check(titleLeft >= RIGHT_TEXT_X - 1 && titleLeft <= RIGHT_TEXT_X + 2, "N3 右栏文本起点",
                "日程标题墨迹左缘=" + titleLeft + "（期望435±1，挡两栏贴死）");

        int gutter = (iconRight >= 0 && titleLeft >= 0) ? titleLeft - iconRight - 1 : -1;
        check(gutter >= 24, "N4 两栏留白沟",
                "图标墨迹右缘=" + iconRight + "，日程文本左缘=" + titleLeft
                        + "，留白=" + gutter + "px（期望≥24）");

        int cityRightFull = bbox(g, 330, 55, 430, 105)[4] == 0 ? -1 : bbox(g, 330, 55, 430, 105)[2];
        int cityGap = (cityRightFull >= 0 && titleLeft >= 0) ? titleLeft - cityRightFull - 1 : -1;
        check(cityGap >= 24, "N5 城市-日程间距",
                "城市墨迹右缘=" + cityRightFull + "，日程文本左缘=" + titleLeft
                        + "，间距=" + cityGap + "px（期望≥24，与 N4 同源）");

        List<int[]> hiRowsForN6 = rows(g, 60, 99, 200, 240, 4);
        int hiBottomN6 = hiRowsForN6.isEmpty() ? -1 : hiRowsForN6.get(0)[1];
        check(hiBottomN6 >= 0 && hiBottomN6 <= 210, "N6 温度块上移",
                "大字墨迹底 y=" + hiBottomN6 + "（期望≤210；块 180 时为 227）");

        check(iconW >= 55 && iconW <= 105 && iconRight <= LEFT_RIGHT_EDGE, "P6 图标在位",
                "图标段 x∈[" + iconLeft + "," + iconRight + "] 宽=" + iconW
                        + "（框宽100→墨迹≈70，宽55..105 且右缘≤419）");

        check(cityRightFull >= CITY_RIGHT_EDGE - 2 && cityRightFull <= CITY_RIGHT_EDGE + 2,
                "P8 城市右缘", "城市墨迹右缘=" + cityRightFull + "（期望403±2）");
    }

    /* ============================ 纯日程档 5 条 ============================ */

    static List<int[]> pureRows(int[][] g, int x0, int x1) {
        return rows(g, x0, 96, x1, 540, 6);
    }

    static void assertPure(int[][] g, String tag) {
        System.out.println("\n=== " + tag + "（纯日程档）===");

        int rightInk = ink(g, PURE_RIGHT_X0, 100, PURE_RIGHT_X1, 540);
        int beyondRight = ink(g, PURE_RIGHT_X1, 0, 768, 552);
        check(rightInk >= 200 && beyondRight == 0, "S1 纯日程右栏净空",
                "右栏 [392,730)×[100,540) 墨迹=" + rightInk + "（期望≥200，挡单栏残留）；"
                        + "x∈[730,768) 墨迹=" + beyondRight + "（期望0）");

        int lowerBand = ink(g, 0, 544, 768, 552);
        int contentBottom = 0;
        int[] all = bbox(g, 0, 0, 768, 552);
        if (all[4] > 0) contentBottom = all[3];
        check(lowerBand == 0 && contentBottom <= 544, "S2 纯日程底部净空",
                "y∈[544,552) 墨迹=" + lowerBand + "（期望0），内容最深 y=" + contentBottom + "（期望≤544）");

        List<int[]> lRows = pureRows(g, PURE_LEFT_X0, PURE_LEFT_X1);
        List<int[]> rRows = pureRows(g, PURE_RIGHT_X0, PURE_RIGHT_X1);
        int lItems = lRows.size(), rItems = rRows.size();
        // 判据不变：两栏条数差 ≤1。2c 的「左栏≥8」是 pure20 专用，本批换 pure5 样本须去掉。
        check(Math.abs(lItems - rItems) <= 1, "S3 两栏条数均衡",
                "左栏行=" + lItems + "，右栏行=" + rItems + "，差=" + Math.abs(lItems - rItems)
                        + "（期望≤1；pure5 应 3/2）");

        List<int[]> top = rows(g, 0, 0, 768, 40, 2);
        int topH = top.isEmpty() ? 0 : top.get(0)[1] - top.get(0)[0] + 1;
        check(top.size() == 1 && topH <= 28, "S4 顶带单行",
                "y∈[0,40) 行段数=" + top.size() + "，首段高=" + topH + "px（期望1 段、≤28）");

        // S5：小 count 垂直居中（仅 pure5 图）。量左栏内容块到条目区上下缘的留白差。
        // 条目区 y=[92,502)；左栏 x=[38,376)。首行墨迹顶=minY，末行墨迹底=maxY。
        int topGap = -1, botGap = -1, diff = -1;
        if (!lRows.isEmpty()) {
            int firstInkTop = lRows.get(0)[0];
            int lastInkBottom = lRows.get(lRows.size() - 1)[1];
            topGap = firstInkTop - ITEMS_TOP;
            botGap = ITEMS_BOTTOM - lastInkBottom;
            diff = Math.abs(topGap - botGap);
        }
        check(diff >= 0 && diff <= 4, "S5 小 count 垂直居中",
                "左栏 " + lItems + " 行；首行墨迹顶=" + (lRows.isEmpty() ? -1 : lRows.get(0)[0])
                        + "，末行墨迹底=" + (lRows.isEmpty() ? -1 : lRows.get(lRows.size() - 1)[1])
                        + "；topGap=" + topGap + "，botGap=" + botGap + "，diff=" + diff + "px（期望≤4）");
    }

    /** 分栏形态诊断（不计入 33 条）：打印每栏行数与最深墨迹，核对 ceil 分配与汇总行。 */
    static void diagnose(int[][] g, String tag, int count) {
        List<int[]> lRows = pureRows(g, PURE_LEFT_X0, PURE_LEFT_X1);
        List<int[]> rRows = pureRows(g, PURE_RIGHT_X0, PURE_RIGHT_X1);
        int[] lb = bbox(g, PURE_LEFT_X0, 96, PURE_LEFT_X1, 540);
        int[] rb = bbox(g, PURE_RIGHT_X0, 96, PURE_RIGHT_X1, 540);
        System.out.printf("[DIAG] %s count=%d 左栏行=%d 右栏行=%d 左底=%d 右底=%d%n",
                tag, count, lRows.size(), rRows.size(),
                lb[4] == 0 ? -1 : lb[3], rb[4] == 0 ? -1 : rb[3]);
    }

    public static void main(String[] args) throws Exception {
        System.out.println("### 39B-2d 像素断言（生产路径出图）###");
        // 固定顺序：normal, extreme, pure5, pure20, pure25, pure30
        String[] files = args.length >= 6 ? args : new String[]{
                "/workspace/v39b2d-normal.png", "/workspace/v39b2d-extreme.png",
                "/workspace/v39b2d-pure5.png", "/workspace/v39b2d-pure20.png",
                "/workspace/v39b2d-pure25.png", "/workspace/v39b2d-pure30.png"};
        assertNormal(load(files[0]), "normal");
        assertNormal(load(files[1]), "extreme");
        assertPure(load(files[2]), "pure5");
        diagnose(load(files[3]), "pure20", 20);
        diagnose(load(files[4]), "pure25", 25);
        diagnose(load(files[5]), "pure30", 30);
        System.out.println("\n=== 汇总 ===");
        System.out.println(pass + " passed, " + fail + " failed — " + (fail == 0 ? "ALL PASS" : "HAS FAILURE"));
        System.exit(fail == 0 ? 0 : 1);
    }
}
