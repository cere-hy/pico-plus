/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：32批 v4 温度区三层结构——12h 气温曲线 + 降水概率柱的纯几何/取点规格。
 * 零 android 依赖，可宿主测。口径固定：
 *   - 曲线取 24h 接口 hourly 数组的连续 12 个整点；
 *   - 横轴只标 4 个绝对时刻（首/1:3/2:3/尾），不带「未来」二字；
 *   - 柱条灰阶只落 GRAY_SECOND(0x40) / GRAY_DIVIDER(0x80) 两档，0x00 留折线；
 *
 * .28 折线重绘（趋势条，非图表）：
 *   - 无网格/无 y 刻度/无面积填充/无图例，只留一条线 + 4 节点 + 4 数字；
 *   - 线用 12 点全采样，节点仅标索引 0/4/8/11；
 *   - y 范围对称扩展 max(8, range+4)（上下各留 2°），把 2° 波动压平，不成断崖；
 *   - 曲线与降水柱底部预留专用带，柱条只在带内生长，永不重叠；
 *   - maxPop==0/字段缺失 → 降水块整块隐藏，高度回填曲线区。
 *
 * .29 曲线光顺（只改连线采样，不动节点/标注/版式）：
 *   - 废止 Fritsch-Carlson 单调三次：极值归零导数造成出峰斜率突变、同值放大成水平平台；
 *   - 改 Catmull-Rom（张力 0.5）+ 逐段区间钳制：C1 连续、圆滑，但每段采样钳回两端点值域，
 *     绝不越过相邻两点造假峰谷；端点用单侧差分外推，防端点塌陷；
 *   - 每段采样 12 点（12 点 × 11 段 ≈ 132 段，取代 .28 的全局 40 段）；
 *   - 插值前对 12 原值做一次三点轻平滑（端点固定），把同值平台削成缓拱。
 */
package com.cere.readpico.wallpaper;

public final class HourlySpec {

    private HourlySpec() {}

    /** 曲线取点数量（连续 12 个整点）。 */
    public static final int SAMPLE_COUNT = 12;

    /** 横轴刻度索引（12 点里标 4 个绝对时刻：首 / 1:3 / 2:3 / 尾）。 */
    public static final int[] AXIS_INDEX = new int[]{0, 4, 8, 11};

    /** .28：节点索引与横轴刻度同一组（0/4/8/11）。12 点画线，4 点标节点。 */
    public static final int[] NODE_INDEX = new int[]{0, 4, 8, 11};

    /** .29：Catmull-Rom 每段采样点数（12 点 × 11 段 + 端点 = 133 点）。 */
    public static final int SAMPLES_PER_SEGMENT = 12;

    /** .29：Catmull-Rom 张力（标准型 0.5，保证 C1 连续）。 */
    public static final float CR_TENSION = 0.5f;

    /** .28：y 对称扩展下界与余量——span = max(8, range+4)，上下各留 2°。 */
    public static final float Y_SPAN_MIN = 8f;
    public static final float Y_SPAN_PAD = 4f;

    /** 降水概率柱条灰阶分档阈值：pop>=40 → 0x40（深），否则 0x80（浅）。 */
    public static final int POP_DARK_THRESHOLD = 40;

    /**
     * 从和风 fxTime（形如 "2026-11-24T06:00+08:00"）提取两位的小时 "06"。
     * 容错：找 'T' 后两字符，非数字或长度不足返回 ""（轴标签留空不画）。
     */
    public static String hourOf(String fxTime) {
        if (fxTime == null) return "";
        int t = fxTime.indexOf('T');
        if (t < 0 || t + 3 > fxTime.length()) return "";
        char a = fxTime.charAt(t + 1), b = fxTime.charAt(t + 2);
        if (a < '0' || a > '9' || b < '0' || b > '9') return "";
        return "" + a + b;
    }

    /**
     * 取 4 个绝对时刻标签。times 长度不足或索引越界时该位返回 ""（渲染层跳过）。
     * 返回数组长度恒为 AXIS_INDEX.length。
     */
    public static String[] axisLabels(String[] times) {
        String[] out = new String[AXIS_INDEX.length];
        for (int i = 0; i < AXIS_INDEX.length; i++) {
            int idx = AXIS_INDEX[i];
            out[i] = (times != null && idx < times.length) ? hourOf(times[idx]) : "";
        }
        return out;
    }

