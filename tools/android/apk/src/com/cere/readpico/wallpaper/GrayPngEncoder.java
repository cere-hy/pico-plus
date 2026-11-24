package com.cere.readpico.wallpaper;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.util.zip.CRC32;
import java.util.zip.Deflater;

/**
 * 32批 §3.6：最小灰度 PNG 编码器（纯 JDK，不依赖 android.jar，可宿主单测）。
 *
 * 输出格式钉死：8-bit 灰度、color type 0（无 alpha、无调色板）、非隔行（interlace 0）。
 * 设备端 png_gray_input() 走 PNG_COLOR_TYPE_GRAY + depth 8 路径，无需 alpha/调色板转换。
 *
 * 1-bit 抖动后的位图仍以 8-bit 承载（每像素 0x00 或 0xFF），故统一走 color type 0 / bit depth 8。
 */
public final class GrayPngEncoder {

    private GrayPngEncoder() {}

    /**
     * @param width   像素宽
     * @param height  像素高
     * @param gray    每像素一个灰度字节（0..255），长度 == width*height
     * @return PNG 字节流；参数非法返回 null
     */
    public static byte[] encode(int width, int height, byte[] gray) {
        if (width <= 0 || height <= 0 || gray == null || gray.length != width * height) {
            return null;
        }
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        // PNG 签名
        try {
            out.write(new byte[]{(byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'});
        } catch (IOException e) {
            throw new RuntimeException(e);
        }
        // IHDR：宽4 高4 bitdepth1 colortype1 compression1 filter1 interlace1
        byte[] ihdr = new byte[13];
        putU32(ihdr, 0, width);
        putU32(ihdr, 4, height);
        ihdr[8] = 8;   // bit depth 8
        ihdr[9] = 0;   // color type 0 = grayscale
        ihdr[10] = 0;  // compression 0
        ihdr[11] = 0;  // filter method 0
        ihdr[12] = 0;  // interlace 0 = non-interlaced
        writeChunk(out, "IHDR", ihdr);

        // IDAT：每行前加 filter byte 0（None），整幅 zlib 压缩
        byte[] raw = new byte[height * (width + 1)];
        for (int y = 0; y < height; y++) {
            raw[y * (width + 1)] = 0; // filter type 0
            System.arraycopy(gray, y * width, raw, y * (width + 1) + 1, width);
        }
        // nowrap 必须为 false：PNG 的 IDAT 是 RFC1950 zlib 流（2B 头 + deflate + 4B adler32），
        // 不是裸 deflate。nowrap=true 会丢掉 zlib 头，设备端 libpng 读裸流首字节当 CMF，
        // 报 "IDAT: invalid window size" 拒解（32批真机 1216x684 壁纸复现）。
        // JDK Deflater 默认 windowBits=15 → CINFO=7、CM=8、头 0x78 0x9C，符合 PNG 规范。
        Deflater def = new Deflater(Deflater.DEFAULT_COMPRESSION, false);
        def.setInput(raw);
        def.finish();
        byte[] buf = new byte[Math.max(1024, raw.length / 2)];
        ByteArrayOutputStream compressed = new ByteArrayOutputStream();
        while (!def.finished()) {
            int n = def.deflate(buf);
            if (n <= 0) break;
            compressed.write(buf, 0, n);
        }
        def.end();
        byte[] z = compressed.toByteArray();
        // P0 运行时自校验：zlib 头非法当场抛错，不让问题流到设备端才被 libpng 拦下。
        // 判据与代码令一致：CINFO<=7、FDICT==0、CM==8、(CMF<<8|FLG)%31==0、FLG 至少 2 字节。
        checkZlibHeader(z);
        writeChunk(out, "IDAT", z);
        writeChunk(out, "IEND", new byte[0]);
        return out.toByteArray();
    }

    /**
     * P0 自校验（供宿主单测直接喂非法头验证抛错）。zlib 头 2 字节 CMF/FLG：
     *   CMF 高 4 位 = CINFO（<=7，窗口<=32K）；低 4 位 = CM（必须 8=deflate）；
     *   FLG 位 5 = FDICT（必须 0）；(CMF<<8|FLG) 必须能被 31 整除。
     * 任一不满足 → IllegalStateException，把非法头挡在 APK 侧。
     */
    public static void checkZlibHeader(byte[] z) {
        if (z == null || z.length < 2) {
            throw new IllegalStateException("zlib header missing: <2 bytes");
        }
        int cmf = z[0] & 0xFF, flg = z[1] & 0xFF;
        int cinfo = cmf >> 4, cm = cmf & 0x0F, fdict = (flg >> 5) & 1;
        if (cinfo > 7 || cm != 8 || fdict != 0 || (((cmf << 8) | flg) % 31) != 0) {
            throw new IllegalStateException("illegal zlib header: cmf=" + Integer.toHexString(cmf)
                    + " flg=" + Integer.toHexString(flg) + " cinfo=" + cinfo
                    + " cm=" + cm + " fdict=" + fdict);
        }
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
}
