/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：32批 代码令六 D 组——极简 v3 版面规格常量（零 android 依赖，可宿主测）。
 * 全部版面数值常量化：分区占比、灰阶四档、字号、边距、图标占比、字距、角标上限。
 * 以短边 S 为基准，分辨率无关；改常量重出图不动结构。
 *
 * 版面（占比和）：.27 v4 顶带 12% / 温度区 46% / 待办区 30% / 底带 8%。
 *   （v3 旧值 20/44/26/10：温度区拿 44% 却只堆左上角、待办区遇空列表全空 → 白纸写两笔。）
 *   温度区改三层结构：高低温主数字 / 12h 气温曲线 / 降水概率柱，三样填满。
 * 安全边距：左右 7% S、上下 6% S；单一左基线，仅图标与角标右对齐。
 * 灰阶四档：主文字/温度/曲线 0x00；次要/降水柱深档 0x40；分隔线/角标/降水柱浅档 0x80；底色 0xFF。
 */
package com.cere.readpico.wallpaper;

public final class V3LayoutSpec {

    private V3LayoutSpec() {}

    /* ---- 分区占比 ----
     * .27 v4：20/44/26/10 重切为 12/46/30/8（合计 0.96，余 4% 底部留白）。
     * .28：把那 4% 余量补进温度区（46→50），消除底部空白与角标「悬得过高」，
     *      合计 12/50/30/8 = 1.00。温度区多出的 4% 全给曲线（降水隐藏时回填）。
     */
    public static final float TOP_RATIO = 0.12f;
    public static final float TEMP_RATIO = 0.50f;
    public static final float TODO_RATIO = 0.30f;
    public static final float BOTTOM_RATIO = 0.08f;

    /* ---- .31 纯日程档比例（天气失败且日程非空）：天气区压到 12%，待办扩到 68% ----
     * 正常档 12/50/30/8；纯日程档 12/12/68/8。两套各自求和 = 1.00（.27 0.96 教训）。
     * 【令四表格数值更正】原表写 12/12/74/8（sum 1.06）系笔误：正常档天气 50→12（-38）、
     * 待办 30→68（+38）才是等量置换守恒；74 误写为 68+6。需求侧裁定方案 2 = 12/12/68/8，
     * 顶带 12%、底带 8% 完全不动（保 .30 已验「含日期/城市」，零字体改动）。
     */
    public static final float PURE_TOP_RATIO = 0.12f;
    public static final float PURE_TEMP_RATIO = 0.12f;
    public static final float PURE_TODO_RATIO = 0.68f;
    public static final float PURE_BOTTOM_RATIO = 0.08f;

    /* 整数千分比（万分位）精确常量：求和/守恒断言用整数比对，规避 float 的 0.96/1.06 类回归。 */
    public static final int NORMAL_TOP_MILLE = 1200, NORMAL_TEMP_MILLE = 5000,
            NORMAL_TODO_MILLE = 3000, NORMAL_BOTTOM_MILLE = 800;       // 12/50/30/8
    public static final int PURE_TOP_MILLE = 1200, PURE_TEMP_MILLE = 1200,
            PURE_TODO_MILLE = 6800, PURE_BOTTOM_MILLE = 800;           // 12/12/68/8

    /** .31：按数据形态取分区比例，返回 {top, temp, todo, bottom}；两套求和均=1.00。 */
    public static float[] ratios(boolean pureSchedule) {
        if (pureSchedule) {
            return new float[]{PURE_TOP_RATIO, PURE_TEMP_RATIO, PURE_TODO_RATIO, PURE_BOTTOM_RATIO};
        }
        return new float[]{TOP_RATIO, TEMP_RATIO, TODO_RATIO, BOTTOM_RATIO};
    }

    /** .31：整数万分比求和判据（两套各自须=10000）。 */
    public static int milleSum(boolean pureSchedule) {
        return pureSchedule
                ? PURE_TOP_MILLE + PURE_TEMP_MILLE + PURE_TODO_MILLE + PURE_BOTTOM_MILLE
                : NORMAL_TOP_MILLE + NORMAL_TEMP_MILLE + NORMAL_TODO_MILLE + NORMAL_BOTTOM_MILLE;
    }

    /** .31：等量置换守恒判据：待办增量 == 天气减量（+38 == +38，单位为百分点）。 */
    public static boolean exchangeConserved() {
        return (PURE_TODO_MILLE - NORMAL_TODO_MILLE)
                == (NORMAL_TEMP_MILLE - PURE_TEMP_MILLE);
    }

    /** .31：纯日程档判据——无高低温（天气失败）且日程非空。 */
    public static boolean isPureSchedule(boolean hasHiLo, boolean hasTodos) {
        return !hasHiLo && hasTodos;
    }

    /* ---- 安全边距（短边 S 的比例）---- */
    public static final float MARGIN_X = 0.07f;
    public static final float MARGIN_Y = 0.06f;

    /* ---- 字号（短边 S 的比例）---- */
    public static final float TOP_SIZE = 0.040f;       // 顶带日期/星期/城市
    public static final float TEMP_NUM_SIZE = 0.160f;  // 温度主数字
    public static final float TEMP_SUB_SIZE = 0.032f;  // 次行 天气名·体感
    public static final float TODO_SIZE = 0.034f;      // 待办
    public static final float BRAND_SIZE_MAX = 0.026f; // 角标字号上限
    public static final float BRAND_TRACKING_EM = 0.15f;// 角标字距 +0.15em