    /** 柱条灰阶：只落 0x40 / 0x80 两档（0x00 留给折线，0xFF 是底色）。 */
    public static int precipGray(int pop) {
        return pop >= POP_DARK_THRESHOLD ? V3LayoutSpec.GRAY_SECOND : V3LayoutSpec.GRAY_DIVIDER;
    }

    /** 柱高像素：pop∈[0,100] 线性映射到 [0,maxH]，越界钳位。 */
    public static float barHeight(int pop, float maxH) {
        int p = pop;
        if (p < 0) p = 0;
        if (p > 100) p = 100;
        return Math.max(0f, maxH) * p / 100f;
    }

    /**
     * .28：最小可见柱高——pop>0 但映射高度 <minH 时抬到 minH（防弱降水看不见）；
     * pop<=0 恒 0（空城计由整块隐藏规则处理，这里不造伪柱）。
     */
    public static float visibleBarHeight(int pop, float maxH, float minH) {
        int p = pop;
        if (p <= 0) return 0f;
        float h = barHeight(p, maxH);
        return h < Math.max(0f, minH) ? Math.max(0f, minH) : h;
    }

    /** .28：12 点最高降水概率（pops 缺失/不足按 0 处理）。供整块隐藏与峰值标注。 */
    public static int maxPop(int[] pops) {
        if (pops == null || pops.length == 0) return 0;
        int m = 0;
        for (int v : pops) if (v > m) m = v;
        return m;
    }

    /**
     * .28：降水块整块隐藏判定。maxPop==0（含全 null/字段缺失降级为 0）→ 整块不画，
     * 标题与柱区一起撤掉，高度回填曲线区。禁止只留标题不画柱的「空城计」。
     */
    public static boolean shouldHidePrecip(int[] pops) {
        return maxPop(pops) <= 0;
    }

    /** .28：降水标题文本；隐藏时返回 null。maxPop>0 时标峰值「降水概率 · 峰值 40%」。 */
    public static String precipTitle(int maxPop) {
        if (maxPop <= 0) return null;
        return "降水概率 · 峰值 " + maxPop + "%";
    }

    /** .28：y 范围对称扩展宽度 = max(8, range+4)。上下各留 2°，压平自然波动。 */
    public static float ySpan(int min, int max) {
        float span = (float) (max - min) + Y_SPAN_PAD;
        return span < Y_SPAN_MIN ? Y_SPAN_MIN : span;
    }

    /**
     * 折线单点 y：temp 在对称扩展区间 [center-span/2, center+span/2] 内线性映射到
     * [bottom, top]（高温在上）。span=max(8,range+4) 防 2° 波动画成断崖；全同时落中点。
     */
    public static float curveY(int temp, int min, int max, float top, float bottom) {
        return curveY((float) temp, min, max, top, bottom);
    }

    /**
     * .30：唯一的 y 映射实现（float 温度版）——折线采样、节点、标注三者都调它，
     * 杜绝「节点画在 temps[i]、曲线画在 s[i]」两套口径造成的贴线偏离。
     * int 版 curveY(int,...) 委托到本方法，口径完全一致。
     */
    public static float curveY(float temp, int min, int max, float top, float bottom) {
        float span = ySpan(min, max);
        float center = ((float) min + (float) max) / 2f;
        float lo = center - span / 2f, hi = center + span / 2f;
        if (hi <= lo) return (top + bottom) / 2f;
        float t = (temp - lo) / (hi - lo);
        if (t < 0f) t = 0f;
        if (t > 1f) t = 1f;
        return bottom - t * (bottom - top);
    }

    /** 12 点的横向等分 x 坐标：第 i 点 x = left + i*(right-left)/(N-1)。 */
    public static float[] curveXs(float left, float right) {
        float[] xs = new float[SAMPLE_COUNT];
        float span = right - left;
        for (int i = 0; i < SAMPLE_COUNT; i++) {
            xs[i] = left + span * i / (SAMPLE_COUNT - 1);
        }
        return xs;
    }

