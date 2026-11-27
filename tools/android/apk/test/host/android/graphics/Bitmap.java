/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2b：android.graphics.Bitmap 的宿主替身（test/host）。
 * 内部就是一张 BufferedImage(TYPE_INT_ARGB)，getPixels 返回 ARGB int（与 Android 一致）。
 */
package android.graphics;

import java.awt.image.BufferedImage;

public class Bitmap {

    public enum Config { ARGB_8888, RGB_565, ALPHA_8 }

    public enum CompressFormat { PNG, JPEG, WEBP }

    final BufferedImage image;

    private Bitmap(BufferedImage image) {
        this.image = image;
    }

    public static Bitmap createBitmap(int width, int height, Config config) {
        return new Bitmap(new BufferedImage(width, height, BufferedImage.TYPE_INT_ARGB));
    }

    public int getWidth() { return image.getWidth(); }

    public int getHeight() { return image.getHeight(); }

    public int getPixel(int x, int y) { return image.getRGB(x, y); }

    public void getPixels(int[] pixels, int offset, int stride,
                          int x, int y, int width, int height) {
        image.getRGB(x, y, width, height, pixels, offset, stride);
    }

    public void setPixel(int x, int y, int color) { image.setRGB(x, y, color); }

    /** 与 Android 一致：释放后不可用；宿主侧仅置空引用。 */
    public void recycle() { /* no-op */ }

    public boolean isRecycled() { return false; }
}