    /* ---- .27 v4 温度区三层内部结构（占温度区高度 tempH 的比例）---- */
    public static final float MAIN_NUM_RATIO = 0.34f;  // 高低温主数字层高占比
    public static final float CURVE_RATIO = 0.42f;     // 12h 气温曲线层高占比
    public static final float BAR_RATIO = 0.16f;       // 降水概率柱层高占比
    public static final float HI_SIZE_RATIO = 1.00f;   // 高温字号 = TEMP_NUM_SIZE × 1.00（大字）
    public static final float LO_SIZE_RATIO = 0.62f;   // 低温字号 = TEMP_NUM_SIZE × 0.62（降一档）
    public static final float AXIS_LABEL_RATIO = 0.55f;// 轴时刻字号 = TEMP_SUB_SIZE × 0.55
    public static final float NODE_RADIUS_RATIO = 0.018f; // 折线节点半径 = 短边 S × 比例
    public static final float STROKE_RATIO = 0.005f;   // 折线描边宽 = 短边 S × 比例（1px 起）

    /* ---- .28 趋势条重绘常量（去图表化，只留一条线+4 节点+4 数字）---- */
    public static final float CURVE_LINE_RATIO = 0.003f; // 线宽 = max(2px, 0.003×S)
    public static final float CURVE_LINE_MIN_PX = 2f;    // 线宽下限 2px
    public static final float NODE_R_PX = 5f;            // 16 灰阶空心圆半径 5px
    public static final float NODE_STROKE_PX = 1.5f;     // 空心圆描边 1.5px
    public static final int NODE_SQUARE_PX = 3;          // 1-bit 实心方块 3×3
    public static final float NODE_TEMP_RATIO = 0.022f;  // 4 节点温度字号 = 2.2%×S
    public static final float NODE_TEMP_GAP_PX = 6f;     // 温度标注在节点上方 6px（极值位）
    public static final float LABEL_OFFSET_EM = 0.5f;    // .30 侧向避让偏移 = 0.5×标注字号
    public static final float BAR_BAND_RATIO = 0.18f;    // 柱带占曲线区高度 18%（专用带，曲线不下探）
    public static final float BAR_WIDTH_RATIO = 0.5f;    // 柱宽 = 0.5×步距
    public static final float BAR_MIN_H_PX = 2f;         // 柱最小可见高 2px

    /* ---- 图标 / 分隔线 ---- */
    public static final float ICON_TEMP_RATIO = 0.45f; // 图标占温度区高度比（旧 v3 用；v4 主数字占左，图标缩到右上）
    public static final float ICON_V4_RATIO = 0.22f;   // .27 v4：图标占温度区高度比（缩小让位三层结构）
    public static final int DIVIDER_PX = 1;            // 分隔线 1px 实线

    /* ---- 灰阶四档（严格不越档）---- */
    public static final int GRAY_PRIMARY = 0x00;   // 主文字/温度/图标
    public static final int GRAY_SECOND = 0x40;    // 次要信息
    public static final int GRAY_DIVIDER = 0x80;   // 分隔线/角标
    public static final int GRAY_BG = 0xFF;        // 底色

    /** 待办显示条数旧硬上限（.31 及之前）。.31a 起不再用于行数决策，保留仅供历史对照。 */
    public static final int TODO_MAX = 3;

    /* ---- .31a 待办区自适应行数（修正 .31 已交付件缺陷）----
     * 缺陷：行数写死 TODO_MAX=3，todos=4 时出 3+1，区块下方余 ~40% 高度闲置；
     *       与可用高度无关，4 条恰好卡在边界样本上逃过验收（O-18）。
     * 修正：由可用高度反推 fit=floor(avail/rowH)，visible 随 count/fit 自适应，
     *       cap 封顶防超长，末行留「其余 N 项」兜底。全整数像素，宿主可精确断言。
     */
    /** visible 硬封顶：防 40 条短事件把区块拉伸越过底带。 */
    public static final int TODO_VISIBLE_CAP = 8;
    /** 行距系数（实测常量）：rowH = 字号 × 1.35，非按区块高度百分比推算。 */
    public static final float TODO_LINE_SPACING = 1.35f;
    /** 待办区下 padding / 安全余量（整数像素）。 */
    public static final int TODO_BOTTOM_PAD_PX = 4;
    public static final int TODO_SAFETY_PX = 4;

    /** .31a：可用高度反推可容纳行数 fit = floor(avail/rowH)；avail 或 rowH 非正 → 0。 */
    public static int todoFit(int availPx, int rowHPx) {
        if (availPx <= 0 || rowHPx <= 0) return 0;
        return availPx / rowHPx;
    }

    /**
     * .31a（回改显式化）：显示/汇总条数。恒有 visible+overflow==count。
     *   count<=fit → visible=min(count,cap), overflow=0（空间够全显，但仍受 cap 保护）；
     *   count>fit  → visible=min(cap,fit-1)（联合约束：先为汇总行留一行，再封顶），overflow=count-visible。
     * 联合约束 min(cap,fit-1) 一次覆盖三个方向：cap<fit 时封顶生效；cap>fit 时 cap 自动失效；
     * fit==cap 时 visible=fit-1、汇总行占第 fit 行，末行不越区块底。返回 {visible, overflow}。
     */
    public static int[] todoVisibleOverflow(int count, int fit, int cap) {
        if (count <= 0) return new int[]{0, 0};
        int visible;
        if (count <= fit) {
            visible = Math.min(count, cap);
        } else {
            // 回改：联合约束写成一行——count>fit 时 visible = min(cap, fit-1)。
            // 旧写法先算 fit-1 再 cap，读数等价但「两条规则并列」易被误读为 cap 未减 1；
            // 此处显式取小，把「先留汇总行、再封顶、cap>fit 时失效」钉在一处，杜绝误读空档。
            visible = Math.min(cap, fit - 1);
        }
        if (visible < 0) visible = 0;
        return new int[]{visible, count - visible};
    }

