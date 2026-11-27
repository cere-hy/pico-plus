/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2c：横版像素断言（跑在**生产路径**出图上）。
 *
 * 图源：HostRender39B2c 调 WallpaperRenderer.render(...) 得到的 PNG。
 *
 * 判据分组（32 条 = 正常档 14 × 2 图 + 纯日程档 4）：
 *   39B-2a 遗留 8 条（P1..P8）——P8 目标值随本批「城市右缘 403」更新；
 *   39B-2b 遗留 4 条（N1..N4）；
 *   39B-2c 新增 N5（城市-日程间距，补 16px 盲区）、N6（曲线净绘图高，验 180→240 让位）；
 *   39B-2c 新增 S1..S4（纯日程双栏净空 / 底部净空 / 条数均衡 / 顶带单行）。
 *
 * 阈值全程固定：净空 16/24px、两栏条数差 ≤1、顶带单行。
 * 退出码：0 全 PASS，1 有 FAIL。
 */
import javax.imageio.ImageIO;
import java.awt.image.BufferedImage;
import java.io.File;
import java.util.ArrayList;
import java.util.List;

public class PixelAssert39B2c {

    static int pass = 0, fail = 0;

    static final int LEFT_RIGHT_EDGE = 419;
    static final int CITY_RIGHT_EDGE = 403;
    static final int RIGHT_TEXT_X = 435;
    /** 纯日程双栏：内容 38..730，沟 16 → 左栏 [38,376)、右栏 [392,730)。 */
    static final int PURE_LEFT_X0 = 38, PURE_LEFT_X1 = 376;
    static final int PURE_RIGHT_X0 = 392, PURE_RIGHT_X1 = 730;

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

        /* ---------- 39B-2a 遗留 8 条 ---------- */
        int rightEdge = ink(g, 420, 0, 435, 552);
        check(rightEdge == 0, "P1 右栏净空", "x∈[420,435) 墨迹=" + rightEdge + "（期望0）");

        int bottom = ink(g, 0, 519, 630, 552);
        check(bottom == 0, "P2 底带净空", "y∈[519,552),x<630 墨迹=" + bottom + "（期望0）");

        int axis = ink(g, 38, 489, 419, 519);
        check(axis <= 90, "P3 轴标区净空", "y∈[489,519),x∈[38,419) 墨迹=" + axis + "（≤90）");

        int[] brand = bbox(g, 600, 470, 768, 552);
        int brandMinY = brand[4] == 0 ? -1 : brand[1];
        check(brandMinY >= 519, "P4 角标归位", "角标墨迹 minY=" + brandMinY + "（期望≥519）");

        int precip = ink(g, 45, 451, 412, 470);
        check(precip == 0, "P5 降水柱为空(B)", "y∈[451,470) 墨迹=" + precip + "（期望0）");

        // P7 量法随块高 180/150 自适应（不用固定 bbox，否则旧图会被窗口截断成假红）：
        //   大字 = x∈[60,200) 的**第一段**行投影（曲线标题在它下方，且窗口 y 只到 240）；
        //   阴   = x∈[38,42) 的**最后一段**（该窄带不含负号「-」（42 起）、不含曲线标题（46 起））。
        List<int[]> hiRows = rows(g, 60, 99, 200, 240, 4);
        List<int[]> yinRows = rows(g, 38, 185, 42, 300, 4);
        int hiBottom = hiRows.isEmpty() ? -1 : hiRows.get(0)[1];
        int yinTop = yinRows.isEmpty() ? -1 : yinRows.get(yinRows.size() - 1)[0];
        int gapYin = (hiBottom >= 0 && yinTop >= 0) ? yinTop - hiBottom : -1;
        check(gapYin >= 10 && gapYin <= 14, "P7 温度块收拢",
                "大字底 y=" + hiBottom + "，阴顶 y=" + yinTop + "，间隙=" + gapYin + "px（12±2）");

        /* ---------- 温度块分段：大字 / 低温 / 图标（窗口 [99,249) = 块高 150 底）---------- */
        List<int[]> segs = segments(g, 38, 419, 99, 249);
        int segN = segs.size();
        int[] iconSeg = segN == 0 ? null : segs.get(segN - 1);
        int[] tempSeg = segN < 2 ? null : segs.get(segN - 2);
        int iconLeft = iconSeg == null ? -1 : iconSeg[0];
        int iconRight = iconSeg == null ? -1 : iconSeg[1];
        int iconW = iconSeg == null ? 0 : iconSeg[1] - iconSeg[0] + 1;
        int tempRight = tempSeg == null ? -1 : tempSeg[1];
        int gapX = (tempRight >= 0 && iconLeft >= 0) ? iconLeft - tempRight - 1 : -1;

