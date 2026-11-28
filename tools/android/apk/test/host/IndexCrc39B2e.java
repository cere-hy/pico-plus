/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2e：EEGO b2-t 测试数据源工具（test/host，不进 APK、不进 dex）。
 *
 * 走生产路径出图（WallpaperRenderer.render(..., RenderSpec.EEGO)），
 * 再用 PalettePngEncoder.parse() 从 PNG 无损反解「编码前索引缓冲」
 * （filter=0、zlib 无损、剥离 552 个 filter byte；768×552=423936 字节，行优先）。
 * 这与 PalettePngEncoder.toIndices() 的输出逐字节相同，故等价于编码前取数，
 * 且无需在生产 render() 内插钩子——生产 dex 零变化。
 *
 * 【换序限定】固件侧 CRC 覆盖亮度排序映射后的 remappedOut；PLTE 为
 * 00/55/AA/FF 正序时排序为恒等变换，APK 侧按原始索引计算即可。
 * 若将来改四值（如 00/4E/A2/FF），两边须重新约定 CRC 覆盖范围。
 *
 * 输出格式固定（EEGO 直接抄进 b2-t 判据表，勿逐批变更）：
 *   FILE <name>
 *     SHA8      <8 hex>
 *     IDX_LEN   <len>
 *     IDX_CRC   <8 hex>
 *     IDX_HEAD  <32 hex>
 *     IDX_TAIL  <32 hex>
 *
 * 用法：java -cp <host-classes> IndexCrc39B2e [outFile]
 */
import com.cere.readpico.wallpaper.PalettePngEncoder;
import com.cere.readpico.wallpaper.RenderSpec;
import com.cere.readpico.wallpaper.WallpaperRenderer;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.PrintStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.zip.CRC32;

public class IndexCrc39B2e {

    static final int W = 768, H = 552, IDX_LEN = W * H; // 423936

    /** 标准 zlib CRC-32：poly 0xEDB88320、init 0xFFFFFFFF、末尾取反、refin/refout=true。 */
    static long crc32(byte[] buf) {
        CRC32 c = new CRC32();
        c.update(buf, 0, buf.length);
        return c.getValue() & 0xFFFFFFFFL;
    }

    static String hex(byte[] b) {
        StringBuilder sb = new StringBuilder(b.length * 2);
        for (byte v : b) {
            int u = v & 0xFF;
            sb.append(Character.forDigit(u >>> 4, 16)).append(Character.forDigit(u & 0x0F, 16));
        }
        return sb.toString();
    }

    /** 取 buf[off,off+len) 的 hex —— 与 hex() 独立实现，供首末字节互证。 */
    static String hexRange(byte[] buf, int off, int len) {
        StringBuilder sb = new StringBuilder(len * 2);
        for (int i = off; i < off + len; i++) {
            int u = buf[i] & 0xFF;
            sb.append("0123456789abcdef".charAt(u >>> 4)).append("0123456789abcdef".charAt(u & 0x0F));
        }
        return sb.toString();
    }

    static String sha8(byte[] png) throws Exception {
        byte[] d = MessageDigest.getInstance("SHA-256").digest(png);
        return hexRange(d, 0, 4); // 前 4 字节 = 8 hex
    }

    /** 固定格式行：两空格前缀 + 字段名左对齐 10 列 + 值。字段总前缀恒 12 字符。 */
    static String fmtLine(String name, String value) {
        return String.format(java.util.Locale.ROOT, "  %-10s%s", name, value);
    }

    static final class Data {
        final String name, sha8, crc, head, tail;
        final int idxLen;
        Data(String name, String sha8, int idxLen, String crc, String head, String tail) {
            this.name = name; this.sha8 = sha8; this.idxLen = idxLen;
            this.crc = crc; this.head = head; this.tail = tail;
        }
        String block() {
            StringBuilder sb = new StringBuilder();
            sb.append("FILE ").append(name).append('\n');
            sb.append(fmtLine("SHA8", sha8)).append('\n');
            sb.append(fmtLine("IDX_LEN", String.valueOf(idxLen))).append('\n');
            sb.append(fmtLine("IDX_CRC", crc)).append('\n');
            sb.append(fmtLine("IDX_HEAD", head)).append('\n');
            sb.append(fmtLine("IDX_TAIL", tail)).append('\n');
            return sb.toString();
        }
    }

    /** 从 PNG 文件反解索引缓冲并算三样数据。 */
    static Data fromPng(String name, byte[] png) throws Exception {
        PalettePngEncoder.Parsed p = PalettePngEncoder.parse(png);
        if (p == null) throw new IllegalStateException("PNG parse failed: " + name);
        if (p.width != W || p.height != H) {
            throw new IllegalStateException("size mismatch: " + p.width + "x" + p.height);
        }
        byte[] idx = p.indices;
        if (idx.length != IDX_LEN) throw new IllegalStateException("idx len=" + idx.length);
        String crc = String.format(java.util.Locale.ROOT, "%08x", crc32(idx));
        return new Data(name, sha8(png), idx.length, crc,
                hexRange(idx, 0, 16), hexRange(idx, idx.length - 16, 16));
    }

