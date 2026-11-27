/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 32批 §3.5 / §3.6：天气/待办壁纸的 Canvas 原生渲染器。
 *
 * APK 按设备上报的分辨率与色深，在端侧用 Canvas 画一张灰度壁纸 PNG，推给设备
 * 解码落盘并设为锁屏/待机壁纸；设备端只解码，不改固件排版。本类零依赖数据类，
 * 通过内部 Input POJO 与主代理的 WallpaperData.Result 解耦。
 *
 * 流程：Input -> ARGB_8888 Bitmap/Canvas 绘制 -> 灰度 byte[] -> 量化
 *      (16 灰阶 / 1-bit 抖动) -> GrayPngEncoder 输出 8-bit 灰度 PNG。
 */
package com.cere.readpico.wallpaper;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.text.TextUtils;

import java.util.List;

/**
 * 天气/待办壁纸渲染器（无时钟）。
 *
 * 布局：顶部「城市 + 日期」，中部「天气图标 + 大字温度 + 天气文字 + 高低温/降水概率」
 * （断网用缓存时追加观测日期），下部「待办列表」（上限 5 条，超出「＋N」，无事件
 * 显示「今日无待办」，脱敏 title 为空时只显示条数）。两档模板按屏幕面积自动选。
 */
public final class WallpaperRenderer {

    private WallpaperRenderer() {}

    /* ----------------------------- 输入 POJO ----------------------------- */

    /** 与 WallpaperData.Result 解耦的渲染输入。所有文本字段可为空。 */
    public static class Input {
        public String city;        // 城市
        public String date;        // 顶部日期
        public String weatherText; // 天气文字，如「晴」
        public String temp;        // 当前温度，如「26」或「26°」
        public String tempHi;      // 最高温
        public String tempLo;      // 最低温
        public String pop;         // 降水概率，如「30」或「30%」
        public String icon;        // 天气图标码（中文/英文/数字，见 parseIcon）
        public String obsDate;     // 观测日期（usedCache 时展示）
        public List<Todo> todos;   // 今日待办列表
        public List<Todo> todosTomorrow; // 明日待办列表（v3 三段式：今日空则显明日）
        public int todosMore;      // 今日超出上限的待办条数 N
        public int todosTomorrowMore; // .23 明日超出上限的条数 N
        public String tomorrowLabel;  // .23 明日标签「M-D 周X」（今日空时进标题）
        public boolean usedCache;  // 是否断网缓存天气
        public String weekday;     // 星期（v3 顶带）
        public int[] hourlyTemps;  // .27 v4：12h 逐时温度；null=降级只画高低温+图标
        public int[] hourlyPops;   // .27 v4：12h 逐时降水概率
        public String[] hourlyTimes; // .27 v4：12h 逐时 fxTime（轴标签）
        public int hour = -1;     // .31 O-14：本地小时 0..23 判昼夜；-1=未知不改写

        public Input() {}

        public Input(String city, String date, String weatherText, String temp,
                     String tempHi, String tempLo, String pop, String icon,
                     String obsDate, List<Todo> todos, int todosMore, boolean usedCache) {
            this.city = city;
            this.date = date;
            this.weatherText = weatherText;
            this.temp = temp;
            this.tempHi = tempHi;
            this.tempLo = tempLo;
            this.pop = pop;
            this.icon = icon;
            this.obsDate = obsDate;
            this.todos = todos;
            this.todosMore = todosMore;
            this.usedCache = usedCache;
        }
    }

    /** 一条待办：时间 + 标题。title 为空表示脱敏。 */
    public static class Todo {
        public String title;
        public String time;

        public Todo() {}

        public Todo(String title, String time) {
            this.title = title;
            this.time = time;
        }
    }

    /* ----------------------------- 公开入口 ----------------------------- */

    /**
     * 渲染一张灰度壁纸并编码为 PNG。
     *
     * @param in         渲染输入，null 返回 null
     * @param width      像素宽，<=0 返回 null
     * @param height     像素高，<=0 返回 null
     * @param dither1bit true 走 1-bit Floyd–Steinberg 抖动，false 走 16 灰阶直出
     * @return 8-bit 灰度非隔行 PNG 字节；参数非法返回 null
     */
    public static byte[] render(Input in, int width, int height, boolean dither1bit) {
        // 000-39B-2：尺寸单点分派。竖版(含 684×1216)继续走 renderGray，逐字节不变；
        // 仅 768×552 走独立横版绘制，二者绘制代码完全隔离（不是共用 renderGray）。
        byte[] gray = V3LayoutSpec.isLandscapeSize(width, height)
                ? renderGrayLandscape(in, width, height, dither1bit)
                : renderGray(in, width, height, dither1bit);
        if (gray == null) return null;
        // 既有行为零改：1bit 设备走 FS 抖动，其余走 v3 四档直出。
        byte[] quantized = dither1bit
                ? GrayQuantizer.to1BitDither(gray, width, height)
                : GrayQuantizer.to4Levels(gray);
        return GrayPngEncoder.encode(width, height, quantized);
    }

    /**
     * 000-39A：参数化渲染入口。绘制层与既有 render 完全共用（renderGray），
     * 只把「量化 + PNG 编码」按 RenderSpec 分派：
     *   PALETTE → ORDERED 量化到索引 → PalettePngEncoder（IHDR ct3 + PLTE）
     *   GRAY8   → 按 spec.dither 选 ORDERED / 最近级 → GrayPngEncoder（IHDR ct0）
     * 同 spec + 同数据 ⇒ 逐字节相等（确定性）；不同 spec ⇒ 哈希不同。
     */
    public static byte[] render(Input in, int width, int height, RenderSpec spec) {
        if (spec == null) return null;
        // 绘制层的 dither1bit 只影响节点形状（16灰阶空心圆 vs 1bit 方块）；
        // 000-39A 沿用既有开关：NONE→false，ORDERED/FS→true。此映射不回写旧 render。
        boolean dither1bit = spec.dither != RenderSpec.Dither.NONE;
        byte[] gray = V3LayoutSpec.isLandscapeSize(width, height)
                ? renderGrayLandscape(in, width, height, dither1bit)
                : renderGray(in, width, height, dither1bit);
        if (gray == null) return null;
        byte[] out;
        if (spec.colorType == RenderSpec.ColorType.PALETTE) {
            // palette：ORDERED 抖动量化到 levels，再映射为索引 0..N-1。
            byte[] q = spec.dither == RenderSpec.Dither.NONE
                    ? GrayQuantizer.quantizeLevels(gray, spec.levels)
                    : GrayQuantizer.quantizeOrdered(gray, width, height, spec.levels);
            byte[] idx = PalettePngEncoder.toIndices(q, spec.levels);
            out = PalettePngEncoder.encode(width, height, idx, spec.levels);
        } else {
            // GRAY8：按 dither 选有序/最近级，8-bit 灰度承载量化值。
            byte[] q = spec.dither == RenderSpec.Dither.ORDERED
                    ? GrayQuantizer.quantizeOrdered(gray, width, height, spec.levels)
                    : GrayQuantizer.quantizeLevels(gray, spec.levels);
            out = GrayPngEncoder.encode(width, height, q);
        }
        return out;
    }

