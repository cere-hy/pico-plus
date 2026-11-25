/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：32批 v4 版面的 JVM 预览工具（不进 APK）。
 * 读取与 WallpaperRenderer 相同的 V3LayoutSpec 常量、HourlySpec 取点口径与 MeteoIconPaths 数据，
 * 用 AWT 按同一几何画一张样图，供出件前先确认版式。
 * 说明：真机 P9 走 WallpaperRenderer(Canvas) 与推送逐字节一致；本工具只是常量的可视化，
 *       字体用 Noto CJK 近似，最终字形/灰阶/P9 与推送 pngSha8 以真机为准。
 */
import com.cere.readpico.wallpaper.V3LayoutSpec;
import com.cere.readpico.wallpaper.HourlySpec;
import com.cere.readpico.wallpaper.MeteoIconPaths;

import java.awt.*;
import java.awt.image.BufferedImage;
import java.io.File;
import javax.imageio.ImageIO;

public class V3Preview {
    static final int W = 684, H = 1216;

    static int gray(int g) { return (g << 16) | (g << 8) | g; }

    public static void main(String[] args) throws Exception {
        String out = args.length > 0 ? args[0] : "/workspace/v3-preview.png";
        boolean fail = args.length > 1 && "fail".equals(args[1]); // fail=故障态样张
        int hour = -1; // .31 O-14：可选第三参=本地小时（0..23）出昼夜样张；缺省未知
        if (args.length > 2) { try { hour = Integer.parseInt(args[2]); } catch (NumberFormatException ignored) {} }
        // .31a：可选第四参 todos=N 生成 N 条递增时间样本，满档验证自适应行数（O-18）。
        int todosN = 0;
        if (args.length > 3) { try { todosN = Integer.parseInt(args[3]); } catch (NumberFormatException ignored) {} }

        String date = "2026-11-24", weekday = "周二", city = "杨浦";
        String hi = "18", lo = "4", weather = "晴";
        String[] todos;
        if (todosN > 0) {
            todos = new String[todosN];
            for (int i = 0; i < todosN; i++) {
                int hh = 8 + i, mm = (i * 7) % 60;
                todos[i] = String.format("%02d:%02d  事项%02d", hh % 24, mm, i + 1);
            }
        } else {
            todos = new String[]{"13:30  做费用", "16:30  明天签约"};
        }
        int code = 100; // 晴
        // v4：12 整点温度/降水概率样张（首时刻 23 点，跨日到次日）
        int[] temps = {14,13,12,11,10,10,11,13,16,18,17,15};
        int[] pops  = {10,10,20,30,40,60,80,50,20,10,0,0};
        String[] times = new String[12];
        for (int i = 0; i < 12; i++) {
            int hh = (23 + i) % 24;
            String day = (23 + i) < 24 ? "2026-11-24" : "2026-11-25";
            times[i] = day + "T" + (hh < 10 ? "0" + hh : hh) + ":00+08:00";
        }

        BufferedImage img = new BufferedImage(W, H, BufferedImage.TYPE_INT_RGB);
        Graphics2D g = img.createGraphics();
        g.setRenderingHint(RenderingHints.KEY_ANTIALIASING, RenderingHints.VALUE_ANTIALIAS_ON);
        g.setColor(new Color(gray(V3LayoutSpec.GRAY_BG)));
        g.fillRect(0, 0, W, H);

        final float S = Math.min(W, H);
        final float padX = S * V3LayoutSpec.MARGIN_X;
        final float padY = S * V3LayoutSpec.MARGIN_Y;
        final float contentW = W - 2f * padX;
        // .31：fail(纯日程)样张走 12/12/74/8，正常档走 12/50/30/8。
        final float[] ratios = V3LayoutSpec.ratios(fail);
        final float topH = H * ratios[0];
        final float tempH = H * ratios[1];
        final float todoH = H * ratios[2];
        final float topBottom = padY + topH;
        final float tempBottom = topBottom + tempH;
        final float topSize = S * V3LayoutSpec.TOP_SIZE;
        final float tempNumSize = S * V3LayoutSpec.TEMP_NUM_SIZE;
        final float tempSubSize = S * V3LayoutSpec.TEMP_SUB_SIZE;
        final float todoSize = S * V3LayoutSpec.TODO_SIZE;

        Font cjk = new Font("Noto Sans CJK SC", Font.PLAIN, 24);
        g.setFont(cjk);

        // 顶带 12%
        g.setFont(cjk.deriveFont(topSize));
        g.setColor(new Color(gray(V3LayoutSpec.GRAY_PRIMARY)));
        g.drawString(date + "  " + weekday, padX, padY + topSize);
        g.setColor(new Color(gray(V3LayoutSpec.GRAY_SECOND)));
        float cw = (float) g.getFontMetrics().stringWidth(city);
        g.drawString(city, padX + contentW - cw, padY + topSize);

        // 温度区 46%：三层
        float zoneH = tempBottom - topBottom;
        float layer1H = zoneH * V3LayoutSpec.MAIN_NUM_RATIO;
        if (fail) {
            g.setFont(cjk.deriveFont(tempSubSize * 1.4f));
            g.setColor(new Color(gray(V3LayoutSpec.GRAY_SECOND)));
            g.drawString("天气获取失败", padX, topBottom + layer1H * 0.62f);
        } else {
            // 层①：高低温主数字（高温大字 / 低温降档），now.temp 不出现
            float hiSize = tempNumSize * V3LayoutSpec.HI_SIZE_RATIO;
            float loSize = tempNumSize * V3LayoutSpec.LO_SIZE_RATIO;
            g.setFont(cjk.deriveFont(hiSize));
            g.setColor(new Color(gray(V3LayoutSpec.GRAY_PRIMARY)));
            g.drawString(hi + "°", padX, topBottom + hiSize);
            float hiW = (float) g.getFontMetrics().stringWidth(hi + "°");
            g.setFont(cjk.deriveFont(loSize));
            g.setColor(new Color(gray(V3LayoutSpec.GRAY_SECOND)));
            g.drawString(lo + "°", padX + hiW + tempSubSize * 0.8f * 0.6f, topBottom + hiSize);
            // 天气文字紧贴高温大字下缘，留在层① 内，不与层② 曲线标题撞位
            g.setFont(cjk.deriveFont(tempSubSize));
            g.setColor(new Color(gray(V3LayoutSpec.GRAY_SECOND)));
            float weatherTop = V3LayoutSpec.sublineTop(topBottom + hiSize, hiSize, tempSubSize);
            g.drawString(weather, padX, weatherTop + tempSubSize * 0.8f);

            // .28 层②③：趋势条（单调三次插值 + 4 节点 + 4 温度标注 + 可选降水柱带）
            float curveTop = topBottom + layer1H;
            float trendH = zoneH * (1f - V3LayoutSpec.MAIN_NUM_RATIO);
            float trendBottom = curveTop + trendH;
            float chartL = padX + contentW * 0.02f, chartR = padX + contentW * 0.98f;
            float axisLabelSize = tempSubSize * V3LayoutSpec.AXIS_LABEL_RATIO;
            float axisH = axisLabelSize * 1.4f;
            boolean hidePrecip = HourlySpec.shouldHidePrecip(pops);
            int maxPop = HourlySpec.maxPop(pops);
            float bandH = hidePrecip ? 0f : trendH * V3LayoutSpec.BAR_BAND_RATIO;
            float curveAreaTop = curveTop + axisH * 1.1f;
            float plotBottom = trendBottom - bandH - axisH * (hidePrecip ? 0.9f : 1.7f);

            g.setFont(cjk.deriveFont(axisLabelSize));
            g.setColor(new Color(gray(V3LayoutSpec.GRAY_SECOND)));
            g.drawString("12 小时气温", chartL, curveTop + axisLabelSize);

            int min = temps[0], max = temps[0];
            for (int t : temps) { if (t < min) min = t; if (t > max) max = t; }
            float[] xs = HourlySpec.curveXs(chartL, chartR);
            // .29：三点轻平滑 → Catmull-Rom 每段 12 点 + 逐段钳制（节点/标注仍用原始 temps）
            float[] sm = HourlySpec.smooth3(temps);
            float[] interp = HourlySpec.catmullRomSamples(sm, HourlySpec.SAMPLES_PER_SEGMENT);
            int segN = interp.length - 1;
            // Catmull-Rom 光顺曲线（线宽 max(2, 0.003×S)）
            g.setColor(new Color(gray(V3LayoutSpec.GRAY_PRIMARY)));
            g.setStroke(new BasicStroke(Math.max(V3LayoutSpec.CURVE_LINE_MIN_PX,
                    S * V3LayoutSpec.CURVE_LINE_RATIO),
                    BasicStroke.CAP_ROUND, BasicStroke.JOIN_ROUND));
            for (int j = 0; j < segN; j++) {
                float x1 = chartL + (chartR - chartL) * j / segN;
                float x2 = chartL + (chartR - chartL) * (j+1) / segN;
                g.drawLine(Math.round(x1), Math.round(HourlySpec.curveY(interp[j], min, max, curveAreaTop, plotBottom)),
                        Math.round(x2), Math.round(HourlySpec.curveY(interp[j+1], min, max, curveAreaTop, plotBottom)));
            }
            // 4 节点：.30 节点贴线——y 用平滑值 sm[idx]（与折线同口径），数字仍显原始 temps
            g.setStroke(new BasicStroke(V3LayoutSpec.NODE_STROKE_PX));
            for (int idx : HourlySpec.NODE_INDEX) {
                float y = HourlySpec.curveY(sm[idx], min, max, curveAreaTop, plotBottom);
                g.drawOval(Math.round(xs[idx] - V3LayoutSpec.NODE_R_PX),
                        Math.round(y - V3LayoutSpec.NODE_R_PX),
                        Math.round(2*V3LayoutSpec.NODE_R_PX), Math.round(2*V3LayoutSpec.NODE_R_PX));
            }
            // 4 节点温度标注：.30 按走势避让（上方/右/左），偏移 0.5×字号，数字是原始实况
            float labelSize = S * V3LayoutSpec.NODE_TEMP_RATIO;
            g.setFont(cjk.deriveFont(labelSize));
            g.setColor(new Color(gray(V3LayoutSpec.GRAY_SECOND)));
            float labelGap = labelSize * V3LayoutSpec.LABEL_OFFSET_EM;
            java.awt.FontMetrics fmN = g.getFontMetrics();
            for (int idx : HourlySpec.NODE_INDEX) {
                float y = HourlySpec.curveY(sm[idx], min, max, curveAreaTop, plotBottom);
                String lab = temps[idx] + "°";
                int tw = fmN.stringWidth(lab);
                int side = HourlySpec.labelSide(sm, idx);
                float ax = HourlySpec.labelAnchorX(xs[idx], tw, labelGap, side);
                int drawX, drawY;
                if (side == HourlySpec.LABEL_ABOVE) {
                    drawX = Math.round(ax - tw/2f);
                    drawY = Math.round(y - V3LayoutSpec.NODE_TEMP_GAP_PX);
                } else if (side == HourlySpec.LABEL_RIGHT) {
                    drawX = Math.round(ax);
                    drawY = Math.round(y - labelSize * 0.25f);
                } else {
                    drawX = Math.round(ax - tw);
                    drawY = Math.round(y - labelSize * 0.25f);
                }
                g.drawString(lab, drawX, drawY);
            }
            // 4 绝对时刻轴标
            String[] labels = HourlySpec.axisLabels(times);
            g.setFont(cjk.deriveFont(axisLabelSize));
            g.setColor(new Color(gray(V3LayoutSpec.GRAY_SECOND)));
            float axisY = hidePrecip ? trendBottom - g.getFontMetrics().getDescent()
                    : plotBottom + axisLabelSize * 1.15f - g.getFontMetrics().getDescent();
            for (int i = 0; i < HourlySpec.AXIS_INDEX.length; i++) {
                if (labels[i] == null || labels[i].isEmpty()) continue;
                int lx = Math.round(xs[HourlySpec.AXIS_INDEX[i]]);
                int tw = g.getFontMetrics().stringWidth(labels[i]);
                g.drawString(labels[i], lx - tw/2, Math.round(axisY));
            }
            // 降水柱带：仅 maxPop>0 画，否则整块隐藏（空间隔离，不与曲线重叠）
            if (!hidePrecip) {
                float bandTop = trendBottom - bandH;
                float titleSize = axisLabelSize * 0.9f;
                g.setFont(cjk.deriveFont(titleSize));
                g.setColor(new Color(gray(V3LayoutSpec.GRAY_SECOND)));
                // AWT getAscent() 为正值，与 Android Paint.ascent()（负值）符号相反，
                // 这里不能用 Android 的「bandTop - ascent」公式，否则标题被上移两行与轴标叠压。
                // drawString 的 y 是 baseline，令文字顶部贴 bandTop：y = bandTop + titleSize。
                float titleBaseline = bandTop + titleSize;
                g.drawString(HourlySpec.precipTitle(maxPop), chartL, Math.round(titleBaseline));
                float titleLineH = titleSize * 1.15f;
                float barAreaTop = bandTop + titleLineH;
                float barBase = trendBottom, barMax = Math.max(0f, trendBottom - barAreaTop);
                float barW = (chartR - chartL) / 12f * V3LayoutSpec.BAR_WIDTH_RATIO;
                for (int i = 0; i < 12; i++) {
                    float h = HourlySpec.visibleBarHeight(pops[i], barMax, V3LayoutSpec.BAR_MIN_H_PX);
                    if (h <= 0) continue;
                    g.setColor(new Color(gray(HourlySpec.precipGray(pops[i]))));
                    g.fillRect(Math.round(xs[i] - barW/2), Math.round(barBase - h),
                            Math.round(barW), Math.round(h));
                }
            }
        }

        // 图标（v4 缩小右上）：.30 纯日程档降级——天气失败时不画具体天气图标
        // .31 O-14：带 hour 判昼夜，夜间晴/晴间多云改月亮系列（100 夜也画月亮）。
        String nm = fail ? null : MeteoIconPaths.resolveIconName(code, weather, hour);
        float iconSize = zoneH * V3LayoutSpec.ICON_V4_RATIO;
        float ix = padX + contentW - iconSize, iy = topBottom + zoneH * 0.02f;
        float scale = iconSize / 64f;
        g.setColor(new Color(gray(V3LayoutSpec.GRAY_PRIMARY)));
        g.setStroke(new BasicStroke(Math.max(1.5f, iconSize * 0.045f),
                BasicStroke.CAP_ROUND, BasicStroke.JOIN_ROUND));
        for (MeteoIconPaths.Stroke st : MeteoIconPaths.strokes(nm)) {
            float[] p = st.pts;
            for (int i = 0; i + 3 < p.length; i += 2) {
                g.drawLine(Math.round(ix + p[i] * scale), Math.round(iy + p[i+1] * scale),
                        Math.round(ix + p[i+2] * scale), Math.round(iy + p[i+3] * scale));
            }
        }

        // 分隔线
        g.setColor(new Color(gray(V3LayoutSpec.GRAY_DIVIDER)));
        g.fillRect((int) padX, (int) tempBottom, (int) (W - 2 * padX), V3LayoutSpec.DIVIDER_PX);

        // 待办：正常 30% / .31 fail(纯日程) 74%
        g.setFont(cjk.deriveFont(todoSize));
        g.setColor(new Color(gray(V3LayoutSpec.GRAY_PRIMARY)));
        String title = V3LayoutSpec.todoTitle(todos.length, 0, "");
        float titleY = tempBottom + todoSize + todoSize * 0.8f;
        g.drawString(title, padX, titleY);
        g.setColor(new Color(gray(V3LayoutSpec.GRAY_SECOND)));
        // .31a：行数由可用高度反推，与 WallpaperRenderer 同口径（替换写死 TODO_MAX=3）。
        int zoneHPx = Math.max(0, Math.round(todoH));
        int titleHPx = Math.max(1, Math.round(todoSize));
        int rowHPx = Math.max(1, Math.round(todoSize * V3LayoutSpec.TODO_LINE_SPACING));
        int[] layout = V3LayoutSpec.todoLayout(zoneHPx, titleHPx, 0,
                V3LayoutSpec.TODO_BOTTOM_PAD_PX, V3LayoutSpec.TODO_SAFETY_PX,
                rowHPx, todos.length, V3LayoutSpec.TODO_VISIBLE_CAP);
        int visible = layout[1];
        int overflow = layout[2];
        float lineH = rowHPx;
        for (int i = 0; i < visible; i++) {
            g.drawString(todos[i], padX, titleY + (i + 1) * lineH);
        }
        if (overflow > 0) {
            g.drawString("其余 " + overflow + " 项", padX, titleY + (visible + 1) * lineH);
        }

        // 角标
        g.setFont(cjk.deriveFont(V3LayoutSpec.brandSize(S)));
        g.setColor(new Color(gray(V3LayoutSpec.GRAY_DIVIDER)));
        String brand = V3LayoutSpec.BRAND;
        float step = V3LayoutSpec.brandSize(S) * (1f + V3LayoutSpec.BRAND_TRACKING_EM);
        float total = brand.length() * step;
        float bx = padX + contentW - total;
        for (int i = 0; i < brand.length(); i++) {
            g.drawString(String.valueOf(brand.charAt(i)), bx + i * step, H - padY);
        }

        g.dispose();
        ImageIO.write(img, "png", new File(out));
        System.out.println("V3Preview: " + out + " (" + W + "x" + H + ", v4, " + (fail ? "故障态" : "正常态") + ")");
    }
}