    /**
     * 000-39A-2 第4项：汇总行触发判定（把 drawTodos 内联公式提取为可断言的纯函数，逐字等价）。
     *   more = overflow + max(0, dayMore)；more>0 才画汇总行。
     * dayMore = 今日/明日超出上限的提示条数（今日优先取今日，否则取明日）。
     * max(0,·) 守卫是重点：dayMore 为负（无提示/字段缺失）时不得贡献汇总。
     * @return 汇总行显示的条数（=overflow + max(0,dayMore)）
     */
    public static int todosSummaryMore(int overflow, int dayMore) {
        return overflow + Math.max(0, dayMore);
    }

    /** 是否画汇总行：todosSummaryMore(overflow, dayMore) > 0。 */
    public static boolean shouldDrawSummary(int overflow, int dayMore) {
        return todosSummaryMore(overflow, dayMore) > 0;
    }

    /**
     * .31a：完整布局（整数像素），返回 {fit, visible, overflow, titleBaselineY, lastBaselineY, rows}。
     * avail = max(0, zoneH - titleH - topPad - bottomPad - safety)；
     * 行向下生长：titleBaselineY = topPad + titleH（与 count 无关 → 标题不动）；
     * lastBaselineY = titleBaselineY + rows*rowH，rows = visible + (overflow>0?1:0)。
     * 因 fit*rowH<=avail，恒有 lastBaselineY<=zoneH-bottomPad-safety<=zoneH-bottomPad（不越界）。
     */
    public static int[] todoLayout(int zoneH, int titleH, int topPad, int bottomPad,
                                   int safety, int rowH, int count, int cap) {
        int avail = Math.max(0, zoneH - titleH - topPad - bottomPad - safety);
        int fit = todoFit(avail, rowH);
        int[] vo = todoVisibleOverflow(count, fit, cap);
        int visible = vo[0], overflow = vo[1];
        int rows = visible + (overflow > 0 ? 1 : 0);
        int titleBaselineY = topPad + titleH;
        int lastBaselineY = titleBaselineY + rows * rowH;
        return new int[]{fit, visible, overflow, titleBaselineY, lastBaselineY, rows};
    }

    /** 品牌角标文本。 */
    public static final String BRAND = "cere-hy";

    /**
     * .26 文案改口：三段式日程标题（判定顺序固定，不留白页）。仅 UI 文案由「待办」改「日程」，
     * 内部命名（todos/todoTitle）保留不动。旧两参签名已删除——令编译器兜出漏改调用点。
     * 今日有 → 今日日程；今日空、明日有 →「明日 M-D 周X」；均无 → 暂无日程。
     * tomorrowLabel 形如「11-24 周二」，为空时退回「明日日程」。
     */
    public static String todoTitle(int todayCount, int tomorrowCount, String tomorrowLabel) {
        if (todayCount > 0) return "今日日程";
        if (tomorrowCount > 0) {
            return (tomorrowLabel == null || tomorrowLabel.isEmpty())
                    ? "明日日程" : "明日 " + tomorrowLabel;
        }
        return "暂无日程";
    }

    /** 选择待办列表：今日优先，今日空则取明日；都空返回空数组。 */
    public static String[] pickTodos(String[] today, String[] tomorrow) {
        if (today != null && today.length > 0) return today;
        if (tomorrow != null && tomorrow.length > 0) return tomorrow;
        return new String[0];
    }

    /**
     * 灰阶四档映射（非等距，分段阈值）。输入 0..255 → 恰好 0x00/0x40/0x80/0xFF 之一。
     * 阈值：v<0x20→00；v<0x60→40；v<0xC0→80；else→FF。
     */
    public static int to4Levels(int v) {
        if (v < 0) v = 0;
        if (v > 255) v = 255;
        if (v < 0x20) return GRAY_PRIMARY;
        if (v < 0x60) return GRAY_SECOND;
        if (v < 0xC0) return GRAY_DIVIDER;
        return GRAY_BG;
    }

    /** 校验值是否落在四档之内（宿主断言用）。 */
    public static boolean isGrayLevel(int v) {
        return v == GRAY_PRIMARY || v == GRAY_SECOND || v == GRAY_DIVIDER || v == GRAY_BG;
    }

    /** 角标字号（像素）：按短边 S 计算，且不超过上限比例对应的像素。 */
    public static float brandSize(float shortSide) {
        return shortSide * BRAND_SIZE_MAX;
    }

