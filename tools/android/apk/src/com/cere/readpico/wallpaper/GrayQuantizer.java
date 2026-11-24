package com.cere.readpico.wallpaper;

/**
 * 32批 §3.5：灰阶量化（纯 JDK，不依赖 android.jar，可宿主单测）。
 * 两档：16 灰阶直出 / 1-bit Floyd–Steinberg 抖动。输出仍以 8-bit 字节承载。
 */
public final class GrayQuantizer {

    private GrayQuantizer() {}

    /** 16 灰阶直出：把 0..255 映射到 16 级（0,17,34,...,255）。 */
    public static byte[] to16Levels(byte[] gray) {
        if (gray == null) return null;
        byte[] out = new byte[gray.length];
        for (int i = 0; i < gray.length; i++) {
            int v = gray[i] & 0xFF;
            int q = ((v + 8) / 17) * 17; // 最近 16 级
            if (q > 255) q = 255;
            out[i] = (byte) q;
        }
        return out;
    }

    /**
     * 1-bit Floyd–Steinberg 抖动：阈值 128，误差按 (7,3,5,1)/16 扩散。
     * 输出每像素 0x00 或 0xFF（8-bit 承载）。
     */
    public static byte[] to1BitDither(byte[] gray, int width, int height) {
        if (gray == null || width <= 0 || height <= 0 || gray.length != width * height) return null;
        int[] buf = new int[gray.length];
        for (int i = 0; i < gray.length; i++) buf[i] = gray[i] & 0xFF;
        byte[] out = new byte[gray.length];
        for (int y = 0; y < height; y++) {
            for (int x = 0; x < width; x++) {
                int i = y * width + x;
                int old = clamp(buf[i]);
                int nv = old >= 128 ? 255 : 0;
                out[i] = (byte) nv;
                int err = old - nv;
                if (x + 1 < width) buf[i + 1] = clamp(buf[i + 1] + err * 7 / 16);
                if (y + 1 < height) {
                    if (x > 0) buf[i + width - 1] = clamp(buf[i + width - 1] + err * 3 / 16);
                    buf[i + width] = clamp(buf[i + width] + err * 5 / 16);
                    if (x + 1 < width) buf[i + width + 1] = clamp(buf[i + width + 1] + err / 16);
                }
            }
        }
        return out;
    }

    /**
     * v3 灰阶四档直出：把 0..255 映射到 0x00/0x40/0x80/0xFF 四档（非等距，分段阈值）。
     * 阈值与 V3LayoutSpec 单一来源，严格不越档。
     */
    public static byte[] to4Levels(byte[] gray) {
        if (gray == null) return null;
        byte[] out = new byte[gray.length];
        for (int i = 0; i < gray.length; i++) {
            out[i] = (byte) V3LayoutSpec.to4Levels(gray[i] & 0xFF);
        }
        return out;
    }

    private static int clamp(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
}