    /** 既有绘制主体：ARGB 画布 → 灰度 byte[]。原 render 与 000-39A 参数化入口共用，逐字节一致。 */
    private static byte[] renderGray(Input in, int width, int height, boolean dither1bit) {
        if (in == null || width <= 0 || height <= 0) return null;

        /* ---- 单一入口：预览(P9)与推送(BLE)都调此函数，逐字节一致 ---- */
        final float S = Math.min(width, height);              // 短边基准
        final float padX = S * V3LayoutSpec.MARGIN_X;
        final float padY = S * V3LayoutSpec.MARGIN_Y;
        final float contentW = width - 2f * padX;

        // .31 纯日程档版面重切：天气失败（无高低温）且日程非空 → 12/12/74/8；
        // 正常档仍 12/50/30/8。判据与 drawTemp 内 hasHiLo 同源（tempHi/tempLo 空=失败）。
        boolean hasHiLo = !TextUtils.isEmpty(in.tempHi) && !TextUtils.isEmpty(in.tempLo);
        boolean hasTodos = (in.todos != null && !in.todos.isEmpty())
                || (in.todosTomorrow != null && !in.todosTomorrow.isEmpty());
        final boolean pureSchedule = V3LayoutSpec.isPureSchedule(hasHiLo, hasTodos);
        final float[] ratios = V3LayoutSpec.ratios(pureSchedule);

        // 分区 Y 边界
        final float topH = height * ratios[0];
        final float tempH = height * ratios[1];
        final float todoH = height * ratios[2];
        final float topBottom = padY + topH;
        final float tempBottom = topBottom + tempH;
        final float todoBottom = tempBottom + todoH;

        final float topSize = S * V3LayoutSpec.TOP_SIZE;
        final float tempNumSize = S * V3LayoutSpec.TEMP_NUM_SIZE;
        final float tempSubSize = S * V3LayoutSpec.TEMP_SUB_SIZE;
        final float todoSize = S * V3LayoutSpec.TODO_SIZE;

        Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        try {
            Canvas canvas = new Canvas(bitmap);
            canvas.drawColor(0xFFFFFFFF); // 底色 0xFF

            Paint p = new Paint();
            p.setAntiAlias(true);
            p.setStyle(Paint.Style.FILL);
            p.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));

            /* ---- 顶带 12%：左 日期+星期（主黑），右 城市（0x40）---- */
            String dateCity = join(in.date, in.weekday);
            drawTop(canvas, p, dateCity, safeCity(in.city), padX, padY, topBottom,
                    topSize, contentW);

            /* ---- 温度区 50%（.28 补 4%）：三层（高低温主数字 / 12h 曲线 / 降水概率柱）---- */
            drawTemp(canvas, p, in, padX, topBottom, tempBottom, tempNumSize, tempSubSize,
                    contentW, S, dither1bit);

            /* ---- 分隔线 1px 0x80（温度/待办之间）---- */
            Paint div = new Paint();
            div.setColor(gray(V3LayoutSpec.GRAY_DIVIDER));
            div.setStyle(Paint.Style.FILL);
            canvas.drawRect(padX, tempBottom, width - padX, tempBottom + V3LayoutSpec.DIVIDER_PX, div);

            /* ---- 待办区：正常 30% / 纯日程 74%：三段式标题 + 最多 3 条，超出「其余 N 项」---- */
            drawTodos(canvas, p, in, padX, tempBottom, todoBottom, todoSize, contentW, pureSchedule);

            /* ---- 底带 8%：右下角 cere-hy 角标（0x80, +0.15em）---- */
            drawBrand(canvas, p, padX, height - padY, contentW, S);

            /* ---- ARGB -> 灰度 byte[] ---- */
            int[] pixels = new int[width * height];
            bitmap.getPixels(pixels, 0, width, 0, 0, width, height);
            byte[] grayBytes = new byte[pixels.length];
            for (int i = 0; i < pixels.length; i++) {
                int px = pixels[i];
                int r = (px >>> 16) & 0xFF;
                int g = (px >>> 8) & 0xFF;
                int b = px & 0xFF;
                grayBytes[i] = (byte) ((r * 299 + g * 587 + b * 114) / 1000);
            }