    /**
     * .29 三点轻平滑：s0=p0, s[N-1]=p[N-1]，内部 s[i]=(p[i-1]+2p[i]+p[i+1])/4。
     * 端点固定——避免首末点被拉偏与节点标注错位。作用是把相邻同值平台削成缓拱，
     * 代价是峰谷略钝（墨水屏需要的观感）。纯逻辑，可宿主断言。
     */
    public static float[] smooth3(int[] p) {
        int n = p == null ? 0 : p.length;
        if (n == 0) return new float[0];
        float[] s = new float[n];
        s[0] = p[0];
        if (n == 1) return s;
        s[n - 1] = p[n - 1];
        for (int i = 1; i < n - 1; i++) {
            s[i] = ((float) p[i - 1] + 2f * p[i] + p[i + 1]) / 4f;
        }
        return s;
    }

    /**
     * .29 裸 Catmull-Rom 单段求值（张力 0.5，C1 连续），**不含钳制**。
     * 仅供宿主断言「裸算法确会过冲」以证明钳制测试不是自证；生产禁用裸值。
     * 公式：P(t)=0.5·[2p1 + (p2-p0)t + (2p0-5p1+4p2-p3)t² + (3p1-p0-3p2+p3)t³]
     */
    public static float catmullRomPoint(float p0, float p1, float p2, float p3, float t) {
        if (t < 0f) t = 0f;
        if (t > 1f) t = 1f;
        float t2 = t * t, t3 = t2 * t;
        return 0.5f * (2f * p1
                + (p2 - p0) * t
                + (2f * p0 - 5f * p1 + 4f * p2 - p3) * t2
                + (3f * p1 - p0 - 3f * p2 + p3) * t3);
    }

    /** .29：把 y 钳进 [a,b]（a>b 时交换）。逐段区间钳制的最小单元。 */
    public static float clampToSegment(float y, float a, float b) {
        float lo = a < b ? a : b, hi = a < b ? b : a;
        if (y < lo) return lo;
        if (y > hi) return hi;
        return y;
    }

    /**
     * .29 Catmull-Rom + 逐段区间钳制：把 n 个采样值在每段均匀取 perSeg 个点，
     * 每点钳回**该段两端点**的值域 [min(p[i],p[i+1]), max(p[i],p[i+1])]——
     * 保留圆滑、绝不越过相邻两点造假峰谷。端点用单侧差分外推（首 2p0-p1 / 末 2p[n-1]-p[n-2]）
     * 防端点塌陷。
     *
     * 输出长度 (n-1)*perSeg + 1：第 j 点（j < (n-1)*perSeg）属段 seg=j/perSeg，
     * 末点为 ys[n-1]。宿主可独立遍历 j、用原始 ys[seg]/ys[seg+1] 验证每点在段值域内
     * （判据不依赖本方法输出，非自证）。
     */
    public static float[] catmullRomSamples(float[] ys, int perSeg) {
        int n = ys == null ? 0 : ys.length;
        if (n < 2 || perSeg < 1) return new float[0];
        int total = (n - 1) * perSeg + 1;
        float[] out = new float[total];
        for (int i = 0; i < n - 1; i++) {
            // 端点单侧差分外推：p0 / p3
            float p0 = i == 0 ? 2f * ys[0] - ys[1] : ys[i - 1];
            float p1 = ys[i];
            float p2 = ys[i + 1];
            float p3 = i == n - 2 ? 2f * ys[n - 1] - ys[n - 2] : ys[i + 2];
            float lo = p1 < p2 ? p1 : p2;
            float hi = p1 < p2 ? p2 : p1;
            for (int k = 0; k < perSeg; k++) {
                float t = (float) k / perSeg;
                float raw = catmullRomPoint(p0, p1, p2, p3, t);
                out[i * perSeg + k] = clampToSegment(raw, lo, hi);
            }
        }
        out[total - 1] = ys[n - 1]; // 末端点（裸 P(1)=p2=ys[n-1]，钳制亦同）
        return out;
    }

