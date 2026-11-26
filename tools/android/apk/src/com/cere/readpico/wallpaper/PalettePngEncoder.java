package com.cere.readpico.wallpaper;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.zip.CRC32;
import java.util.zip.Deflater;

/**
 * 000-39A：最小 palette 索引 PNG 编码器（纯 JDK，不依赖 android.jar，可宿主单测）。
 *
 * Android Bitmap.compress(PNG) 只出 RGB/RGBA，没有 PLTE 通路，故手写。
 * 输出格式钉死（令文 §二.2 + 回填件 §二.2）：
 *   IHDR colorType=3（indexed）、bit depth=8（每像素 1 字节索引 0..3）、
 *   PLTE 4 项（灰度值 00/55/AA/FF，每项 RGB 三字节相同，便于标准解码器预览）、
 *   IDAT（RFC1950 zlib，filter byte 全 0 / NONE）、IEND、不隔行、不带 tRNS。
 *
 * 固件侧走 CT3 palette 直通分支：索引 0..3 → 2bpp 双平面码，不再二次量化。
 */
public final class PalettePngEncoder {

    private PalettePngEncoder() {}

    /** 回填件裁定的 4 级均匀值（00/55/AA/FF），PLTE 与量化值表共用。 */
    public static final int[] PALETTE_LEVELS = {0x00, 0x55, 0xAA, 0xFF};

    /**
     * @param width    像素宽
     * @param height   像素高
     * @param indices  每像素一个索引字节（0..3），长度 == width*height
     * @return PNG 字节流；参数非法返回 null
     */
    public static byte[] encode(int width, int height, byte[] indices) {
        return encode(width, height, indices, PALETTE_LEVELS);
    }