    /* ---- .22 宽高转置修正（真机 26374 日志）----
     * 固件 0x18 CAPS 上报的是横屏逻辑帧 epd_width()×epd_height() = 1216×684，
     * 而面板物理帧是竖屏 684×1216，P9 预览也按 684 宽出图。APK 直接用上报值
     * 渲染会得到 1216×684 横图 → 684 宽面板拿到横图缩放/裁切后成白纸。
     * 归一化规则：壁纸恒按竖屏出图 = 短边作宽、长边作高（幂等，横/竖两种上报都归到 684×1216）。
     */
    /** 竖屏归一化尺寸：返回 {宽=短边, 高=长边}；非法值兜底 684×1216。 */
    public static int[] portraitExtent(int w, int h) {
        if (w <= 0 || h <= 0) return new int[]{684, 1216};
        int shortSide = Math.min(w, h);
        int longSide = Math.max(w, h);
        return new int[]{shortSide, longSide};
    }

    /** 上报值是否为横屏（宽>高），用于 D2 RES 日志标注 transposed。 */
    public static boolean isTransposed(int w, int h) { return w > h; }

    /* ---- .24 次行叠加：gap 定标量（不再用隐式字号比例）----
     * .23 只做到两段起点分离，但 gap 传的是 subSize*0.18（≈3.9px），真机仍压字。
     * .24 把 gap 定为「次行字号 × 标量」的显式常量，标量 0.8，一眼可核、可测。
     */
    public static final float SUBLINE_GAP_EM = 0.8f; // gap = 次行字号 × 0.8（明确标量）

    /**
     * .23 次行叠加修复：两段串接的段二起点 x = 段一起点 + 段一实际推进宽度 + 段间距。
     * 纯函数以便宿主断言：段二必在段一右缘之外，杜绝叠加。
     */
    public static float concatX(float startX, float seg1Width, float gap) {
        return startX + Math.max(0f, seg1Width) + Math.max(0f, gap);
    }

    /**
     * .24：段一（天气名）实际推进宽度 = measureText 测量宽 + 字距扩展。
     * 字距扩展 = trackingEm × textSize × (字数 - 1)，与 Canvas 逐字绘制口径一致。
     * 次行当前 trackingEm=0（源码从未 setLetterSpacing），故扩展项为 0；
     * 但把公式显式化，将来若给次行加字距，测量与绘制同步，不再漏算。
     */
    public static float seg1Advance(float measuredWidth, int charCount,
                                    float textSize, float trackingEm) {
        float extra = charCount > 1 ? trackingEm * textSize * (charCount - 1) : 0f;
        return Math.max(0f, measuredWidth) + Math.max(0f, extra);
    }

    /** .24：次行 gap 像素 = 次行字号 × SUBLINE_GAP_EM。 */
    public static float sublineGap(float subSize) {
        return Math.max(0f, subSize) * SUBLINE_GAP_EM;
    }

    /* ---- .28 O-10：日程文本截断的最大宽度判据（纯函数，宿主可断言）---- */
    /** 文本可用最大宽度 = width - 2×padX（左右各留 padX）。 */
    public static float todoTextMaxW(int width, float padX) {
        return width - 2f * Math.max(0f, padX);
    }

    /** 文本右缘 = 起点 x + 实际绘制宽度。 */
    public static float textRightEdge(float startX, float drawnW) {
        return startX + Math.max(0f, drawnW);
    }

    /**
     * O-10 判据：文本右缘 ≤ width - padX。fit() 把绘制宽钳到 todoTextMaxW
     * （=width-2padX），起点 padX，故右缘 = width-padX，恰不越界。
     */
    public static boolean withinRightPad(float rightEdge, int width, float padX) {
        return rightEdge <= width - Math.max(0f, padX) + 0.001f;
    }

    /* ---- 次行纵向基线（.26 引入，.27 固定语义并改 max 公式）----
     * 旧实现按 zoneH*0.72 自算次行 y，与主数字下缘相嵌（真机「阴 14°/5°」压进 13°）。
     *
     * 【语义钉死】sublineTop 返回的是「次行顶部 top 坐标」，不是 baseline。
     *   drawTemp 里 baseline = top - fm2.ascent（Canvas.drawText 的 y 参数是 baseline）。
     *   回执口径：sublineTop 返回 top，drawTemp 传参 = top - fm2.ascent。
     *
     * 【间距公式 .27】gap = max(0.08×主字号, 0.4×次行字号)。
     *   双因子取大：主数字很大时按主字号比例撑开；v4 主数字改双数字布局高度会变，
     *   此时次行字号因子兜底，避免「系数碰巧够大」在版式改动后失效。
     */
    public static final float SUBLINE_TOP_MAIN_EM = 0.08f; // gap 主字号因子
    public static final float SUBLINE_TOP_SUB_EM = 0.40f;  // gap 次行字号因子

    /**
     * .27：次行顶部 y = 主数字墨迹底 + max(0.08×主字号, 0.4×次行字号)。
     * 纯函数，返回 top（非 baseline）；宿主断言 gap 下界为正。
     */
    public static float sublineTop(float mainBottom, float mainSize, float subSize) {
        float gap = Math.max(Math.max(0f, mainSize) * SUBLINE_TOP_MAIN_EM,
                Math.max(0f, subSize) * SUBLINE_TOP_SUB_EM);
        return Math.max(0f, mainBottom) + gap;
    }

    /** 旧两参委托兼容（次行字号按 0，仅走主字号因子）。 */
    public static float sublineTop(float mainBottom, float mainSize) {
        return sublineTop(mainBottom, mainSize, 0f);
    }

