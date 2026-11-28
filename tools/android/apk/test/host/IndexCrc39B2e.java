/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2e：EEGO b2-t 测试数据源工具（test/host，不进 APK、不进 dex）。
 * 000-39B-2f：采样点从「首末全白」改为「三处有内容区」，并证明偏移敏感。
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
 * 【采样点为什么改】2e 的 IDX_HEAD/TAIL 取索引缓冲首末 16B，恒为 03（边缘白像素），
 * 偏移 1/2/15 字节读出来仍是 16 个 03，与「数据一致」不可区分——挡不住它要挡的东西。
 * 2f 改为三处有内容区采样，每处须满足「16 字节内至少含 2 种不同索引值」（实测 kinds>=3）。
 * 坐标按 39B-2d 实际版面用生产出图反解索引缓冲实测得到（非估计）：
 *   正常档 v39b2d-normal.png：
 *     P1 温度大字区 row=128 col=118（大字墨迹 y117..198、x38..318）
 *     P2 曲线区     row=390 col=98 （曲线区 y249..519、左栏 x38..419）
 *     P3 日程区     row=200 col=475（右栏文本起点 x435 起）
 *   纯日程档 v39b2d-pure20.png：
 *     P1 日程首条区 row=120 col=60 （左栏，条目区 y92..502）
 *     P2 条目区     row=300 col=60 （左栏）
 *     P3 条目区     row=380 col=439（右栏，起点 x392）
 *   HEAD/TAIL 保留，仅作「裁剪边缘确为白」的证明，**不用于偏移诊断**。
 *
 * 输出格式固定（EEGO 直接抄进 b2-t 判据表，勿逐批变更）：
 *   FILE <name>
 *     SHA8      <8 hex>
 *     IDX_LEN   <len>
 *     IDX_CRC   <8 hex>
 *     IDX_P1    <32 hex>     row=R col=C
 *     IDX_P2    <32 hex>     row=R col=C
 *     IDX_P3    <32 hex>     row=R col=C
 *     IDX_HEAD  <32 hex>     row=0   col=0     （边缘白，非偏移诊断用）
 *     IDX_TAIL  <32 hex>     row=551 col=752   （同上）
 *
 * 用法：java -Djava.awt.headless=true -cp <host-classes> IndexCrc39B2e [outFile]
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

    /** 采样点：{row, col}。每处 16B 窗口须含 >=2 种索引值（实测均 >=3）。 */
    static final class Pt {
        final int row, col;
        Pt(int row, int col) { this.row = row; this.col = col; }
        int off() { return row * W + col; }
    }
    static final Pt N_P1 = new Pt(128, 118), N_P2 = new Pt(390, 98), N_P3 = new Pt(200, 475);
    static final Pt P_P1 = new Pt(120, 60),  P_P2 = new Pt(300, 60),  P_P3 = new Pt(380, 439);
    static final Pt HEAD = new Pt(0, 0), TAIL = new Pt(551, 752);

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

    /** 16 字节窗口内不同索引值的种类数（判据：>=2）。 */
    static int kinds(byte[] buf, int off, int len) {
        boolean[] seen = new boolean[4];
        int k = 0;
        for (int i = off; i < off + len; i++) {
            int v = buf[i] & 0xFF;
            if (v >= 0 && v < 4 && !seen[v]) { seen[v] = true; k++; }
        }
        return k;
    }

    static String sha8(byte[] png) throws Exception {
        byte[] d = MessageDigest.getInstance("SHA-256").digest(png);
        return hexRange(d, 0, 4); // 前 4 字节 = 8 hex
    }

    /** 固定格式行：两空格前缀 + 字段名左对齐 10 列 + 值。字段总前缀恒 12 字符。 */
    static String fmtLine(String name, String value) {
        return String.format(java.util.Locale.ROOT, "  %-10s%s", name, value);
    }

    /** 带坐标标注的采样行：值后跟 5 空格 + row/col。 */
    static String fmtPt(String name, String value, Pt p) {
        return fmtLine(name, value) + "     row=" + p.row + " col=" + p.col;
    }

    static final class Data {
        final String name, sha8, crc;
        final int idxLen;
        final String p1, p2, p3, head, tail;
        final Pt pt1, pt2, pt3;
        Data(String name, String sha8, int idxLen, String crc,
             String p1, Pt pt1, String p2, Pt pt2, String p3, Pt pt3, String head, String tail) {
            this.name = name; this.sha8 = sha8; this.idxLen = idxLen; this.crc = crc;
            this.p1 = p1; this.pt1 = pt1; this.p2 = p2; this.pt2 = pt2; this.p3 = p3; this.pt3 = pt3;
            this.head = head; this.tail = tail;
        }
        String block() {
            StringBuilder sb = new StringBuilder();
            sb.append("FILE ").append(name).append('\n');
            sb.append(fmtLine("SHA8", sha8)).append('\n');
            sb.append(fmtLine("IDX_LEN", String.valueOf(idxLen))).append('\n');
            sb.append(fmtLine("IDX_CRC", crc)).append('\n');
            sb.append(fmtPt("IDX_P1", p1, pt1)).append('\n');
            sb.append(fmtPt("IDX_P2", p2, pt2)).append('\n');
            sb.append(fmtPt("IDX_P3", p3, pt3)).append('\n');
            sb.append(fmtPt("IDX_HEAD", head, HEAD)).append("     （边缘白，非偏移诊断用）\n");
            sb.append(fmtPt("IDX_TAIL", tail, TAIL)).append("   （同上）\n");
            return sb.toString();
        }
    }

    /** 从 PNG 文件反解索引缓冲并算数据。 */
    static Data fromPng(String name, byte[] png, Pt p1, Pt p2, Pt p3) throws Exception {
        PalettePngEncoder.Parsed p = PalettePngEncoder.parse(png);
        if (p == null) throw new IllegalStateException("PNG parse failed: " + name);
        if (p.width != W || p.height != H) {
            throw new IllegalStateException("size mismatch: " + p.width + "x" + p.height);
        }
        byte[] idx = p.indices;
        if (idx.length != IDX_LEN) throw new IllegalStateException("idx len=" + idx.length);
        String crc = String.format(java.util.Locale.ROOT, "%08x", crc32(idx));
        return new Data(name, sha8(png), idx.length, crc,
                hexRange(idx, p1.off(), 16), p1,
                hexRange(idx, p2.off(), 16), p2,
                hexRange(idx, p3.off(), 16), p3,
                hexRange(idx, HEAD.off(), 16), hexRange(idx, TAIL.off(), 16));
    }

    /** 自校验：CRC 确定性/敏感、采样点非均匀、偏移敏感、首末全白、格式串稳定。 */
    static void selfCheck(byte[] png, Data d, Pt[] pts) throws Exception {
        PalettePngEncoder.Parsed p = PalettePngEncoder.parse(png);
        byte[] idx = p.indices;

        // 1) CRC 确定性：连算两次同值
        long c1 = crc32(idx), c2 = crc32(idx);
        if (c1 != c2) throw new IllegalStateException("SELFCHECK CRC 非确定性");

        // 2) 单字节敏感：改一字节 CRC 必变
        byte[] mut = idx.clone();
        mut[IDX_LEN / 2] ^= 1;
        if (crc32(mut) == c1) throw new IllegalStateException("SELFCHECK CRC 单字节不敏感");

        // 3) 采样点非均匀：每个 IDX_P1/P2/P3 的 16B 内索引值种类 >=2
        for (Pt pt : pts) {
            int k = kinds(idx, pt.off(), 16);
            if (k < 2) throw new IllegalStateException("SELFCHECK 采样点均匀(全同) row=" + pt.row
                    + " col=" + pt.col + " kinds=" + k);
        }

        // 4) 偏移敏感：索引缓冲左移 1 字节后，IDX_P1 的 hex 必变
        byte[] shifted = new byte[IDX_LEN];
        System.arraycopy(idx, 1, shifted, 0, IDX_LEN - 1);
        shifted[IDX_LEN - 1] = 0;
        String p1orig = hexRange(idx, pts[0].off(), 16);
        String p1shft = hexRange(shifted, pts[0].off(), 16);
        if (p1orig.equals(p1shft))
            throw new IllegalStateException("SELFCHECK 偏移不敏感：shift by 1 后 IDX_P1 未变");

        // 5) HEAD/TAIL 全白：16 字节全为索引 3（hex 为 "03"×16 = 32 字符），且恒 32 字符
        for (String ht : new String[]{d.head, d.tail}) {
            if (ht.length() != 32 || !ht.matches("(03){16}"))
                throw new IllegalStateException("SELFCHECK HEAD/TAIL 非全白: " + ht);
            if (!ht.equals(hex(java.util.Arrays.copyOfRange(idx,
                    ht == d.head ? HEAD.off() : TAIL.off(),
                    (ht == d.head ? HEAD.off() : TAIL.off()) + 16))))
                throw new IllegalStateException("SELFCHECK HEAD/TAIL 与 hex() 不一致");
        }

        // 6) 格式串：字段名对齐列固定（前缀恒 12 字符），值无多余空格
        if (!fmtLine("SHA8", "01234567").equals("  SHA8      01234567"))
            throw new IllegalStateException("SELFCHECK 格式串 SHA8 漂移");
        if (!fmtLine("IDX_LEN", "423936").equals("  IDX_LEN   423936"))
            throw new IllegalStateException("SELFCHECK 格式串 IDX_LEN 漂移");
        if (!fmtLine("IDX_CRC", "01234567").equals("  IDX_CRC   01234567"))
            throw new IllegalStateException("SELFCHECK 格式串 IDX_CRC 漂移");
        if (!fmtPt("IDX_P1", "ab", new Pt(12, 34)).equals("  IDX_P1    ab     row=12 col=34"))
            throw new IllegalStateException("SELFCHECK 格式串 IDX_P1 漂移");
        if (!fmtLine("IDX_HEAD", "ab").equals("  IDX_HEAD  ab"))
            throw new IllegalStateException("SELFCHECK 格式串 IDX_HEAD 漂移");

        System.out.println("SELFCHECK OK crc=" + String.format(java.util.Locale.ROOT, "%08x", c1)
                + " mut_crc=" + String.format(java.util.Locale.ROOT, "%08x", crc32(mut))
                + " kinds(P1/P2/P3)=" + kinds(idx, pts[0].off(), 16) + "/"
                + kinds(idx, pts[1].off(), 16) + "/" + kinds(idx, pts[2].off(), 16)
                + " shift1:IDX_P1 changed=" + (!p1orig.equals(p1shft))
                + " head/tail=white fmt=stable");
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
        Data dn = fromPng("v39b2d-normal.png", prodN, N_P1, N_P2, N_P3);
        Data dp = fromPng("v39b2d-pure20.png", prodP, P_P1, P_P2, P_P3);

        StringBuilder all = new StringBuilder();
        all.append(dn.block()).append(dp.block());
        System.out.print(all.toString());

        selfCheck(prodN, dn, new Pt[]{N_P1, N_P2, N_P3});
        selfCheck(prodP, dp, new Pt[]{P_P1, P_P2, P_P3});

        if (args.length > 0) {
            FileOutputStream fos = new FileOutputStream(args[0]);
            try { fos.write(all.toString().getBytes(StandardCharsets.UTF_8)); }
            finally { fos.close(); }
            System.out.println("WROTE " + args[0]);
        }
        System.out.println("INDEX_CRC_TOOL_OK");
    }
}