    /* ---- .30 标注避让：按该点局部走势决定标签偏移方向 ---- */
    /** 标签方位：-1=放左侧（上行段）、+1=放右侧（下行段）、0=放上方（极值/端点）。 */
    public static final int LABEL_LEFT = -1;
    public static final int LABEL_RIGHT = 1;
    public static final int LABEL_ABOVE = 0;

    /**
     * .30 判定节点 idx 的标签方位。用平滑值 sm 的局部走势：
     *  - 局部极值（比左右邻都高或都低）→ 放上方（LABEL_ABOVE）；
     *  - 否则右侧比本点低（降温/下行）→ 放右侧（LABEL_RIGHT）；
     *  - 右侧比本点高（升温/上行）→ 放左侧（LABEL_LEFT）；
     *  - 端点用单侧差分，等值按上方处理（无走势不偏向任何一侧）。
     * 纯逻辑，宿主可对已知序列断言方向。
     */
    public static int labelSide(float[] sm, int idx) {
        int n = sm == null ? 0 : sm.length;
        if (n == 0 || idx < 0 || idx >= n) return LABEL_ABOVE;
        float cur = sm[idx];
        float left = idx > 0 ? sm[idx - 1] : cur;
        float right = idx < n - 1 ? sm[idx + 1] : cur;
        // 局部极值：两侧同向（都<=本点 或 都>=本点），且至少一侧严格不等
        boolean peak = cur >= left && cur >= right && (cur > left || cur > right);
        boolean valley = cur <= left && cur <= right && (cur < left || cur < right);
        if (peak || valley) return LABEL_ABOVE;
        // 非极值：按右侧走势（端点退化为单侧差分）
        float slope = right - cur;
        if (slope == 0f && idx > 0) slope = cur - left; // 右侧平缓看左侧
        if (slope < 0f) return LABEL_RIGHT;   // 降温/下行 → 右侧
        if (slope > 0f) return LABEL_LEFT;    // 升温/上行 → 左侧
        return LABEL_ABOVE;                    // 全平（含单点/等值）→ 上方
    }

    /**
     * .30 标签锚点 x：给定节点屏幕 x、标签文字宽、偏移距离 gap、方位 side，
     * 返回 drawText 的 x（配合调用方设 CENTER/LEFT/RIGHT 对齐）：
     *   上方→节点正上方（CENTER，x=nx）；右侧→x=nx+gap（LEFT 对齐，文字向右展开）；
     *   左侧→x=nx-gap（RIGHT 对齐，文字向左展开）。
     */
    public static float labelAnchorX(float nx, float textW, float gap, int side) {
        if (side == LABEL_RIGHT) return nx + gap;              // 文字左缘在 nx+gap，向右
        if (side == LABEL_LEFT) return nx - gap;               // 文字右缘在 nx-gap，向左
        return nx;                                             // 上方：居中
    }

    /**
     * .30 标签包围盒（left,top,right,bottom）。anchorX 为 drawText 锚点，align 决定
     * 文字相对锚点展开方向；anchorY 为 baseline，ascent 在上、descent 在下。
     */
    public static float[] labelBox(float anchorX, float anchorY, float textW,
                                   float ascent, float descent, int side) {
        float left, right;
        float asc = ascent < 0f ? ascent : -ascent; // 统一为负（向上）
        float desc = descent < 0f ? -descent : descent;
        if (side == LABEL_RIGHT) { left = anchorX; right = anchorX + textW; }
        else if (side == LABEL_LEFT) { left = anchorX - textW; right = anchorX; }
        else { left = anchorX - textW / 2f; right = anchorX + textW / 2f; }
        return new float[]{left, anchorY + asc, right, anchorY + desc};
    }

    /**
     * .30 判定点 (px,py) 是否落在包围盒内（含边界）。供宿主逐点断言
     * 「标签盒与相邻两段折线采样点无交叠」——逐点调用本方法，非定义式自证。
     */
    public static boolean pointInBox(float px, float py, float[] box) {
        return box != null && box.length == 4
                && px >= box[0] && px <= box[2]
                && py >= box[1] && py <= box[3];
    }
}