    /* ============================================================================
     * 000-39B-2：768×552 横版版面（EEGO 专用；pico 竖版路径零改）
     * ---------------- 以下全部为新增常量/方法，上面任何既有常量与方法一行未动 ----------------
     * 设计依据：阶段零设计稿 + 阶段一代码令 §一（两项收口拍板）。
     *  - 55/45 左右分栏：左 381px / 右 311px；右栏文本区 279px（内边距 16）。
     *  - 左栏纵向五分区（可用高 486 = 552-2×33）：66/180/210/30，另余角标带。
     *  - 整数万分比 sum==10000，且 ×486 还原到像素误差 ≤1px。
     *  - 字号用绝对值（横向约束下不能按短边比例搬）：高温 104（-12°降 88）/低温 64/
     *    日程 22/轴标 16px；中文硬线 20px。
     * ========================================================================== */

    /** 横版尺寸（唯一入口判据）：仅 w==768 && h==552 走横版；其余（含 684×1216）走竖版原路径。 */
    public static final int LAND_W = 768, LAND_H = 552;
    public static boolean isLandscapeSize(int w, int h) { return w == LAND_W && h == LAND_H; }

    /** 横版安全边距（整数像素）：padX=38、padY=33；内容宽 692、左栏可用高 486。 */
    public static final int LAND_PAD_X = 38, LAND_PAD_Y = 33;
    public static final int LAND_CONTENT_W = 692;   // 768-2×38
    public static final int LAND_LEFT_W = 381;      // 692×0.55
    public static final int LAND_RIGHT_W = 311;     // 692×0.45
    public static final int LAND_USABLE_H = 486;    // 552-2×33
    public static final int LAND_TEXT_PAD = 16;     // 右栏内边距
    public static final int LAND_TEXT_W = 279;      // 311-2×16

    /** 横版左栏纵向四分区像素与整数万分比（合计 486 / 10000）。
     *  39B-2d：曲线区 240→270、取消 30px 空带（LAND_TICK_PX=0）；轴标贴曲线区底 519。
     *  39B-2c：温度块 180→150、曲线区 210→240（温度内容止于 y≈198，块内 45px 双内边距叠加）。 */
    public static final int LAND_DATE_PX = 66, LAND_TEMP_PX = 150,
            LAND_CURVE_PX = 270, LAND_TICK_PX = 0;
    public static final int LAND_DATE_MILLE = 1358, LAND_TEMP_MILLE = 3086,
            LAND_CURVE_MILLE = 5556, LAND_TICK_MILLE = 0;

    /** 横版右栏三分区（标题/条目/汇总，可用高 486）：标题 43、条目 343、汇总余量。 */
    public static final int LAND_SCHED_TITLE_PX = 43, LAND_SCHED_ITEMS_PX = 343;

    /** 横版字号（绝对值 px，非短边比例）。 */
    public static final float LAND_TEMP_HI_PX = 104f;   // 高温 3 字
    public static final float LAND_TEMP_HI4_PX = 88f;   // 高温 4 字（-12°）动态降档
    public static final float LAND_TEMP_LO_PX = 64f;    // 低温
    public static final float LAND_TODO_PX = 22f;       // 日程正文（≥20px 中文硬线）
    public static final float LAND_AXIS_PX = 16f;       // 轴标/时间刻度（数字）
    public static final float LAND_NODE_LABEL_PX = 16f; // 曲线节点温度标注（数字）
    public static final float LAND_TOP_PX = 24f;        // 日期/城市
    public static final float LAND_BRAND_PX = 16f;      // 角标

    /** 横版行程行数封顶：正常 10、纯日程 14（名义，实出受 min(cap,fit-1) 约束）。 */
    public static final int LAND_CAP_NORMAL = 10, LAND_CAP_PURE = 14;

    /* ---- 39B-2a 横版绘制归位常量（所有坐标从 LAND_* 派生，禁止画布高度反推）---- */
    /** 「阴」与温度大字墨迹底的固定间距（令 §二.4：固定常量 12px）。 */
    public static final float LAND_TEMP_YIN_GAP_PX = 12f;
    /** 温度块内 baseline 设计锚点（相对块顶，Noto CJK 实测）：
     *  39B-2c 块高 180→150 后重算（Measure39B2c 像素实测）：
     *  大字墨迹高 81、阴 20、gap 12 → 内容 113，上留白 (150-113)/2=18；
     *  大字 baseline=18+80=98（墨迹 117..198），阴 baseline=18+81+12+18=129（墨迹 210..230）→ gap=12px。
     *  旧块 180 的 127/158 是偏下的（上留白 47 vs 下留白 20），本批一并回到居中。 */
    public static final int LAND_TEMP_HI_BASE_OFF = 98;
    public static final int LAND_TEMP_YIN_BASE_OFF = 129;
    /** 温度行/阴行墨迹高相对字号比例（垂直居中用，数字 cap height 近似）。 */
    public static final float LAND_TEMP_INK_RATIO = 0.75f;
    /** 曲线右栏硬边界：节点标注右缘不得超过左栏右缘 419。 */
    public static final int LAND_LEFT_RIGHT_EDGE = LAND_PAD_X + LAND_LEFT_W; // 419
    /**
     * 39B-2c：城市墨迹右缘 = 图标墨迹右缘 403（宿主实测，框左 318 + viewBox 右缘 53.49×100/64
     * + 线宽）。顶行与温度区因此共用同一条竖线：城市→日程 32px、图标→日程 32px。
     */
    public static final int LAND_CITY_RIGHT_EDGE = 403;