    /** 自校验：CRC 确定性、单字节敏感、首末字节逐字节一致、格式串逐字符校验。 */
    static void selfCheck(byte[] png, Data d) throws Exception {
        PalettePngEncoder.Parsed p = PalettePngEncoder.parse(png);
        byte[] idx = p.indices;

        // 1) CRC 确定性：连算两次同值
        long c1 = crc32(idx), c2 = crc32(idx);
        if (c1 != c2) throw new IllegalStateException("SELFCHECK CRC 非确定性");

        // 2) 单字节敏感：改一字节 CRC 必变
        byte[] mut = idx.clone();
        mut[IDX_LEN / 2] ^= 1;
        if (crc32(mut) == c1) throw new IllegalStateException("SELFCHECK CRC 单字节不敏感");

        // 3) 首末字节：fmtLine 输出的值与直接 hex() 前16/后16 逐字节一致
        if (!hexRange(idx, 0, 16).equals(hex(java.util.Arrays.copyOfRange(idx, 0, 16))))
            throw new IllegalStateException("SELFCHECK IDX_HEAD 不一致");
        if (!hexRange(idx, IDX_LEN - 16, 16).equals(hex(java.util.Arrays.copyOfRange(idx, IDX_LEN - 16, IDX_LEN))))
            throw new IllegalStateException("SELFCHECK IDX_TAIL 不一致");
        if (d.head.length() != 32 || d.tail.length() != 32)
            throw new IllegalStateException("SELFCHECK IDX_HEAD/TAIL 非 32 字符");

        // 4) 格式串：字段名对齐列固定（前缀恒 12 字符），值无多余空格
        if (!fmtLine("SHA8", "01234567").equals("  SHA8      01234567"))
            throw new IllegalStateException("SELFCHECK 格式串 SHA8 漂移");
        if (!fmtLine("IDX_LEN", "423936").equals("  IDX_LEN   423936"))
            throw new IllegalStateException("SELFCHECK 格式串 IDX_LEN 漂移");
        if (!fmtLine("IDX_CRC", "01234567").equals("  IDX_CRC   01234567"))
            throw new IllegalStateException("SELFCHECK 格式串 IDX_CRC 漂移");
        if (!fmtLine("IDX_HEAD", "ab").equals("  IDX_HEAD  ab"))
            throw new IllegalStateException("SELFCHECK 格式串 IDX_HEAD 漂移");

        System.out.println("SELFCHECK OK crc=" + String.format(java.util.Locale.ROOT, "%08x", c1)
                + " mut_crc=" + String.format(java.util.Locale.ROOT, "%08x", crc32(mut))
                + " head/tail=32ch fmt=stable");
    }

    static byte[] readFile(String path) throws Exception {
        File f = new File(path);
        if (!f.exists()) throw new IllegalStateException("file not found: " + path);
        ByteArrayOutputStream bos = new ByteArrayOutputStream();
        java.io.FileInputStream fis = new java.io.FileInputStream(f);
        try {
            byte[] b = new byte[8192]; int k;
            while ((k = fis.read(b)) > 0) bos.write(b, 0, k);
        } finally { fis.close(); }
        return bos.toByteArray();
    }

    public static void main(String[] args) throws Exception {
        String dir = "/workspace";
        byte[] deliveredN = readFile(dir + "/v39b2d-normal.png");
        byte[] deliveredP = readFile(dir + "/v39b2d-pure20.png");

        // 走生产路径出图（与 HostRender39B2d 完全同款输入），再与 2d 交付文件逐字节比对。
        byte[] prodN = WallpaperRenderer.render(HostRender39B2d.input("19", "10", 5), W, H, RenderSpec.EEGO);
        byte[] prodP = WallpaperRenderer.render(HostRender39B2d.pureInput(20), W, H, RenderSpec.EEGO);
        if (prodN == null || prodP == null) throw new IllegalStateException("render returned null");
        String[] repro = {"014ca211", "ad230ff0"};
        byte[][] prod = {prodN, prodP};
        byte[][] deliv = {deliveredN, deliveredP};
        String[] nm = {"v39b2d-normal.png", "v39b2d-pure20.png"};
        for (int i = 0; i < 2; i++) {
            if (!java.util.Arrays.equals(prod[i], deliv[i]))
                throw new IllegalStateException("生产出图与交付文件逐字节不符: " + nm[i]);
            String s = sha8(prod[i]);
            if (!s.equals(repro[i])) throw new IllegalStateException("sha8 mismatch " + nm[i] + " " + s);
            System.out.println("REPRO " + nm[i] + " sha8=" + s + " == 2d delivered (逐字节一致)");
        }

        // 从生产出图的 PNG 反解索引缓冲取数（等价于编码前 toIndices 输出）。
        Data dn = fromPng("v39b2d-normal.png", prodN);
        Data dp = fromPng("v39b2d-pure20.png", prodP);

        StringBuilder all = new StringBuilder();
        all.append(dn.block()).append(dp.block());
        System.out.print(all.toString());

        selfCheck(prodN, dn);

        if (args.length > 0) {
            FileOutputStream fos = new FileOutputStream(args[0]);
            try { fos.write(all.toString().getBytes(StandardCharsets.UTF_8)); }
            finally { fos.close(); }
            System.out.println("WROTE " + args[0]);
        }
        System.out.println("INDEX_CRC_TOOL_OK");
    }
}