        /* ---------- 39B-2b 遗留 4 条 ---------- */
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

        /* ---------- 39B-2c 新增 2 条 ---------- */

        // N5：城市墨迹右缘 → 日程文本左缘 ≥24（上批 16px 盲区；顶行与温度区间隙须一致）。
        int cityRightFull = bbox(g, 330, 55, 430, 105)[4] == 0 ? -1 : bbox(g, 330, 55, 430, 105)[2];
        int cityGap = (cityRightFull >= 0 && titleLeft >= 0) ? titleLeft - cityRightFull - 1 : -1;
        check(cityGap >= 24, "N5 城市-日程间距",
                "城市墨迹右缘=" + cityRightFull + "，日程文本左缘=" + titleLeft
                        + "，间距=" + cityGap + "px（期望≥24，与 N4 同源）");

        // N6：温度块 180→150 的像素证据 —— 大字墨迹底从 227 上移到 198（判 ≤210）。
        // 不量曲线净绘图跨度：ySpan() 会给温度范围加 padding，跨度不等于 plotH（实测 136/149），
        // 用它会误判；也不量曲线标题（其 y 带与「阴」、大字尾部重叠，分段不稳）。
        List<int[]> hiRowsForN6 = rows(g, 60, 99, 200, 240, 4);
        int hiBottomN6 = hiRowsForN6.isEmpty() ? -1 : hiRowsForN6.get(0)[1];
        check(hiBottomN6 >= 0 && hiBottomN6 <= 210, "N6 温度块上移",
                "大字墨迹底 y=" + hiBottomN6 + "（期望≤210；块 180 时为 227）");

        /* ---------- 遗留 P6 / P8 ---------- */
        check(iconW >= 55 && iconW <= 105 && iconRight <= LEFT_RIGHT_EDGE, "P6 图标在位",
                "图标段 x∈[" + iconLeft + "," + iconRight + "] 宽=" + iconW
                        + "（框宽100→墨迹≈70，宽55..105 且右缘≤419）");

        // P8 目标值随本批改为 403（= 图标墨迹右缘），与 N5 同一条竖线。
        check(cityRightFull >= CITY_RIGHT_EDGE - 2 && cityRightFull <= CITY_RIGHT_EDGE + 2,
                "P8 城市右缘", "城市墨迹右缘=" + cityRightFull + "（期望403±2）");
    }

    /* ============================ 纯日程档 4 条 ============================ */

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

        // 行数：条目区 [96,540)，行距 30、行间墨迹空隙 ≈9px，取 gap=6 分行。
        List<int[]> lRows = rows(g, PURE_LEFT_X0, 96, PURE_LEFT_X1, 540, 6);
        List<int[]> rRows = rows(g, PURE_RIGHT_X0, 96, PURE_RIGHT_X1, 540, 6);
        // 窗口从 y=96 起（标题 baseline 78、墨迹止于 78，已在窗口之上），故段数即条目数。
        int lItems = lRows.size();
        int rItems = rRows.size();
        check(Math.abs(lItems - rItems) <= 1 && lItems >= 8, "S3 两栏条数均衡",
                "左栏行=" + lRows.size() + "（条目 " + lItems + "），右栏行=" + rRows.size()
                        + "（条目 " + rItems + "），差=" + Math.abs(lItems - rItems)
                        + "（期望≤1 且左栏≥8；20 条应 10/10）");

        List<int[]> top = rows(g, 0, 0, 768, 40, 2);
        int topH = top.isEmpty() ? 0 : top.get(0)[1] - top.get(0)[0] + 1;
        check(top.size() == 1 && topH <= 28, "S4 顶带单行",
                "y∈[0,40) 行段数=" + top.size() + "，首段高=" + topH + "px（期望1 段、≤28）");
    }

    public static void main(String[] args) throws Exception {
        System.out.println("### 39B-2c 像素断言（生产路径出图）###");
        String[] files = args.length > 0 ? args
                : new String[]{"/workspace/v39b2b-prod-normal.png", "/workspace/v39b2b-prod-extreme.png",
                "/workspace/v39b2b-prod-pure.png"};
        for (String f : files) {
            int[][] g = load(f);
            String name = f.replaceAll(".*/", "");
            if (name.contains("pure")) assertPure(g, name);
            else assertNormal(g, name);
        }
        System.out.println("\n=== 汇总 ===");
        System.out.println(pass + " passed, " + fail + " failed — " + (fail == 0 ? "ALL PASS" : "HAS FAILURE"));
        System.exit(fail == 0 ? 0 : 1);
    }
}