            /* ---- 灰度位图产出；量化+编码交由调用方（原 render / 000-39A render(spec)）---- */
            return grayBytes;
        } finally {
            bitmap.recycle();
        }
    }

    /* ============================================================================
     * 000-39B-2：768×552 横版绘制（EEGO 专用）
     * 与竖版 renderGray 完全隔离——竖版路径一行未改；本函数只在 768×552 时被调用。
     * 坐标全部取自 V3LayoutSpec.LAND_* 常量，八区块按令 §二.2 拓扑表；
     * 曲线复用 HourlySpec 纯函数（12 采样/4 节点/labelSide 避让），线宽≥2px。
     * ========================================================================== */
    private static byte[] renderGrayLandscape(Input in, int width, int height, boolean dither1bit) {
        if (in == null || width <= 0 || height <= 0) return null;
        final int W = V3LayoutSpec.LAND_W, H = V3LayoutSpec.LAND_H;
        final float padX = V3LayoutSpec.LAND_PAD_X, padY = V3LayoutSpec.LAND_PAD_Y;
        final float contentW = V3LayoutSpec.LAND_CONTENT_W;   // 692
        final float leftW = V3LayoutSpec.LAND_LEFT_W;         // 381
        final float rightX = padX + leftW;                    // 419（右栏起点）
        final float rightTextW = V3LayoutSpec.LAND_TEXT_W;    // 279

        // 纯日程档判据：无高低温且日程非空 → 上下堆叠（顶带 44 + 日程 508 全宽）。
        boolean hasHiLo = !TextUtils.isEmpty(in.tempHi) && !TextUtils.isEmpty(in.tempLo);
        boolean hasTodos = (in.todos != null && !in.todos.isEmpty())
                || (in.todosTomorrow != null && !in.todosTomorrow.isEmpty());
        final boolean pure = V3LayoutSpec.isPureSchedule(hasHiLo, hasTodos);

        Bitmap bitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
        try {
            Canvas canvas = new Canvas(bitmap);
            canvas.drawColor(0xFFFFFFFF);
            Paint p = new Paint();
            p.setAntiAlias(true);
            p.setStyle(Paint.Style.FILL);
            p.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));

            if (pure) {
                drawLandscapePure(canvas, p, in, W, H, padX, padY, contentW, dither1bit);
            } else {
                drawLandscapeNormal(canvas, p, in, W, H, padX, padY, contentW,
                        leftW, rightX, rightTextW, dither1bit);
            }

            int[] pixels = new int[width * height];
            bitmap.getPixels(pixels, 0, width, 0, 0, width, height);
            byte[] grayBytes = new byte[pixels.length];
            for (int i = 0; i < pixels.length; i++) {
                int px = pixels[i];
                int r = (px >>> 16) & 0xFF, g = (px >>> 8) & 0xFF, b = px & 0xFF;
                grayBytes[i] = (byte) ((r * 299 + g * 587 + b * 114) / 1000);
            }
            return grayBytes;
        } finally {
            bitmap.recycle();
        }
    }

    /** 横版正常档：55/45 左右分栏，左栏纵向四分区，右栏日程。 */
    private static void drawLandscapeNormal(Canvas c, Paint p, Input in,
                                            int W, int H, float padX, float padY, float contentW,
                                            float leftW, float rightX, float rightTextW,
                                            boolean dither1bit) {
        // 左栏纵向分区（像素直接取常量，万分比已在 V3LayoutSpec 校验 +1px）。
        final float dateBottom = padY + V3LayoutSpec.LAND_DATE_PX;        // 99
        final float tempBottom = dateBottom + V3LayoutSpec.LAND_TEMP_PX;  // 279
        final float curveBottom = tempBottom + V3LayoutSpec.LAND_CURVE_PX;// 489
        final float tickBottom = curveBottom + V3LayoutSpec.LAND_TICK_PX; // 519

        // ① 日期/城市行（x=38,y=33,w=381,h=66）：城市右对齐到左栏右缘 419（硬边界）。
        p.setTextSize(V3LayoutSpec.LAND_TOP_PX);
        p.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
        p.setTextAlign(Paint.Align.LEFT);
        Paint.FontMetrics fmTop = p.getFontMetrics();
        String dateCity = join(in.date, in.weekday);
        c.drawText(landTruncateText(p, dateCity, leftW * 0.62f), padX, dateBottom - fmTop.descent, p);
        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        p.setTextAlign(Paint.Align.RIGHT);
        // 39B-2b：去掉上批的 +2 补偿（实测墨迹右缘因此到 421，压进两栏沟）。RIGHT 对齐
        // 本身已贴墨迹右缘。39B-2c：右缘 419→403，与图标墨迹右缘同一竖线（令 §二.1）——
        // 顶行间隙 16→32，与温度区 32 一致，眼睛能沿一条线读下来。
        c.drawText(landTruncateText(p, safeCity(in.city), leftW * 0.38f),
                V3LayoutSpec.LAND_CITY_RIGHT_EDGE, dateBottom - fmTop.descent, p);
        p.setTextAlign(Paint.Align.LEFT);

        // ② 温度块（x=38,y=99,w=340,h=180）：高温大字 + 低温 + 天气文字。
        //    39B-2a：三行用 landTempLayout 垂直居中；高温/低温基线对齐；「阴」间距固定 12px。
        p.setTextAlign(Paint.Align.LEFT);
        if (!TextUtils.isEmpty(in.tempHi) && !TextUtils.isEmpty(in.tempLo)) {
            float loSize = V3LayoutSpec.LAND_TEMP_LO_PX;
            float yinSize = V3LayoutSpec.LAND_TODO_PX;
            float blockTop = V3LayoutSpec.landTempBlockTop(), blockH = V3LayoutSpec.LAND_TEMP_PX;
            String hiText = withDegree(in.tempHi);
            String loText = withDegree(in.tempLo);
            // 39B-2b：降档改「实测宽超阈值」，不再按字数。先量低温串，再让高温逐级试
            // 104→88→80，取第一个使「大字+间距+低温」不越过 325.5（=419-16-69.5-8）的字号。
            p.setTextSize(loSize);
            final float loW = p.measureText(loText);
            final Paint mp = p;
            float hiSize = V3LayoutSpec.landHiFontSizeMeasured(hiText, loW, loSize, padX,
                    new V3LayoutSpec.TextMeasure() {
                        public float width(String s, float size) {
                            mp.setTextSize(size);
                            return mp.measureText(s);
                        }
                    });
            // 真实 FontMetrics 实现契约（基线对齐 + 阴间距 12px + 块内垂直居中）。
            // 39B-2a：固定 baseline 设计锚点（规避字体 ascent 留白漂移），
            // 大字/低温基线对齐，阴墨迹顶与大字墨迹底间距 12px，块内垂直居中。
            p.setTextSize(hiSize);
            Paint.FontMetrics fmHi = p.getFontMetrics();
            p.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
            float hiBaseline = blockTop + V3LayoutSpec.LAND_TEMP_HI_BASE_OFF;
            c.drawText(hiText, padX, hiBaseline, p);
            float hiRight = padX + p.measureText(hiText);

            p.setTextSize(loSize);
            p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
            float loX = hiRight + V3LayoutSpec.sublineGap(loSize) * 0.5f;
            // 温度块宽 340：高温右缘 + 低温不得越过 padX+340。
            if (loX + p.measureText(loText) <= padX + 340f) {
                c.drawText(loText, loX, hiBaseline, p); // 基线对齐，非顶对齐
            }
            if (!TextUtils.isEmpty(in.weatherText)) {
                p.setTextSize(yinSize);
                p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
                float yinBaseline = blockTop + V3LayoutSpec.LAND_TEMP_YIN_BASE_OFF;
                c.drawText(landTruncateText(p, in.weatherText, 340f), padX, yinBaseline, p);
            }
        } else {
            p.setTextSize(V3LayoutSpec.LAND_TODO_PX);
            p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
            Paint.FontMetrics fm = p.getFontMetrics();
            float blockTop = V3LayoutSpec.landTempBlockTop();
            c.drawText("天气获取失败", padX, blockTop + V3LayoutSpec.LAND_TEMP_PX * 0.4f - fm.ascent, p);
        }

        // ③ 天气图标（39B-2b 重摆）：框宽 100（墨迹≈69.5），框左 318 → 墨迹 x≈332..402，
        //    与温度文字墨迹净空 ≥16px，右缘距右栏 435 留白 ≈33px（令 §三.3/§三.4）。
        //    坐标全部从 V3LayoutSpec 派生，不在函数内部硬编码。
        int code = parseIntCode(in.icon);
        String iconName = MeteoIconPaths.resolveIconName(code, in.weatherText, in.hour);
        if (iconName != null) {
            drawMeteoIcon(c, iconName, V3LayoutSpec.LAND_ICON_BOX_LEFT,
                    V3LayoutSpec.LAND_ICON_TOP_PX, V3LayoutSpec.LAND_ICON_W_PX,
                    V3LayoutSpec.GRAY_PRIMARY);
        }

        // ④ 曲线区（x=38,y=279,w=381,h=210）：绘图宽 = 381×0.96≈366，标注间距 ≈133px。
        drawLandscapeHourly(c, p, in, padX, tempBottom, leftW, V3LayoutSpec.LAND_CURVE_PX,
                dither1bit);

        // ⑤ 时间刻度行占位（x=38,y=489,w=381,h=30）：曲线轴标已在 ④ 内绘制，此处保留分区语义。

        // ⑥⑦⑧ 右栏日程（标题 x=435 = 419 + LAND_TEXT_PAD，w=279；条目 y=76；汇总行 y=430 起）。
        //    39B-2b：上批把 rightX(419) 直接当文本起点，右栏 16px 内边距形同虚设，
        //    城市右缘 419 与日程左缘 419 贴死。此处补上 LAND_TEXT_PAD。
        drawLandscapeSchedule(c, p, in, rightX + V3LayoutSpec.LAND_TEXT_PAD, padY, rightTextW,
                V3LayoutSpec.LAND_SCHED_TITLE_PX, V3LayoutSpec.LAND_SCHED_ITEMS_PX,
                V3LayoutSpec.LAND_CAP_NORMAL, false);

        // 角标（x=630,y=519,w=100,h=20）：39B-2a 归位到 landBrandBaseline()=519，不占曲线区。
        drawLandscapeBrand(c, p, W - padX - 100f, V3LayoutSpec.landBrandBaseline(),
                V3LayoutSpec.LAND_BRAND_PX);
    }

    /**
     * 横版纯日程档（39B-2c 拓扑重定）：顶带 40（日期+城市一行）+ 左/右双栏 338 + 沟 16。
     * 竖版单栏是「宽度不够」的产物；横版宽度富余、高度稀缺，单栏等于浪费宽度、丢掉高度。
     * 「天气获取失败」不画：40px 顶带只够一行，状态挤进来会重演「小字注解」读感；
     * 纯日程档本身即无天气可看，B1 降级日志仍按 hasHiLo/hasTodos 区分两档（见回执 §五）。
     */
    private static void drawLandscapePure(Canvas c, Paint p, Input in,
                                          int W, int H, float padX, float padY, float contentW,
                                          boolean dither1bit) {
        // ① 顶带 40：日期 + 城市（城市右缘 403，与正常档同一条竖线）
        p.setTextSize(V3LayoutSpec.LAND_TOP_PX);
        p.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
        p.setTextAlign(Paint.Align.LEFT);
        float topBaseline = V3LayoutSpec.LAND_PURE_TOP_PX - 12f;  // 28：墨迹 11..28，全落在顶带内
        c.drawText(landTruncateText(p, join(in.date, in.weekday), contentW * 0.62f),
                padX, topBaseline, p);
        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        p.setTextAlign(Paint.Align.RIGHT);
        c.drawText(landTruncateText(p, safeCity(in.city), contentW * 0.38f),
                V3LayoutSpec.LAND_CITY_RIGHT_EDGE, topBaseline, p);
        p.setTextAlign(Paint.Align.LEFT);

        // ② 标题「今日日程」：一行横跨全宽（两栏不重复标题）
        int todayN = in.todos == null ? 0 : in.todos.size();
        int tomorrowN = in.todosTomorrow == null ? 0 : in.todosTomorrow.size();
        String title = V3LayoutSpec.todoTitle(todayN, tomorrowN, in.tomorrowLabel);
        String[] list = V3LayoutSpec.pickTodos(toStringArray(in.todos), toStringArray(in.todosTomorrow));
        int dayMore = todayN > 0 ? in.todosMore : in.todosTomorrowMore;

        float size = V3LayoutSpec.LAND_TODO_PX;
        p.setTextSize(size);
        p.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
        float titleY = V3LayoutSpec.pureTitleTop() + size;   // 56+22 = 78
        c.drawText(landTruncateText(p, title, contentW), padX, titleY, p);

        // ③ 双栏分配（39B-2d）：cap 由 fit 推导（不再硬编码 10），ceil(count/2) 均分。
        int rowH = V3LayoutSpec.pureRowH();                      // 30
        int fit = V3LayoutSpec.todoFit(V3LayoutSpec.pureAvail(), rowH); // 13
        int[] sp = V3LayoutSpec.pureSplit(list.length, fit);     // cap 已退化为 fit
        // sp = {leftVisible, leftOverflow, rightVisible, rightOverflow}
        // 可见总行数（含各栏汇总行）≤6 时垂直居中，两栏共用同一 firstY 保持首行对齐。
        int leftRows = sp[0] + (sp[1] > 0 ? 1 : 0);
        int rightRows = sp[2] + (sp[3] > 0 || dayMore > 0 ? 1 : 0);
        float firstY = V3LayoutSpec.pureFirstBaseline(Math.max(leftRows, rightRows), rowH);
        float colW = V3LayoutSpec.LAND_PURE_COL_W;              // 338

        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        drawPureColumn(c, p, list, 0, sp[0], sp[1], padX, firstY, colW, rowH, 0);
        drawPureColumn(c, p, list, sp[0], sp[2], sp[3], V3LayoutSpec.pureRightX(),
                firstY, colW, rowH, dayMore);
    }

    /** 纯日程单栏绘制：visible 条 + 溢出时一行汇总。dayMore 只加在右栏，避免两栏重复计数。 */
    private static void drawPureColumn(Canvas c, Paint p, String[] list, int from, int visible,
                                       int overflow, float x, float firstY, float textW,
                                       int rowH, int dayMore) {
        for (int i = 0; i < visible && from + i < list.length; i++) {
            c.drawText(landTruncateText(p, list[from + i], textW), x, firstY + i * rowH, p);
        }
        int more = V3LayoutSpec.todosSummaryMore(overflow, dayMore);
        if (more > 0) {
            c.drawText(landTruncateText(p, "其余 " + more + " 项", textW), x,
                    firstY + visible * rowH, p);
        }
    }

    /** 横版日程：三段式标题 + 单行截断条目 + 汇总行。pure=纯日程档（全宽）。 */
    private static void drawLandscapeSchedule(Canvas c, Paint p, Input in,
                                              float x, float top, float textW,
                                              float titleH, float itemsH, int cap, boolean pure) {
        int todayN = in.todos == null ? 0 : in.todos.size();
        int tomorrowN = in.todosTomorrow == null ? 0 : in.todosTomorrow.size();
        String title = V3LayoutSpec.todoTitle(todayN, tomorrowN, in.tomorrowLabel);
        String[] list = V3LayoutSpec.pickTodos(toStringArray(in.todos), toStringArray(in.todosTomorrow));
        int dayMore = todayN > 0 ? in.todosMore : in.todosTomorrowMore;

        float size = V3LayoutSpec.LAND_TODO_PX;
        p.setTextSize(size);
        p.setTextAlign(Paint.Align.LEFT);
        p.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
        Paint.FontMetrics fm = p.getFontMetrics();
        float titleY = top + size;
        c.drawText(landTruncateText(p, title, textW), x, titleY, p);

        int rowH = Math.max(1, Math.round(size * V3LayoutSpec.TODO_LINE_SPACING)); // 30
        // fit 由可用高反推：正常档 itemsH=343 扣标题；纯日程档 fit≈13（可用 419/30）。
        int avail = Math.max(0, Math.round(itemsH - titleH - V3LayoutSpec.TODO_BOTTOM_PAD_PX
                - V3LayoutSpec.TODO_SAFETY_PX));
        int fit = V3LayoutSpec.todoFit(avail, rowH);
        int[] vo = V3LayoutSpec.todoVisibleOverflow(list.length, fit, cap);
        int visible = vo[0], overflow = vo[1];

        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        for (int i = 0; i < visible; i++) {
            float y = titleY + (i + 1) * rowH;
            c.drawText(landTruncateText(p, list[i], textW), x, y, p);
        }
        int more = V3LayoutSpec.todosSummaryMore(overflow, dayMore);
        if (more > 0) {
            c.drawText(landTruncateText(p, "其余 " + more + " 项", textW), x,
                    titleY + (visible + 1) * rowH, p);
        }
    }

    /** 横版曲线：12 采样 + 4 节点 + labelSide 避让；绘图宽≈366，线宽≥2px。 */
    private static void drawLandscapeHourly(Canvas c, Paint p, Input in,
                                            float padX, float curveTop, float leftW, float curveH,
                                            boolean dither1bit) {
        int[] temps = in.hourlyTemps;
        int[] pops = in.hourlyPops;
        if (temps == null || pops == null || temps.length < HourlySpec.SAMPLE_COUNT
                || pops.length < HourlySpec.SAMPLE_COUNT) return; // 降级：留白，不画空城计

        float chartL = padX + leftW * 0.02f;      // 38 + 7.62 = 45.62
        float chartR = padX + leftW * 0.98f;      // 38 + 373.38 = 411.38 → 绘图宽≈366
        float curveBottom = curveTop + curveH;

        float axisSize = V3LayoutSpec.LAND_AXIS_PX;
        float axisH = axisSize * 1.4f;
        boolean hidePrecip = HourlySpec.shouldHidePrecip(pops);
        // 39B-2a 降水柱选方案 B（不画）：bandH 恒 0，净绘图下探到轴标上方，全部落在 [279,489)。
        float bandH = 0f;
        float curveAreaTop = curveTop + axisH * 1.15f;
        float plotBottom = curveBottom - axisH * 1.7f;
        float plotH = Math.max(1f, plotBottom - curveAreaTop); // 净绘图≥150px（令 §三）

        // 标题「12 小时气温」
        p.setTextSize(axisSize);
        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        p.setTextAlign(Paint.Align.LEFT);
        Paint.FontMetrics fTitle = p.getFontMetrics();
        c.drawText("12 小时气温", chartL, curveTop - fTitle.ascent, p);

        int min = temps[0], max = temps[0];
        for (int i = 1; i < HourlySpec.SAMPLE_COUNT; i++) {
            if (temps[i] < min) min = temps[i];
            if (temps[i] > max) max = temps[i];
        }
        float[] xs = HourlySpec.curveXs(chartL, chartR);
        float[] sm = HourlySpec.smooth3(temps);
        float[] ys = HourlySpec.catmullRomSamples(sm, HourlySpec.SAMPLES_PER_SEGMENT);
        int segN = ys.length - 1;

        // 折线：线宽 max(2px, 0.003×S) = 2px（四阶下 1px 会断）。
        Paint line = new Paint();
        line.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(Math.max(V3LayoutSpec.CURVE_LINE_MIN_PX,
                V3LayoutSpec.LAND_H * V3LayoutSpec.CURVE_LINE_RATIO));
        line.setAntiAlias(true);
        line.setStrokeCap(Paint.Cap.ROUND);
        line.setStrokeJoin(Paint.Join.ROUND);
        for (int j = 0; j < segN; j++) {
            float x1 = chartL + (chartR - chartL) * j / segN;
            float x2 = chartL + (chartR - chartL) * (j + 1) / segN;
            c.drawLine(x1, HourlySpec.curveY(ys[j], min, max, curveAreaTop, plotBottom),
                    x2, HourlySpec.curveY(ys[j + 1], min, max, curveAreaTop, plotBottom), line);
        }

        // 4 节点：16 灰阶空心圆 / 1-bit 3×3 方块。
        Paint node = new Paint();
        node.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
        node.setAntiAlias(!dither1bit);
        if (dither1bit) {
            node.setStyle(Paint.Style.FILL);
            float half = V3LayoutSpec.NODE_SQUARE_PX / 2f;
            for (int idx : HourlySpec.NODE_INDEX) {
                float ny = HourlySpec.curveY(sm[idx], min, max, curveAreaTop, plotBottom);
                c.drawRect(xs[idx] - half, ny - half, xs[idx] + half, ny + half, node);
            }
        } else {
            node.setStyle(Paint.Style.STROKE);
            node.setStrokeWidth(V3LayoutSpec.NODE_STROKE_PX);
            for (int idx : HourlySpec.NODE_INDEX) {
                float ny = HourlySpec.curveY(sm[idx], min, max, curveAreaTop, plotBottom);
                c.drawCircle(xs[idx], ny, V3LayoutSpec.NODE_R_PX, node);
            }
        }

        // 4 节点温度标注：labelSide 避让，字号 16px，最小间距≈133px > 标注宽≈44px。
        float labelSize = V3LayoutSpec.LAND_NODE_LABEL_PX;
        p.setTextSize(labelSize);
        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        Paint.FontMetrics fNode = p.getFontMetrics();
        float labelGap = labelSize * V3LayoutSpec.LABEL_OFFSET_EM;
        for (int idx : HourlySpec.NODE_INDEX) {
            float ny = HourlySpec.curveY(sm[idx], min, max, curveAreaTop, plotBottom);
            String lab = withDegree(String.valueOf(temps[idx]));
            float tw = p.measureText(lab);
            int side = HourlySpec.labelSide(sm, idx);
            float ax = HourlySpec.labelAnchorX(xs[idx], tw, labelGap, side);
            // 39B-2a：标注右缘钳到左栏右缘 419，杜绝越界进右栏（P1 断言）。
            float leftBound = chartL - 8f, rightBound = V3LayoutSpec.LAND_LEFT_RIGHT_EDGE - 1f;
            if (side == HourlySpec.LABEL_ABOVE) {
                p.setTextAlign(Paint.Align.CENTER);
                float cxi = Math.max(leftBound + tw / 2f, Math.min(ax, rightBound - tw / 2f));
                c.drawText(lab, cxi, ny - V3LayoutSpec.NODE_TEMP_GAP_PX - fNode.descent, p);
            } else {
                boolean toRight = side == HourlySpec.LABEL_RIGHT;
                p.setTextAlign(toRight ? Paint.Align.LEFT : Paint.Align.RIGHT);
                // LEFT 对齐时右缘=ax+tw， RIGHT 对齐时右缘=ax；两者都钳到 rightBound。
                float axc = toRight ? Math.min(ax, rightBound - tw) : Math.min(ax, rightBound);
                axc = Math.max(axc, leftBound + (toRight ? 0f : tw));
                c.drawText(lab, axc, ny - labelSize * 0.25f - fNode.descent, p);
            }
        }
        p.setTextAlign(Paint.Align.LEFT);

        // 4 绝对时刻轴标（落在时间刻度分区顶部）。
        String[] labels = HourlySpec.axisLabels(in.hourlyTimes);
        p.setTextSize(axisSize);
        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        Paint.FontMetrics fAxis = p.getFontMetrics();
        float axisY = curveBottom - fAxis.descent; // 方案 B：轴标贴曲线区底，全部落在 [279,489)
        for (int i = 0; i < HourlySpec.AXIS_INDEX.length; i++) {
            if (TextUtils.isEmpty(labels[i])) continue;
            p.setTextAlign(Paint.Align.CENTER);
            c.drawText(labels[i], xs[HourlySpec.AXIS_INDEX[i]], axisY, p);
        }
        p.setTextAlign(Paint.Align.LEFT);
        // 39B-2a 降水柱选方案 B：不画（横版省略次要信息，避免压掉净绘图高度）。
        // maxPop/hidePrecip 保留仅用于降级语义，不再产生任何像素。
    }

    /** 横版日程单行截断：按像素宽，保留前 N-1 字 + '…'（与 V3LayoutSpec.landTruncate 同源）。 */
    private static String landTruncateText(Paint p, String s, float maxW) {
        if (TextUtils.isEmpty(s)) return "";
        if (maxW <= 0) return "";
        if (p.measureText(s) <= maxW) return s;
        int n = p.breakText(s, true, maxW, null);
        if (n <= 0) return "…";
        if (n >= s.length()) return s;
        return s.substring(0, n - 1) + "…";
    }

    /** 横版角标：右下 cere-hy，0x80，逐字 +0.15em 字距。 */
    private static void drawLandscapeBrand(Canvas c, Paint p, float x, float bottomY, float size) {
        String brand = V3LayoutSpec.BRAND;
        p.setTextSize(size);
        p.setColor(gray(V3LayoutSpec.GRAY_DIVIDER));
        p.setTextAlign(Paint.Align.LEFT);
        float step = size * (1f + V3LayoutSpec.BRAND_TRACKING_EM);
        for (int i = 0; i < brand.length(); i++) {
            c.drawText(String.valueOf(brand.charAt(i)), x + i * step, bottomY, p);
        }
    }


    /* ============================ v3 绘制辅助 ============================ */

    /** 灰阶常量转 ARGB（四档均为不透明灰）。 */
    private static int gray(int g) { return 0xFF000000 | (g << 16) | (g << 8) | g; }

    /** .22：城市缺失（空 / 旧占位 "--"）走「获取失败」口径，不留裸 --。 */
    private static String safeCity(String s) {
        return TextUtils.isEmpty(s) || "--".equals(s) ? "城市获取失败" : s;
    }

    private static String join(String a, String b) {
        if (TextUtils.isEmpty(a) && TextUtils.isEmpty(b)) return "";
        if (TextUtils.isEmpty(a)) return b;
        if (TextUtils.isEmpty(b)) return a;
        return a + "  " + b;
    }

    /** 带省略号的单行绘制，返回下一行建议 top。 */
    private static float line(Canvas c, Paint p, String text, float x, float top,
                              Paint.Align align, float spacing, float maxW) {
        String s = fit(p, text, maxW);
        p.setTextAlign(align);
        Paint.FontMetrics fm = p.getFontMetrics();
        c.drawText(s, x, top - fm.ascent, p);
        return top + (fm.descent - fm.ascent) * spacing;
    }

    private static String fit(Paint p, String s, float maxW) {
        if (TextUtils.isEmpty(s)) return "";
        if (maxW <= 0 || p.measureText(s) <= maxW) return s;
        int n = p.breakText(s, true, maxW, null);
        if (n <= 0) return "";
        if (n >= s.length()) return s;
        return s.substring(0, n - 1) + "…";
    }

    /** 顶带：左日期+星期（主黑），右城市（次灰 0x40），底部贴分区线。 */
    private static void drawTop(Canvas c, Paint p, String dateWeek, String city,
                                float padX, float padY, float topBottom,
                                float size, float contentW) {
        p.setTextSize(size);
        p.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
        float y = padY + size;
        line(c, p, dateWeek, padX, y, Paint.Align.LEFT, 1.0f, contentW * 0.62f);
        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        line(c, p, city, padX + contentW, y, Paint.Align.RIGHT, 1.0f, contentW * 0.38f);
    }

    /**
     * .27 v4 温度区三层结构：
     *   ① 高低温主数字（高温大字 / 低温降档）+ 天气文字；now.temp 删除出场资格。
     *   ② 12h 气温曲线：标题 + 0x00 折线 + 圆点 + 4 个绝对时刻。
     *   ③ 降水概率柱：标题 + pop 柱条（0x40/0x80），与曲线共享横轴、贴底。
     * 降级：hourly 缺失/字段不足 → 只画 ① + 图标，主图照出（与 B1 同原则）。
     */
    private static void drawTemp(Canvas c, Paint p, Input in,
                                 float padX, float topBottom, float tempBottom,
                                 float numSize, float subSize, float contentW, float S,
                                 boolean dither1bit) {
        float zoneH = tempBottom - topBottom;
        boolean hasHiLo = !TextUtils.isEmpty(in.tempHi) && !TextUtils.isEmpty(in.tempLo);
        boolean hasHourly = in.hourlyTemps != null && in.hourlyPops != null
                && in.hourlyTemps.length >= HourlySpec.SAMPLE_COUNT
                && in.hourlyPops.length >= HourlySpec.SAMPLE_COUNT;

        /* ---------- 层①：高低温主数字 + 天气文字 ---------- */
        p.setTextAlign(Paint.Align.LEFT);
        if (!hasHiLo) {
            // 无高低温（天气整体失败）：v4 不再用 now.temp 顶替，直接显降级文案。
            p.setTextSize(subSize * 1.4f);
            p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
            Paint.FontMetrics fm = p.getFontMetrics();
            c.drawText("天气获取失败", padX,
                    topBottom + zoneH * V3LayoutSpec.MAIN_NUM_RATIO * 0.62f - fm.ascent, p);
        } else {
            float layer1H = zoneH * V3LayoutSpec.MAIN_NUM_RATIO;
            float hiSize = numSize * V3LayoutSpec.HI_SIZE_RATIO;
            float loSize = numSize * V3LayoutSpec.LO_SIZE_RATIO;
            // 高温大字：主黑 0x00
            p.setTextSize(hiSize);
            p.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
            Paint.FontMetrics fHi = p.getFontMetrics();
            // baseline = 顶部 - ascent（ascent 为负），使大字墨迹顶部贴在 topBottom，
            // 不把数字整体压低到层② 边界（旧算法 topBottom+hiSize-ascent 会多降一个字号高）。
            float hiBaseline = topBottom - fHi.ascent;
            String hiText = fit(p, withDegree(in.tempHi), contentW * 0.50f);
            c.drawText(hiText, padX, hiBaseline, p);
            float hiRight = padX + p.measureText(hiText);

            // 低温降一档：次灰 0x40，接在高温右缘之后，显式 gap（复用次行 gap 标量）。
            p.setTextSize(loSize);
            p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
            Paint.FontMetrics fLo = p.getFontMetrics();
            float loX = V3LayoutSpec.concatX(hiRight, 0f, V3LayoutSpec.sublineGap(loSize) * 0.6f);
            float loBaseline = hiBaseline - (hiSize - loSize) * 0.16f; // 低温略降、近基线
            String loText = fit(p, withDegree(in.tempLo),
                    Math.max(0f, padX + contentW * 0.60f - loX));
            if (!loText.isEmpty()) c.drawText(loText, loX, loBaseline, p);

            // 天气文字：次灰，紧贴高温数字下缘，留在层① 内部（不与层② 曲线标题撞位）。
            // 用 sublineTop 固定语义（返回 top → drawText 传 baseline = top - ascent）。
            if (!TextUtils.isEmpty(in.weatherText)) {
                p.setTextSize(subSize);
                p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
                Paint.FontMetrics fSub = p.getFontMetrics();
                float subTop = V3LayoutSpec.sublineTop(
                        hiBaseline + fHi.descent, hiSize, subSize); // 返回 top
                float subY = subTop - fSub.ascent;                  // 传参 baseline
                c.drawText(fit(p, in.weatherText, contentW * 0.50f), padX, subY, p);
            }
            // 断网缓存时标注观测日期（沿用旧语义），次灰小字，贴层① 右。
            if (in.usedCache && !TextUtils.isEmpty(in.obsDate)) {
                p.setTextSize(subSize * V3LayoutSpec.AXIS_LABEL_RATIO);
                p.setColor(gray(V3LayoutSpec.GRAY_DIVIDER));
                Paint.FontMetrics fObs = p.getFontMetrics();
                c.drawText(fit(p, in.obsDate, contentW * 0.30f),
                        padX + contentW - p.measureText(in.obsDate),
                        subTopOf(layer1H, topBottom) - fObs.ascent, p);
            }
        }

        // 右上小图标（v4 缩小让位三层结构）
        // .28 双通道：主通道按和风原始 code，兜底按 text 关键字；未知 code 不再回退成云。
        int code = parseIntCode(in.icon);
        // .31 O-14：带本地小时判昼夜；hour=-1（未知）时不改写，旧行为不变。
        String iconName = MeteoIconPaths.resolveIconName(code, in.weatherText, in.hour);
        if (iconName != null) {
            float iconSize = zoneH * V3LayoutSpec.ICON_V4_RATIO;
            drawMeteoIcon(c, iconName,
                    padX + contentW - iconSize, topBottom + zoneH * 0.02f,
                    iconSize, V3LayoutSpec.GRAY_PRIMARY);
        }

        /* ---------- 层②③：曲线 + 降水柱（仅有逐时数据时画；否则留白=降级）---------- */
        if (hasHourly) {
            float curveTop = topBottom + zoneH * V3LayoutSpec.MAIN_NUM_RATIO;
            // .28：曲线+柱共用一段「趋势区」高度 = 温度区剩余全部（MAIN_NUM_RATIO 之外）。
            // 降水整块隐藏时这段全给曲线（底锚到分区底），有降水时底部切 18% 专用柱带。
            float trendH = zoneH * (1f - V3LayoutSpec.MAIN_NUM_RATIO);
            drawHourly(c, p, in, padX, curveTop, trendH, contentW, S, subSize, dither1bit);
        }
    }

    /** 层① 底部参考 y（供缓存观测日期定位）。 */
    private static float subTopOf(float layer1H, float topBottom) {
        return topBottom + layer1H;
    }

    /**
     * .28 层②③「趋势条」：一条单调三次插值曲线 + 4 节点 + 4 温度数字 + 4 绝对时刻，
     * 加可选的降水概率柱专用带。彻底去图表化——无网格、无 y 轴刻度、无面积填充、无图例。
     *
     * 空间隔离：曲线区底部预留 BAR_BAND_RATIO(18%) 专用带只给柱条，曲线不下探，两者永不重叠。
     * 整块隐藏：maxPop==0/字段缺失 → 不画柱标题与柱区，这段高度全回填给曲线（底锚分区底），
     *            杜绝「只有标题没有柱」的空城计。
     * 取点/映射/插值纯逻辑均由 HourlySpec 保证，宿主断言覆盖；此处只做 Canvas 落笔。
     */
    private static void drawHourly(Canvas c, Paint p, Input in,
                                   float padX, float curveTop, float trendH,
                                   float contentW, float S, float subSize, boolean dither1bit) {
        int[] temps = in.hourlyTemps;
        int[] pops = in.hourlyPops;
        float chartL = padX + contentW * 0.02f;   // 首末节点不贴边
        float chartR = padX + contentW * 0.98f;
        float trendBottom = curveTop + trendH;    // 分区底

        float axisSize = subSize * V3LayoutSpec.AXIS_LABEL_RATIO;
        float axisH = axisSize * 1.4f;            // 标题行/轴标行高度
        boolean hidePrecip = HourlySpec.shouldHidePrecip(pops);
        int maxPop = HourlySpec.maxPop(pops);

        /* ---- 纵向分配 ---- */
        // 柱带只在有降水时切出，曲线 plotBottom 上抬让开；隐藏时 plotBottom 落到分区底（回填）。
        float bandH = hidePrecip ? 0f : trendH * V3LayoutSpec.BAR_BAND_RATIO;
        float curveAreaTop = curveTop + axisH * 1.1f;          // 标题之下的绘图起点
        // 轴标与柱标题各占一行：有柱时把曲线底再上抬，留出 axisH*1.7 的间隙
        // （上半放 4 时刻轴标、下半贴柱带顶放降水标题），两者不再叠压；无柱时底锚分区底。
        float plotBottom = trendBottom - bandH - axisH * (hidePrecip ? 0.9f : 1.7f);
        float curvePlotH = plotBottom - curveAreaTop;
        if (curvePlotH < 1f) curvePlotH = 1f;

        /* ---- ① 标题（次灰小字，不带「未来」）---- */
        p.setTextAlign(Paint.Align.LEFT);
        p.setTextSize(axisSize);
        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        Paint.FontMetrics fTitle = p.getFontMetrics();
        c.drawText("12 小时气温", chartL, curveTop - fTitle.ascent, p);

        /* ---- ② .29 曲线光顺 ----
         * 先对 12 原值做三点轻平滑（端点固定），再 Catmull-Rom 每段 12 点采样 + 逐段钳制：
         * 圆滑、无单调插值的出峰斜率突变/同值水平平台，且绝不越过相邻两点造假峰谷。
         * 只改画线路径；节点与温度标注仍取原始 temps，min/max 也用原值（平滑值域⊆原值域，不越界）。 */
        int min = temps[0], max = temps[0];
        for (int i = 1; i < HourlySpec.SAMPLE_COUNT; i++) {
            if (temps[i] < min) min = temps[i];
            if (temps[i] > max) max = temps[i];
        }
        float[] xs = HourlySpec.curveXs(chartL, chartR);
        float[] sm = HourlySpec.smooth3(temps);
        float[] sampleYs = HourlySpec.catmullRomSamples(sm, HourlySpec.SAMPLES_PER_SEGMENT);
        int segN = sampleYs.length - 1;

        Paint line = new Paint();
        line.setColor(gray(V3LayoutSpec.GRAY_PRIMARY)); // 线 0x00
        line.setStyle(Paint.Style.STROKE);
        line.setStrokeWidth(Math.max(V3LayoutSpec.CURVE_LINE_MIN_PX,
                S * V3LayoutSpec.CURVE_LINE_RATIO));
        line.setAntiAlias(true);
        line.setStrokeCap(Paint.Cap.ROUND);
        line.setStrokeJoin(Paint.Join.ROUND);
        for (int j = 0; j + 1 <= segN; j++) {
            float x1 = chartL + (chartR - chartL) * j / segN;
            float x2 = chartL + (chartR - chartL) * (j + 1) / segN;
            float y1 = HourlySpec.curveY(sampleYs[j], min, max, curveAreaTop, plotBottom);
            float y2 = HourlySpec.curveY(sampleYs[j + 1], min, max, curveAreaTop, plotBottom);
            c.drawLine(x1, y1, x2, y2, line);
        }

        /* ---- ③ 4 个节点：16 灰阶空心圆(r=5,描边1.5px) / 1-bit 3×3 实心方块 ----
         * .30 节点贴线：节点 y 用平滑值 sm[idx] 的 curveY，与折线采样同一口径同一点位，
         * 杜绝「节点在 temps[i]、线在 s[i]」的偏离；标注数字仍显原始实况 temps[idx]。 */
        Paint node = new Paint();
        node.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
        node.setAntiAlias(!dither1bit);
        if (dither1bit) {
            node.setStyle(Paint.Style.FILL);
            float half = V3LayoutSpec.NODE_SQUARE_PX / 2f;
            for (int idx : HourlySpec.NODE_INDEX) {
                float nx = xs[idx];
                float ny = HourlySpec.curveY(sm[idx], min, max, curveAreaTop, plotBottom);
                c.drawRect(nx - half, ny - half, nx + half, ny + half, node);
            }
        } else {
            node.setStyle(Paint.Style.STROKE);
            node.setStrokeWidth(V3LayoutSpec.NODE_STROKE_PX);
            for (int idx : HourlySpec.NODE_INDEX) {
                float nx = xs[idx];
                float ny = HourlySpec.curveY(sm[idx], min, max, curveAreaTop, plotBottom);
                c.drawCircle(nx, ny, V3LayoutSpec.NODE_R_PX, node);
            }
        }

        /* ---- ④ 4 节点温度标注：.30 按局部走势避让，数字仍是原始实况 temps[idx] ----
         * 上方(极值)居中 / 下行段放右侧 / 上行段放左侧；偏移 0.5×标注字号，
         * 标签盒与相邻两段折线无交叠（判据由 HourlySpec 纯函数 + 宿主断言保证）。 */
        float labelSize = S * V3LayoutSpec.NODE_TEMP_RATIO;
        p.setTextSize(labelSize);
        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        Paint.FontMetrics fNode = p.getFontMetrics();
        float labelGap = labelSize * V3LayoutSpec.LABEL_OFFSET_EM; // 0.5×字号
        for (int idx : HourlySpec.NODE_INDEX) {
            float nx = xs[idx];
            float ny = HourlySpec.curveY(sm[idx], min, max, curveAreaTop, plotBottom);
            String label = withDegree(String.valueOf(temps[idx]));
            float textW = p.measureText(label);
            int side = HourlySpec.labelSide(sm, idx);
            if (side == HourlySpec.LABEL_ABOVE) {
                p.setTextAlign(Paint.Align.CENTER);
                float ax = HourlySpec.labelAnchorX(nx, textW, labelGap, side);
                c.drawText(label, ax, ny - V3LayoutSpec.NODE_TEMP_GAP_PX - fNode.descent, p);
            } else {
                // 放右侧→左对齐（文字向右展开）；放左侧→右对齐（文字向左展开）
                p.setTextAlign(side == HourlySpec.LABEL_RIGHT
                        ? Paint.Align.LEFT : Paint.Align.RIGHT);
                float ax = HourlySpec.labelAnchorX(nx, textW, labelGap, side);
                // 侧向放置时与节点同高略上提，避免压在线上；上方仍留半个行高
                float ay = ny - labelSize * 0.25f - fNode.descent;
                c.drawText(label, ax, ay, p);
            }
        }
        p.setTextAlign(Paint.Align.LEFT);

        /* ---- ⑤ 4 个绝对时刻轴标（0x40 灰）---- */
        String[] labels = HourlySpec.axisLabels(in.hourlyTimes);
        p.setTextSize(axisSize);
        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        Paint.FontMetrics fAxis = p.getFontMetrics();
        // .28 空间隔离：有柱时轴标落在 plotBottom 与 bandTop 之间的间隙，柱带标题另起一行、
        // 贴 bandTop 下方——两者不同高，杜绝「23」与「降水概率·峰值」叠压。
        float axisY = hidePrecip ? trendBottom - fAxis.descent
                : plotBottom + axisSize * 1.15f - fAxis.descent;
        for (int i = 0; i < HourlySpec.AXIS_INDEX.length; i++) {
            if (TextUtils.isEmpty(labels[i])) continue;
            float lx = xs[HourlySpec.AXIS_INDEX[i]];
            p.setTextAlign(Paint.Align.CENTER);
            c.drawText(labels[i], lx, axisY, p);
        }
        p.setTextAlign(Paint.Align.LEFT);

        /* ---- ⑥ 降水概率柱专用带（仅 maxPop>0 时画，否则整块隐藏）----
         * 带内再切两行：标题行贴带顶，柱条只在标题之下的净区贴底生长。
         * 标题/轴标/柱三者纵向分离，杜绝「23」与「降水概率·峰值」叠压。 */
        if (!hidePrecip) {
            float bandTop = trendBottom - bandH;
            float titleSize = axisSize * 0.9f;
            String pTitle = HourlySpec.precipTitle(maxPop); // 「降水概率 · 峰值 N%」
            p.setTextSize(titleSize);
            p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
            Paint.FontMetrics fBarTitle = p.getFontMetrics();
            float titleBaseline = bandTop - fBarTitle.ascent; // 文字顶部贴带顶
            c.drawText(pTitle, chartL, titleBaseline, p);

            float titleLineH = titleSize * 1.15f;            // 标题占带内一行
            float barAreaTop = bandTop + titleLineH;
            float barAreaH = Math.max(0f, trendBottom - barAreaTop); // 柱净区（贴底）
            float barBase = trendBottom;
            float barMax = barAreaH;                         // 柱只在标题之下生长，不碰标题
            float barW = (chartR - chartL) / HourlySpec.SAMPLE_COUNT * V3LayoutSpec.BAR_WIDTH_RATIO;
            Paint bar = new Paint();
            bar.setStyle(Paint.Style.FILL);
            for (int i = 0; i < HourlySpec.SAMPLE_COUNT; i++) {
                float h = HourlySpec.visibleBarHeight(pops[i], barMax, V3LayoutSpec.BAR_MIN_H_PX);
                if (h <= 0f) continue;
                bar.setColor(gray(HourlySpec.precipGray(pops[i])));
                c.drawRect(xs[i] - barW / 2f, barBase - h, xs[i] + barW / 2f, barBase, bar);
            }
        }
    }

    /** 待办区：三段式标题 + 最多 3 条，超出末行「其余 N 项」。 */
    private static void drawTodos(Canvas c, Paint p, Input in,
                                  float padX, float tempBottom, float todoBottom,
                                  float size, float contentW, boolean pureSchedule) {
        int todayN = in.todos == null ? 0 : in.todos.size();
        int tomorrowN = in.todosTomorrow == null ? 0 : in.todosTomorrow.size();
        // .23：标题按日顺延，明日有事项时带「M-D 周X」日期标签。
        String title = V3LayoutSpec.todoTitle(todayN, tomorrowN, in.tomorrowLabel);
        String[] list = V3LayoutSpec.pickTodos(
                toStringArray(in.todos), toStringArray(in.todosTomorrow));
        // .23：more 取「实际显示的那一天」的超出数，避免今日/明日串加。
        int dayMore = todayN > 0 ? in.todosMore : in.todosTomorrowMore;

        float zoneH = todoBottom - tempBottom;
        p.setTextAlign(Paint.Align.LEFT);
        p.setTextSize(size);
        p.setColor(gray(V3LayoutSpec.GRAY_PRIMARY));
        Paint.FontMetrics fm = p.getFontMetrics();
        float titleY = tempBottom + size - fm.ascent;
        // O-10：所有动态文本统一过 fit，超宽截断为「…」，右缘不越 width-padX。
        c.drawText(fit(p, title, contentW), padX, titleY, p);

        // .31a：行数由可用高度反推（替换写死的 TODO_MAX=3）。整数像素口径，与宿主判据同源。
        // 标题 titleY 固定、行向下生长；可见数封顶 8，末行留「其余 N 项」，不越区块底。
        int zoneHPx = Math.max(0, Math.round(zoneH));
        int titleHPx = Math.max(1, Math.round(size)); // 标题行高 = 字号
        int rowHPx = Math.max(1, Math.round(size * V3LayoutSpec.TODO_LINE_SPACING));
        int[] layout = V3LayoutSpec.todoLayout(zoneHPx, titleHPx, 0,
                V3LayoutSpec.TODO_BOTTOM_PAD_PX, V3LayoutSpec.TODO_SAFETY_PX,
                rowHPx, list.length, V3LayoutSpec.TODO_VISIBLE_CAP);
        int visible = layout[1];
        int overflow = layout[2];
        float lineH = rowHPx;
        p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
        for (int i = 0; i < visible; i++) {
            float y = titleY + (i + 1) * lineH;
            c.drawText(fit(p, list[i], contentW), padX, y, p);
        }
        // 000-39A-2 第4项：公式提取为 V3LayoutSpec 纯函数供宿主断言（逐字等价，绘制零变化）。
        int more = V3LayoutSpec.todosSummaryMore(overflow, dayMore);
        if (more > 0) {
            p.setColor(gray(V3LayoutSpec.GRAY_SECOND));
            c.drawText(fit(p, "其余 " + more + " 项", contentW), padX,
                    titleY + (visible + 1) * lineH, p);
        }
    }

    /** 底带：右下角 cere-hy 角标（0x80，字距 +0.15em，字号 ≤ 2.6% S）。 */
    private static void drawBrand(Canvas c, Paint p, float padX, float bottomY,
                                  float contentW, float shortSide) {
        String brand = V3LayoutSpec.BRAND;
        p.setTextSize(V3LayoutSpec.brandSize(shortSide)); // 字号 ≤ 2.6% S
        p.setColor(gray(V3LayoutSpec.GRAY_DIVIDER));
        p.setTextAlign(Paint.Align.RIGHT);
        // 字距 +0.15em：逐字绘制累加字宽
        float em = p.getTextSize();
        float step = em * (1f + V3LayoutSpec.BRAND_TRACKING_EM);
        float total = brand.length() * step;
        float x = padX + contentW - total;
        p.setTextAlign(Paint.Align.LEFT);
        for (int i = 0; i < brand.length(); i++) {
            c.drawText(String.valueOf(brand.charAt(i)), x + i * step, bottomY, p);
        }
    }

    /** 用 Meteocons 官方折线数据绘制图标（描边统一 GRAY_PRIMARY，viewBox 0..64 等比缩放）。 */
    private static void drawMeteoIcon(Canvas c, String name, float left, float top,
                                      float size, int color) {
        List<MeteoIconPaths.Stroke> strokes = MeteoIconPaths.strokes(name);
        if (strokes.isEmpty()) return;
        Paint ip = new Paint();
        ip.setColor(gray(color));
        ip.setStyle(Paint.Style.STROKE);
        ip.setStrokeWidth(Math.max(1.5f, size * 0.045f));
        ip.setAntiAlias(true);
        ip.setStrokeCap(Paint.Cap.ROUND);
        ip.setStrokeJoin(Paint.Join.ROUND);
        float scale = size / 64f;
        for (MeteoIconPaths.Stroke st : strokes) {
            float[] pts = st.pts;
            for (int i = 0; i + 3 < pts.length; i += 2) {
                c.drawLine(left + pts[i] * scale, top + pts[i + 1] * scale,
                        left + pts[i + 2] * scale, top + pts[i + 3] * scale, ip);
            }
        }
    }

    private static String[] toStringArray(List<Todo> list) {
        if (list == null || list.isEmpty()) return new String[0];
        String[] out = new String[list.size()];
        for (int i = 0; i < list.size(); i++) {
            Todo t = list.get(i);
            if (t == null) { out[i] = ""; continue; }
            String s = TextUtils.isEmpty(t.time) ? "" : t.time;
            out[i] = TextUtils.isEmpty(t.title) ? s : (s.isEmpty() ? t.title : s + " " + t.title);
        }
        return out;
    }

    private static int parseIntCode(String icon) {
        if (TextUtils.isEmpty(icon)) return -1;
        String s = icon.trim();
        try { return Integer.parseInt(s); } catch (NumberFormatException e) { return -1; }
    }

    private static String withDegree(String s) {
        if (TextUtils.isEmpty(s)) return s;
        String t = s.trim();
        return t.matches("-?\\d+(\\.\\d+)?") ? t + "°" : s;
    }
}
