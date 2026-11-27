/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2b：android.graphics.Canvas 的宿主替身（test/host）。
 *
 * 全部绘制落到 AWT Graphics2D，坐标与 Android 同语义：
 *   - drawText(text, x, y) 的 y 是 baseline；x 按 Paint.Align 解释（LEFT/CENTER/RIGHT）；
 *   - drawRect(left, top, right, bottom) 的 right/bottom 是外边界；
 *   - drawLine/drawCircle 用 float 精确坐标 + 抗锯齿（与 Android 的 float 管线一致）。
 * 不缓存任何几何：调用即绘制，保证「生产代码算什么，就画什么」。
 */
package android.graphics;

import java.awt.Graphics2D;
import java.awt.geom.Ellipse2D;
import java.awt.geom.Line2D;
import java.awt.geom.Rectangle2D;

public class Canvas {

    private final Bitmap bitmap;
    private final Graphics2D g;

    public Canvas(Bitmap bitmap) {
        this.bitmap = bitmap;
        this.g = bitmap.image.createGraphics();
        Paint.applyHints(g);
    }

    public int getWidth() { return bitmap.getWidth(); }

    public int getHeight() { return bitmap.getHeight(); }

    public void drawColor(int color) {
        java.awt.Color old = g.getColor();
        g.setColor(new java.awt.Color(color, true));
        g.fillRect(0, 0, bitmap.getWidth(), bitmap.getHeight());
        g.setColor(old);
    }

    public void drawText(String text, float x, float y, Paint paint) {
        if (text == null || text.isEmpty() || paint == null) return;
        float w = paint.measureText(text);
        float dx = x;
        if (paint.getTextAlign() == Paint.Align.CENTER) dx = x - w / 2f;
        else if (paint.getTextAlign() == Paint.Align.RIGHT) dx = x - w;
        g.setFont(paint.font());
        g.setColor(paint.awtColor());
        g.drawString(text, dx, y);
    }

    public void drawLine(float x1, float y1, float x2, float y2, Paint paint) {
        if (paint == null) return;
        g.setColor(paint.awtColor());
        g.setStroke(paint.awtStroke());
        g.draw(new Line2D.Float(x1, y1, x2, y2));
    }

    public void drawRect(float left, float top, float right, float bottom, Paint paint) {
        if (paint == null) return;
        g.setColor(paint.awtColor());
        g.setStroke(paint.awtStroke());
        Rectangle2D.Float r = new Rectangle2D.Float(left, top, right - left, bottom - top);
        if (paint.getStyle() == Paint.Style.FILL
                || paint.getStyle() == Paint.Style.FILL_AND_STROKE) {
            g.fill(r);
        } else {
            g.draw(r);
        }
    }

    public void drawCircle(float cx, float cy, float radius, Paint paint) {
        if (paint == null) return;
        g.setColor(paint.awtColor());
        g.setStroke(paint.awtStroke());
        Ellipse2D.Float e = new Ellipse2D.Float(cx - radius, cy - radius, radius * 2f, radius * 2f);
        if (paint.getStyle() == Paint.Style.FILL
                || paint.getStyle() == Paint.Style.FILL_AND_STROKE) {
            g.fill(e);
        } else {
            g.draw(e);
        }
    }

    /** 收尾：释放 AWT 资源（生产代码不调，宿主 Runner 在取像素后调）。 */
    public void dispose() { g.dispose(); }
}