    /** 39B-2a 历史口径：图标右缘常量（本批不再用于绘制，仅保留旧断言引用）。 */
    public static final float LAND_ICON_RIGHT_PX = 381f;

    /* ---- 39B-2b 图标重摆（令 §三.3：框宽 110→100，与温度文字净空 ≥16px）---- */
    /** 图标框宽 100px（viewBox 等比缩放，云纹墨迹实测 69.5px）。 */
    public static final float LAND_ICON_W_PX = 100f;
    /** 图标框左上角：框左 318 → 墨迹 x≈332..402；框顶 136 → 墨迹 y≈166..207（与大字中心对齐）。 */
    public static final float LAND_ICON_BOX_LEFT = 318f;
    public static final float LAND_ICON_TOP_PX = 136f;
    /** size=100 时 cloudy 折线墨迹宽（viewBox x 9.00..53.49，×100/64）。宿主实测。 */
    public static final float LAND_ICON_INK_W_PX = 69.5f;
    /** 图标墨迹与温度文字墨迹的最小 x 间距（令 §三.2）。 */
    public static final float LAND_ICON_MIN_GAP_PX = 16f;
    /** 两栏留白沟：图标墨迹右缘到日程文本左缘的最小距离（令 §三.4）。 */
    public static final float LAND_GUTTER_MIN_PX = 24f;
    /**
     * 温度行（大字 + 低温）允许的最右**advance**界：
     *   419 − 16（图标净空）− 69.5（图标墨迹）− 8（advance 到墨迹的右留白余量）= 325.5。
     * 降档判据用它：超界才降，不再按「字数」拍脑袋。
     * 8px 余量来自宿主实测（19°/10°：advance 右缘 313.6，墨迹右缘 310，差 3.6px），
     * 取 8px 覆盖真机字形差异，保证「advance 不超界」时墨迹与图标仍有 ≥16px 净空。
     */
    public static final float LAND_TEMP_ROW_MAX_RIGHT =
            LAND_LEFT_RIGHT_EDGE - LAND_ICON_MIN_GAP_PX - LAND_ICON_INK_W_PX - 8f; // 325.5
    /** 第三级降档（104 → 88 → 80）：实测宽仍超界时兜底。 */
    public static final float LAND_TEMP_HI_MIN_PX = 80f;

    /**
     * 横版温度块三行纵向布局（纯函数，宿主可断言）。返回相对块顶的墨迹边界：
     * {hiTop, hiBottom, yinTop, yinBottom}。规则（令 §二.4）：
     *  1) 「阴」顶 - 大字底 == LAND_TEMP_YIN_GAP_PX(12)；
     *  2) 三行整体在块高 LAND_TEMP_PX(180) 内垂直居中；
     *  3) 高温/低温基线对齐由调用方用同一 baseline = blockTop + hiBottom 实现。
     * 阴行 baseline = blockTop + yinTop + yinAscentAbs（抵消字体 ascent，使墨迹顶恰落 yinTop）。
     */
    public static float[] landTempLayout(float hiSize, float loSize, float yinSize) {
        float hiInk = Math.max(0f, hiSize) * LAND_TEMP_INK_RATIO;
        float yinInk = Math.max(0f, yinSize) * LAND_TEMP_INK_RATIO;
        float total = hiInk + LAND_TEMP_YIN_GAP_PX + yinInk;
        float top0 = (LAND_TEMP_PX - total) / 2f;
        if (top0 < 0f) top0 = 0f; // 极端字号防溢出（正常档不触发）
        float hiTop = top0, hiBottom = top0 + hiInk;
        float yinTop = hiBottom + LAND_TEMP_YIN_GAP_PX, yinBottom = yinTop + yinInk;
        return new float[]{hiTop, hiBottom, yinTop, yinBottom};
    }

    /** 温度块顶绝对 y（= padY + LAND_DATE_PX = 99），唯一来源。 */
    public static int landTempBlockTop() { return LAND_PAD_Y + LAND_DATE_PX; }
    /** 曲线区顶绝对 y（= 温度块顶 + 温度块高 = 249）。 */
    public static int landCurveTop() { return landTempBlockTop() + LAND_TEMP_PX; }
    /** 空带顶绝对 y（39B-2d：LAND_TICK_PX=0，空带取消）= 曲线顶 + 曲线高 = 519。 */
    public static int landTickTop() { return landCurveTop() + LAND_CURVE_PX; }
    /** 角标 baseline 绝对 y：519 + 0 + 13 = 532，与 2c 相同（曲线+30 抵消空带-30），角标不动。 */
    public static int landBrandBaseline() { return landTickTop() + LAND_TICK_PX + 13; }

