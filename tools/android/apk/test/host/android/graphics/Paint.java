/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2b：android.graphics.Paint 的宿主替身（test/host，不进 APK、不进 dex）。
 *
 * 存在的唯一理由：让生产代码 WallpaperRenderer.renderGrayLandscape() 原样在宿主 JVM
 * 上执行，从而「像素断言量的是生产渲染结果」，而不是另写一套 AWT 平行实现。
 * 语义对齐 Android：
 *   - drawText 的 y 是 baseline（与 AWT drawString 相同）；
 *   - FontMetrics.ascent 为负值（baseline 之上），descent 为正；
 *   - measureText/breakText 走同一 Font 与同一 FontRenderContext，保证「测宽」与
 *     「实际绘制」同源，不出现两套宽度。
 */
package android.graphics;

import java.awt.Color;
import java.awt.Font;
import java.awt.Graphics2D;
import java.awt.RenderingHints;

public class Paint {

    public enum Align { LEFT, CENTER, RIGHT }

    public enum Style { FILL, STROKE, FILL_AND_STROKE }

    public enum Cap { BUTT, ROUND, SQUARE }

    public enum Join { MITER, ROUND, BEVEL }

    /** Android 语义：ascent 负、descent 正。 */
    public static class FontMetrics {
        public float top;
        public float ascent;
        public float descent;
        public float bottom;
        public float leading;
    }

    /** 宿主字体族：Noto Sans CJK SC（与真机 Noto CJK 同族，字形宽度近似）。 */
    public static final String FAMILY = "Noto Sans CJK SC";

    private static final Font BASE = new Font(FAMILY, Font.PLAIN, 12);

    /** 度量上下文：只用于 measureText/breakText，与绘制用同一套 hint。 */
    private static final Graphics2D MEASURE = new java.awt.image.BufferedImage(
            8, 8, java.awt.image.BufferedImage.TYPE_INT_ARGB).createGraphics();

    static {
        applyHints(MEASURE);
    }

    static void applyHints(Graphics2D g) {
        g.setRenderingHint(RenderingHints.KEY_ANTIALIASING, RenderingHints.VALUE_ANTIALIAS_ON);
        g.setRenderingHint(RenderingHints.KEY_TEXT_ANTIALIASING,
                RenderingHints.VALUE_TEXT_ANTIALIAS_ON);
        g.setRenderingHint(RenderingHints.KEY_FRACTIONALMETRICS,
                RenderingHints.VALUE_FRACTIONALMETRICS_OFF);
        g.setRenderingHint(RenderingHints.KEY_STROKE_CONTROL, RenderingHints.VALUE_STROKE_PURE);
        g.setRenderingHint(RenderingHints.KEY_RENDERING, RenderingHints.VALUE_RENDER_QUALITY);
    }

    private float textSize = 12f;
    private int color = 0xFF000000;
    private Align align = Align.LEFT;
    private Style style = Style.FILL;
    private float strokeWidth = 0f;
    private Cap cap = Cap.BUTT;
    private Join join = Join.MITER;
    private boolean antiAlias = false;

    private Font fontCache;
    private float fontCacheSize = -1f;

    public Paint() {}

    public Paint(Paint other) {
        this.textSize = other.textSize;
        this.color = other.color;
        this.align = other.align;
        this.style = other.style;
        this.strokeWidth = other.strokeWidth;
        this.cap = other.cap;
        this.join = other.join;
        this.antiAlias = other.antiAlias;
    }

    /* ------------------------------ 设置面 ------------------------------ */

    public void setAntiAlias(boolean b) { antiAlias = b; }
    public boolean isAntiAlias() { return antiAlias; }

    public void setColor(int c) { color = c; }
    public int getColor() { return color; }

    public void setTextSize(float s) { textSize = s; }
    public float getTextSize() { return textSize; }

    public void setTextAlign(Align a) { align = a == null ? Align.LEFT : a; }
    public Align getTextAlign() { return align; }

    public void setStyle(Style s) { style = s == null ? Style.FILL : s; }
    public Style getStyle() { return style; }

    public void setStrokeWidth(float w) { strokeWidth = w; }
    public float getStrokeWidth() { return strokeWidth; }

    public void setStrokeCap(Cap c) { cap = c == null ? Cap.BUTT : c; }
    public Cap getStrokeCap() { return cap; }

    public void setStrokeJoin(Join j) { join = j == null ? Join.MITER : j; }
    public Join getStrokeJoin() { return join; }

    /* ------------------------------ 度量面 ------------------------------ */

    /** 当前字号对应的 AWT Font（缓存，避免逐字新建）。 */
    public Font font() {
        if (fontCache == null || fontCacheSize != textSize) {
            fontCache = BASE.deriveFont(textSize);
            fontCacheSize = textSize;
        }
        return fontCache;
    }

    /** 文本宽度（像素）。与 Canvas.drawString 走同一 FRC。 */
    public float measureText(String text) {
        if (text == null || text.isEmpty()) return 0f;
        return (float) MEASURE.getFontMetrics(font()).stringWidth(text);
    }

    public float measureText(char ch) {
        return measureText(String.valueOf(ch));
    }

    /**
     * 按宽度截字符数：返回能放下的字符数（measureForwards=true 从前往后）。
     * 与 Android 语义一致：返回的是「整字符个数」的下标上界。
     */
    public int breakText(String text, boolean measureForwards, float maxWidth, float[] measuredWidth) {
        if (text == null || text.isEmpty()) {
            if (measuredWidth != null) measuredWidth[0] = 0f;
            return 0;
        }
        float used = 0f;
        int n = 0;
        if (measureForwards) {
            for (int i = 0; i < text.length(); i++) {
                float cw = measureText(String.valueOf(text.charAt(i)));
                if (used + cw > maxWidth) break;
                used += cw;
                n++;
            }
        } else {
            for (int i = text.length(); i > 0; i--) {
                float cw = measureText(String.valueOf(text.charAt(i - 1)));
                if (used + cw > maxWidth) break;
                used += cw;
                n++;
            }
        }
        if (measuredWidth != null) measuredWidth[0] = used;
        return n;
    }

    /** Android 语义 FontMetrics（ascent 负、descent 正）。 */
    public FontMetrics getFontMetrics() {
        java.awt.FontMetrics awt = MEASURE.getFontMetrics(font());
        FontMetrics fm = new FontMetrics();
        fm.ascent = -awt.getAscent();
        fm.descent = awt.getDescent();
        fm.leading = awt.getLeading();
        fm.top = fm.ascent - awt.getLeading() / 2f;
        fm.bottom = fm.descent + awt.getLeading() / 2f;
        return fm;
    }

    /* ------------------------------ 内部 ------------------------------ */

    public Color awtColor() {
        return new Color(color, true);
    }

    public java.awt.Stroke awtStroke() {
        int capAwt = cap == Cap.ROUND ? java.awt.BasicStroke.CAP_ROUND
                : cap == Cap.SQUARE ? java.awt.BasicStroke.CAP_SQUARE
                : java.awt.BasicStroke.CAP_BUTT;
        int joinAwt = join == Join.ROUND ? java.awt.BasicStroke.JOIN_ROUND
                : join == Join.BEVEL ? java.awt.BasicStroke.JOIN_BEVEL
                : java.awt.BasicStroke.JOIN_MITER;
        float w = strokeWidth <= 0f ? 1f : strokeWidth;
        return new java.awt.BasicStroke(w, capAwt, joinAwt);
    }
}