    /**
     * 可换调色板版本（供将来视觉标定 / 断言参数化）。palette 项数须等于 levels.length 且 1..256。
     */
    public static byte[] encode(int width, int height, byte[] indices, int[] levels) {
        if (width <= 0 || height <= 0 || indices == null || indices.length != width * height) return null;
        if (levels == null || levels.length < 1 || levels.length > 256) return null;
        final int n = levels.length;

        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try {
            out.write(new byte[]{(byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'});
        } catch (IOException e) {
            throw new RuntimeException(e);
        }

        // IHDR：w/h + bitdepth 8 + colortype 3(indexed) + compression 0 + filter 0 + interlace 0
        byte[] ihdr = new byte[13];
        putU32(ihdr, 0, width);
        putU32(ihdr, 4, height);
        ihdr[8] = 8;   // bit depth 8 —— 固件无需解包
        ihdr[9] = 3;   // color type 3 = indexed palette
        ihdr[10] = 0;  // compression 0
        ihdr[11] = 0;  // filter method 0
        ihdr[12] = 0;  // interlace 0 —— 固件拒绝 Adam7
        writeChunk(out, "IHDR", ihdr);

        // PLTE：n 项，每项 R=G=B=levels[i]（灰度色，便于标准解码器预览）
        byte[] plte = new byte[3 * n];
        for (int i = 0; i < n; i++) {
            int v = levels[i] & 0xFF;
            plte[3 * i] = (byte) v;
            plte[3 * i + 1] = (byte) v;
            plte[3 * i + 2] = (byte) v;
        }
        writeChunk(out, "PLTE", plte);
        // 不带 tRNS（固件全工程不解析 tRNS，带了只是无意义字节）。

        // IDAT：每行前置 filter byte 0（NONE），整幅 zlib 压缩。
        // 39A-5 第5项：filter=0 从「碰巧是全 0」升为硬约束——每行 filter byte 必须 0x00，
        // 逐行字节断言见 RenderSpecTest 组17（stride=width+1=769，552 行全 0，任一行非 0 即失败）。
        // 解压后 raw 长度恒 == height*(width+1)；不改编码行为，只钉死既有事实。
        byte[] raw = new byte[height * (width + 1)];
        for (int y = 0; y < height; y++) {
            raw[y * (width + 1)] = 0;   // NONE，逐行硬约束
            System.arraycopy(indices, y * width, raw, y * (width + 1) + 1, width);
        }
        Deflater def = new Deflater(Deflater.DEFAULT_COMPRESSION, false); // RFC1950 zlib，非裸 deflate
        def.setInput(raw);
        def.finish();
        byte[] buf = new byte[Math.max(1024, raw.length / 2)];
        ByteArrayOutputStream compressed = new ByteArrayOutputStream();
        while (!def.finished()) {
            int k = def.deflate(buf);
            if (k <= 0) break;
            compressed.write(buf, 0, k);
        }
        def.end();
        byte[] z = compressed.toByteArray();
        GrayPngEncoder.checkZlibHeader(z); // 与灰度编码器同一 zlib 头校验，非法当场抛错
        writeChunk(out, "IDAT", z);
        writeChunk(out, "IEND", new byte[0]);
        return out.toByteArray();
    }

    /** 把灰度字节按 levels 映射成 palette 索引（值到最近级，返回 0..levels.length-1）。 */
    public static byte[] toIndices(byte[] gray, int[] levels) {
        if (gray == null || levels == null || levels.length == 0 || levels.length > 256) return null;
        byte[] out = new byte[gray.length];
        for (int i = 0; i < gray.length; i++) {
            int v = gray[i] & 0xFF;
            int best = 0, dist = Integer.MAX_VALUE;
            for (int j = 0; j < levels.length; j++) {
                int d = Math.abs(v - (levels[j] & 0xFF));
                if (d < dist) { dist = d; best = j; }
                if (d == 0) break;
            }
            out[i] = (byte) best;
        }
        return out;
    }

    /** 宿主断言用：从 PNG 解析出 IHDR/PLTE 字段 + IDAT 解压回读索引（逐字节自往返）。 */
    public static final class Parsed {
        public final int width, height, bitDepth, colorType, compression, filter, interlace;
        public final int[] plte;        // 每项 R=G=B，存灰度值
        public final byte[] indices;    // IDAT zlib 解压、剥离 filter byte 后的索引
        Parsed(int w, int h, int bd, int ct, int cm, int fm, int il, int[] plte, byte[] idx) {
            width = w; height = h; bitDepth = bd; colorType = ct; compression = cm;
            filter = fm; interlace = il; this.plte = plte; indices = idx;
        }
    }

    public static Parsed parse(byte[] png) {
        if (png == null || png.length < 45) return null;
        // 签名
        byte[] sig = {(byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        for (int i = 0; i < 8; i++) if (png[i] != sig[i]) return null;
        int off = 8;
        int w = 0, h = 0, bd = 0, ct = 0, cm = 0, fm = 0, il = 0;
        int[] plte = null;
        byte[] z = null;
        while (off + 12 <= png.length) {
            int len = u32(png, off);
            String type = new String(png, off + 4, 4, java.nio.charset.StandardCharsets.ISO_8859_1);
            int dataOff = off + 8;
            if (dataOff + len + 4 > png.length) return null;
            if ("IHDR".equals(type) && len == 13) {
                w = u32(png, dataOff); h = u32(png, dataOff + 4);
                bd = png[dataOff + 8] & 0xFF; ct = png[dataOff + 9] & 0xFF;
                cm = png[dataOff + 10] & 0xFF; fm = png[dataOff + 11] & 0xFF; il = png[dataOff + 12] & 0xFF;
            } else if ("PLTE".equals(type)) {
                plte = new int[len / 3];
                for (int i = 0; i < plte.length; i++) plte[i] = png[dataOff + 3 * i] & 0xFF;
            } else if ("IDAT".equals(type)) {
                z = new byte[len];
                System.arraycopy(png, dataOff, z, 0, len);
            } else if ("IEND".equals(type)) {
                break;
            }
            off = dataOff + len + 4;
        }
        if (z == null || w <= 0 || h <= 0) return null;
        // zlib 解压
        java.util.zip.Inflater inf = new java.util.zip.Inflater();
        inf.setInput(z);
        ByteArrayOutputStream rawOut = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        try {
            while (!inf.finished()) {
                int k;
                try {
                    k = inf.inflate(buf);
                } catch (java.util.zip.DataFormatException e) {
                    inf.end();
                    return null;
                }
                if (k <= 0) break;
                rawOut.write(buf, 0, k);
            }
        } finally {
            inf.end();
        }
        byte[] raw = rawOut.toByteArray();
        int stride = w + 1;
        if (raw.length < h * stride) return null;
        byte[] idx = new byte[w * h];
        for (int y = 0; y < h; y++) {
            if (raw[y * stride] != 0) return null; // 只接受 filter NONE
            System.arraycopy(raw, y * stride + 1, idx, y * w, w);
        }
        return new Parsed(w, h, bd, ct, cm, fm, il, plte, idx);
    }

    /**
     * 39A-5 第5项断言辅助：返回 IDAT 解压后的原始行流（含每行首 filter byte，未剥离），
     * 供宿主逐行校验 filter==0x00 与行结构长度。仅解析、不改编码行为。
     * 合法 PNG 返回 byte[height*(width+1)]，非法返回 null。
     */
    public static byte[] parseRaw(byte[] png) {
        if (png == null || png.length < 45) return null;
        byte[] sig = {(byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
        for (int i = 0; i < 8; i++) if (png[i] != sig[i]) return null;
        int off = 8, w = 0, h = 0;
        byte[] z = null;
        while (off + 12 <= png.length) {
            int len = u32(png, off);
            String type = new String(png, off + 4, 4, java.nio.charset.StandardCharsets.ISO_8859_1);
            int dataOff = off + 8;
            if (dataOff + len + 4 > png.length) return null;
            if ("IHDR".equals(type) && len == 13) { w = u32(png, dataOff); h = u32(png, dataOff + 4); }
            else if ("IDAT".equals(type)) { z = new byte[len]; System.arraycopy(png, dataOff, z, 0, len); }
            else if ("IEND".equals(type)) break;
            off = dataOff + len + 4;
        }
        if (z == null || w <= 0 || h <= 0) return null;
        java.util.zip.Inflater inf = new java.util.zip.Inflater();
        inf.setInput(z);
        ByteArrayOutputStream rawOut = new ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        try {
            while (!inf.finished()) {
                int k;
                try { k = inf.inflate(buf); }
                catch (java.util.zip.DataFormatException e) { inf.end(); return null; }
                if (k <= 0) break;
                rawOut.write(buf, 0, k);
            }
        } finally { inf.end(); }
        return rawOut.toByteArray();
    }

    private static void writeChunk(ByteArrayOutputStream out, String type, byte[] data) {
        try {
            byte[] len = new byte[4];
            putU32(len, 0, data.length);
            out.write(len);
            byte[] body = new byte[4 + data.length];
            for (int i = 0; i < 4; i++) body[i] = (byte) type.charAt(i);
            System.arraycopy(data, 0, body, 4, data.length);
            out.write(body);
            CRC32 crc = new CRC32();
            crc.update(body, 0, body.length);
            byte[] c = new byte[4];
            putU32(c, 0, (int) crc.getValue());
            out.write(c);
        } catch (IOException e) {
            throw new RuntimeException(e);
        }
    }

    private static void putU32(byte[] b, int off, int v) {
        b[off] = (byte) (v >>> 24);
        b[off + 1] = (byte) (v >>> 16);
        b[off + 2] = (byte) (v >>> 8);
        b[off + 3] = (byte) v;
    }

    private static int u32(byte[] b, int off) {
        return ((b[off] & 0xFF) << 24) | ((b[off + 1] & 0xFF) << 16)
                | ((b[off + 2] & 0xFF) << 8) | (b[off + 3] & 0xFF);
    }
}