    /* ============================================================================
     * 39B-2c：纯日程档双栏拓扑（令 §三）
     * 竖版是「宽度不够 → 单栏」；横版宽度富余、高度稀缺，单栏等于浪费宽度、丢掉高度。
     * 顶带 40 只放日期+城市一行；日程区 512 = 上 pad16 + 标题36 + 条目410 + 汇总30 + 底pad4 + 16。
     * 横向：内容 692 = 338 + 16 沟 + 338（等分 5000/5000，沟单独计）。
     * ========================================================================== */
    public static final int LAND_PURE_TOP_PX = 40;      // 顶带高（40/552 = 725 万分比）
    public static final int LAND_PURE_PAD_TOP_PX = 16;  // 日程区上内边距
    public static final int LAND_PURE_TITLE_PX = 36;    // 「今日日程」一行
    public static final int LAND_PURE_ITEMS_PX = 410;   // 每栏条目区（410/30 → fit=13）
    public static final int LAND_PURE_SUMMARY_PX = 30;  // 每栏汇总行（仅溢出时出现）
    public static final int LAND_PURE_BOTTOM_PAD_PX = 4;
    public static final int LAND_PURE_GUTTER_PX = 16;   // 双栏沟
    public static final int LAND_PURE_COL_W =
            (LAND_CONTENT_W - LAND_PURE_GUTTER_PX) / 2; // 338
    /** 39B-2d：cap 由常量改为随可用高推导的 fit（每栏容量），不再硬编码 10。
     *  实际容量 = min(fit, LAND_PURE_CAP_CEIL)，此处仅保留一个名义上界注释用途，
     *  split 一律由 fit 决定；右栏溢出时留一行给汇总 → 可见 fit-1。 */
    public static final int LAND_PURE_TOP_MILLE = 725, LAND_PURE_BODY_MILLE = 9275; // sum=10000
    public static final int LAND_PURE_COL_MILLE = 5000; // 两栏等分；沟 16 不计入

    /** 日程区标题行顶（绝对 y = 40 + 16 = 56）。 */
    public static int pureTitleTop() { return LAND_PURE_TOP_PX + LAND_PURE_PAD_TOP_PX; }
    /** 条目区顶（绝对 y = 56 + 36 = 92），也是第一条 baseline 的上界。 */
    public static int pureItemsTop() { return pureTitleTop() + LAND_PURE_TITLE_PX; }
    /** 右栏文本左缘（= 38 + 338 + 16 = 392）。 */
    public static int pureRightX() { return LAND_PAD_X + LAND_PURE_COL_W + LAND_PURE_GUTTER_PX; }

    /** 39B-2d：条目区可用高（=410-4-4=402）与行高（=round(22×1.35)=30）单点。 */
    public static int pureAvail() {
        return LAND_PURE_ITEMS_PX - TODO_BOTTOM_PAD_PX - TODO_SAFETY_PX;
    }
    public static int pureRowH() {
        return Math.max(1, Math.round(LAND_TODO_PX * TODO_LINE_SPACING));
    }
    /** 纯日程条目 22px 墨迹相对 baseline 的上下缘（Measure39B2d 宿主 Noto 实测）：inkY=[-19,2]。 */
    public static final int LAND_PURE_ITEM_INK_TOP = -19;
    public static final int LAND_PURE_ITEM_INK_BOTTOM = 2;
    /** 小 count 垂直居中阈值：可见行数 ≤6 居中，>6 顶对齐（令 §一第4项）。 */
    public static final int LAND_PURE_CENTER_MAX_ROWS = 6;
    /**
     * 条目区首行 baseline：≤6 行时令「首行墨迹顶到区顶」==「末行墨迹底到区底」，
     * 否则顶对齐（pureItemsTop()+rowH）。两栏共用同一 firstY 以保持首行对齐。
     */
    public static float pureFirstBaseline(int rows, int rowH) {
        int itemsTop = pureItemsTop();
        int itemsBottom = itemsTop + LAND_PURE_ITEMS_PX;
        if (rows <= 0 || rows > LAND_PURE_CENTER_MAX_ROWS) return itemsTop + rowH;
        return (itemsTop + itemsBottom - LAND_PURE_ITEM_INK_TOP
                - LAND_PURE_ITEM_INK_BOTTOM - (rows - 1) * rowH) / 2f;
    }

    /**
     * 纯日程双栏分配（39B-2d：**ceil(count/2)** 均分，替换「左栏优先」）。
     * 返回 {leftVisible, leftOverflow, rightVisible, rightOverflow}。
     * 左栏 L = min(fit, ceil(count/2)) 永不溢出；右栏 R = count - L，
     * 溢出时留一行给汇总（可见 fit-1、溢出 R-(fit-1)），否则全显。
     * 令 §一伪代码：
     *   L = min(fit, (count+1)/2); R = count-L;
     *   Rvis = R>fit ? fit-1 : R;  Rovf = R>fit ? R-(fit-1) : 0;
     * 5→{3,0,2,0}；20→{10,0,10,0}；25→{13,0,12,0}；30→{13,0,12,5}。
     * 注意令 §一表格/§二断言写「25→13/12+其余1」，与其自带伪代码矛盾（25-13=12≤fit，不溢出）；
     * 按伪代码实测 25 条无汇总行，据实登记。
     */
    public static int[] pureSplit(int count, int fit) {
        if (count <= 0 || fit <= 0) return new int[]{0, 0, 0, 0};
        int L = Math.min(fit, (count + 1) / 2);   // ceil(count/2)，左栏永不溢出
        int R = count - L;
        int Rvis = (R > fit) ? fit - 1 : R;
        int Rovf = (R > fit) ? R - (fit - 1) : 0;
        return new int[]{L, 0, Rvis, Rovf};
    }

    /** 兼容旧三参数调用（cap 已退化为 fit，参数忽略）。 */
    public static int[] pureSplit(int count, int cap, int fit) {
        return pureSplit(count, fit);
    }

    /** 横版整数万分比求和判据（须==10000）。 */
    public static int landMilleSum() {
        return LAND_DATE_MILLE + LAND_TEMP_MILLE + LAND_CURVE_MILLE + LAND_TICK_MILLE;
    }

    /**
     * 万分比 × 可用高还原到像素（整数四舍五入）。令 §一.3：新增断言——
     * 每个分区比例 × 486 还原后与硬编码像素差 ≤1px。
     */
    public static int landRestorePx(int mille, int usableH) {
        return (int) Math.floor(usableH * mille / 10000.0 + 0.5);
    }

    /** 四分区各自还原误差 ≤1px 且 sum==10000 的合判据（宿主断言单点）。 */
    public static boolean landRatiosConsistent() {
        int[] mille = {LAND_DATE_MILLE, LAND_TEMP_MILLE, LAND_CURVE_MILLE, LAND_TICK_MILLE};
        int[] px = {LAND_DATE_PX, LAND_TEMP_PX, LAND_CURVE_PX, LAND_TICK_PX};
        if (landMilleSum() != 10000) return false;
        for (int i = 0; i < mille.length; i++) {
            if (Math.abs(landRestorePx(mille[i], LAND_USABLE_H) - px[i]) > 1) return false;
        }
        // 横向 55/45 也须 sum==10000 且还原到 381/311 误差 ≤1。
        int left = landRestorePx(5500, LAND_CONTENT_W);
        int right = landRestorePx(4500, LAND_CONTENT_W);
        return left == LAND_LEFT_W && right == LAND_RIGHT_W;
    }

    /** 横版尺寸分派：{w,h,landscape}。684×1216 及未知一律竖版（landscape=false）。 */
    public static int[] forSize(int w, int h) {
        return new int[]{w, h, isLandscapeSize(w, h) ? 1 : 0};
    }

    /** forSize 带 pureSchedule 重载（纯日程档只影响横版内部拓扑，不改尺寸判定）。 */
    public static int[] forSize(int w, int h, boolean pureSchedule) {
        int[] s = forSize(w, h);
        if (s[2] == 1) s[2] = pureSchedule ? 2 : 1; // 1=横版正常档 2=横版纯日程档
        return s;
    }

    /**
     * 高温字号动态降档（旧口径，按字数）：3 字（如 19°）用 104px；4 字（如 -12°）用 88px。
     * 39B-2b 起绘制改用 {@link #landHiFontSizeMeasured}（实测宽判据）；本方法保留给
     * 纯逻辑断言与「无字体环境」兜底，不再作为绘制入口。
     */
    public static float landHiFontSize(String hiWithDegree) {
        if (hiWithDegree == null) return LAND_TEMP_HI_PX;
        String t = hiWithDegree.trim();
        if (t.endsWith("°")) t = t.substring(0, t.length() - 1);
        return t.length() >= 3 ? LAND_TEMP_HI4_PX : LAND_TEMP_HI_PX;
    }

    /** 带字号的文本量宽回调（隔离 android Paint；宿主注入真实 Paint 或等宽模拟）。 */
    public interface TextMeasure { float width(String s, float textSize); }

    /**
     * 39B-2b：高温字号按**实测宽度**降档（令 §三.3）。
     *
     * 判据：padX + w(hi,size) + sublineGap(loSize)/2 + w(lo) ≤ LAND_TEMP_ROW_MAX_RIGHT(325.5)。
     * 三级 104 → 88 → 80，取第一个不超界的；全超界用最小级。
     *
     * 与旧口径的差别：`-9°`（3 字短串）在 104px 下实测 132px，组合右缘 277.6 ≤ 325.5，
     * 不降档；`-12°`（4 字）在 104px 下组合右缘 337.6 > 325.5，降 88px 后 307.6，通过。
     * 即「降档由宽度决定，不由字数陪绑」。
     */
    public static float landHiFontSizeMeasured(String hiWithDegree, float loWidth,
                                               float loSize, float padX, TextMeasure m) {
        if (hiWithDegree == null || m == null) return LAND_TEMP_HI_PX;
        float gap = sublineGap(loSize) * 0.5f;
        float[] cand = {LAND_TEMP_HI_PX, LAND_TEMP_HI4_PX, LAND_TEMP_HI_MIN_PX};
        for (int i = 0; i < cand.length; i++) {
            float right = padX + m.width(hiWithDegree, cand[i]) + gap + loWidth;
            if (right <= LAND_TEMP_ROW_MAX_RIGHT) return cand[i];
        }
        return LAND_TEMP_HI_MIN_PX;
    }

    /**
     * 单行截断（按像素宽，不按字符数）：超长保留前 N-1 字 + '…'，不退化成半个字。
     * measureW(char) 由调用方按真实 Paint/字体测宽（纯函数无法测字体，故以回调注入）。
     * 返回原串（未超宽）或截断串；'…' 计一个字符宽。
     */
    public static String landTruncate(String s, float maxW, WidthMeasure measure) {
        if (s == null || s.isEmpty()) return "";
        if (maxW <= 0) return "";
        if (measure.width(s) <= maxW) return s;
        float ellipsisW = measure.width("…");
        StringBuilder sb = new StringBuilder();
        float used = ellipsisW;
        for (int i = 0; i < s.length(); i++) {
            float cw = measure.width(String.valueOf(s.charAt(i)));
            if (used + cw > maxW) break;
            sb.append(s.charAt(i));
            used += cw;
        }
        if (sb.length() == 0) return "…";
        return sb.append('…').toString();
    }

    /** 单行截宽度量回调（隔离 android Paint 依赖，便于宿主注入等宽/真实字宽）。 */
    public interface WidthMeasure { float width(String s); }
}
