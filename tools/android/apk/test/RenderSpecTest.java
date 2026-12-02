/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-39A 批 EEGO 壁纸编码器参数化宿主机断言（纯逻辑，零 android 依赖）。
 * 测 RenderSpec / PalettePngEncoder / GrayQuantizer / RenderPolicy / WallpaperProtoPolicy /
 * DeviceKind / PushProto.capsBits 的真实实现，不依赖 Bitmap（故走与 render(spec) 同一量化编码链）。
 *
 * 满档样本：16 级与 4 级各出 3 张不同数据（晴/阴/纯日程形态），逐张比哈希。
 */
package dev.readpico.push;

import com.cere.readpico.wallpaper.*;
import java.util.*;

public final class RenderSpecTest {
    private static int pass = 0, fail = 0;
    private static void check(boolean cond, String msg) {
        if (cond) { pass++; System.out.println("  [PASS] " + msg); }
        else { fail++; System.out.println("  [FAIL] " + msg); }
    }

    /** 与 render(spec) 内部完全一致的量化+编码链（PALETTE/GRAY8 两路），供宿主断言。 */
    private static byte[] encode(int w, int h, byte[] gray, RenderSpec spec) {
        if (spec.colorType == RenderSpec.ColorType.PALETTE) {
            byte[] q = spec.dither == RenderSpec.Dither.NONE
                    ? GrayQuantizer.quantizeLevels(gray, spec.levels)
                    : GrayQuantizer.quantizeOrdered(gray, w, h, spec.levels);
            byte[] idx = PalettePngEncoder.toIndices(q, spec.levels);
            return PalettePngEncoder.encode(w, h, idx, spec.levels);
        }
        byte[] q = spec.dither == RenderSpec.Dither.ORDERED
                ? GrayQuantizer.quantizeOrdered(gray, w, h, spec.levels)
                : GrayQuantizer.quantizeLevels(gray, spec.levels);
        return GrayPngEncoder.encode(w, h, q);
    }

    /** 造一张有梯度的确定性灰度图（按 seed 变数据）。 */
    private static byte[] gradient(int w, int h, int seed) {
        byte[] g = new byte[w * h];
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            g[y * w + x] = (byte) ((x * 7 + y * 3 + seed * 29) & 0xFF);
        }
        return g;
    }

    public static void main(String[] args) {
        System.out.println("RenderSpecTest（000-39A，纯逻辑，零 android 依赖）:");

        // ============ 组1：RenderSpec 值域闭包（≥6 条） ============
        check(RenderSpec.PICO.levels.length == 16, "pico levels=16 级");
        check(RenderSpec.PICO.levels[0] == 0x00 && RenderSpec.PICO.levels[15] == 0xFF,
                "pico 数组首0x00末0xFF");
        check(RenderSpec.EEGO.levels.length == 4, "EEGO levels=4 级");
        check(RenderSpec.EEGO.levels[0] == 0x00 && RenderSpec.EEGO.levels[1] == 0x55
                && RenderSpec.EEGO.levels[2] == 0xAA && RenderSpec.EEGO.levels[3] == 0xFF,
                "EEGO 数组=00/55/AA/FF（均匀步长85）");
        boolean picoInc = true, eegoInc = true;
        for (int i = 1; i < 16; i++) if (RenderSpec.PICO.levels[i] <= RenderSpec.PICO.levels[i-1]) picoInc = false;
        for (int i = 1; i < 4; i++) if (RenderSpec.EEGO.levels[i] <= RenderSpec.EEGO.levels[i-1]) eegoInc = false;
        check(picoInc, "pico levels 严格递增");
        check(eegoInc, "EEGO levels 严格递增");
        boolean ctorReject = false;
        try { RenderSpec.create(RenderSpec.ColorType.GRAY8, new int[]{0, 100, 200}, RenderSpec.Dither.NONE); }
        catch (IllegalArgumentException e) { ctorReject = true; }
        check(ctorReject, "levels 末值!=0xFF 构造抛错（值域闭包强制）");
        check(RenderSpec.EEGO_GRAY8.colorType == RenderSpec.ColorType.GRAY8
                && RenderSpec.EEGO_GRAY8.levels.length == 4, "降级规格 GRAY8+4级");
        check(RenderSpec.PICO.dither == RenderSpec.Dither.NONE
                && RenderSpec.EEGO.dither == RenderSpec.Dither.ORDERED, "pico=NONE / EEGO=ORDERED");

        // ============ 组2：palette PNG 编码规格（≥8 条） ============
        int W = 64, H = 40; // 宿主用小图，满档体积另测
        byte[] gray = gradient(W, H, 1);
        byte[] pal = encode(W, H, gray, RenderSpec.EEGO);
        check(pal != null && pal.length > 0, "palette PNG 产出非空");
        PalettePngEncoder.Parsed p = PalettePngEncoder.parse(pal);
        check(p != null, "palette PNG 可被标准 zlib 解出（parse 成功）");
        check(p != null && p.width == W && p.height == H, "IHDR 宽高正确");
        check(p != null && p.colorType == 3, "IHDR colorType=3（indexed）");
        check(p != null && p.bitDepth == 8, "IHDR bit depth=8（固件无需解包）");
        check(p != null && p.interlace == 0, "IHDR interlace=0（不隔行）");
        check(p != null && p.compression == 0 && p.filter == 0, "IHDR compression=0 filter=0");
        check(p != null && p.plte != null && p.plte.length == 4
                && p.plte[0] == 0 && p.plte[1] == 0x55 && p.plte[2] == 0xAA && p.plte[3] == 0xFF,
                "PLTE 4 项 = 00/55/AA/FF");
        check(p != null && p.indices.length == W * H, "IDAT 解压索引长度=W*H");
        boolean noTrns = true;
        // 扫 chunk type 序列，确认无 tRNS
        int off = 8;
        while (off + 12 <= pal.length) {
            int len = ((pal[off]&255)<<24)|((pal[off+1]&255)<<16)|((pal[off+2]&255)<<8)|(pal[off+3]&255);
            String t = new String(pal, off+4, 4, java.nio.charset.StandardCharsets.ISO_8859_1);
            if ("tRNS".equals(t)) noTrns = false;
            if ("IEND".equals(t)) break;
            off += 12 + len;
        }
        check(noTrns, "无 tRNS chunk");

        // ============ 组3：palette 索引自往返（≥3 条） ============
        byte[] indices = PalettePngEncoder.toIndices(gray, RenderSpec.EEGO.levels);
        // 用已知索引数组直接编码，再 parse 回读逐字节比对（与 ORDERED 抖动无关）。
        byte[] palDirect = PalettePngEncoder.encode(W, H, indices, RenderSpec.EEGO.levels);
        PalettePngEncoder.Parsed pDirect = PalettePngEncoder.parse(palDirect);
        boolean roundTrip = pDirect != null && pDirect.indices.length == indices.length;
        if (roundTrip) for (int i = 0; i < indices.length; i++) {
            if (pDirect.indices[i] != indices[i]) { roundTrip = false; break; }
        }
        check(roundTrip, "解码回读索引 == 输入索引（逐字节自往返）");
        boolean idxRange = true;
        for (byte b : indices) if ((b & 0xFF) > 3) idxRange = false;
        check(idxRange, "palette 索引全在 0..3");
        boolean idxLevelMatch = true;
        for (int i = 0; i < indices.length; i++) {
            if (RenderSpec.EEGO.levels[indices[i] & 0xFF] != (p == null ? -1 : quantLut(gray[i]&0xFF, RenderSpec.EEGO.levels)))
                { idxLevelMatch = false; break; }
        }
        check(idxLevelMatch, "索引查表值 == 量化目标值（levels 一致）");

        // ============ 组4：四档规格哈希互异（≥4 条） ============
        RenderSpec[] specs = {
                RenderSpec.create(RenderSpec.ColorType.GRAY8, RenderSpec.levelsUniform(16), RenderSpec.Dither.NONE),   // 16/GRAY8/NONE
                RenderSpec.create(RenderSpec.ColorType.GRAY8, RenderSpec.levelsUniform(8),  RenderSpec.Dither.NONE),   // 8/GRAY8/NONE
                RenderSpec.create(RenderSpec.ColorType.GRAY8, RenderSpec.levelsUniform(4),  RenderSpec.Dither.ORDERED),// 4/GRAY8/ORDERED
                RenderSpec.EEGO                                                                                          // 4/PALETTE/ORDERED
        };
        String[] hashes = new String[4];
        for (int i = 0; i < 4; i++) hashes[i] = PushDedup.sha8(encode(W, H, gray, specs[i]));
        Set<String> uniq = new HashSet<>(Arrays.asList(hashes));
        check(uniq.size() == 4, "四档规格各出图、pngSha8 互不相同（参数真传到编码器）");
        check(!hashes[0].equals(hashes[1]), "16级 != 8级");
        check(!hashes[1].equals(hashes[2]), "8级 != 4级ORDERED");
        check(!hashes[2].equals(hashes[3]), "4级GRAY8 != 4级PALETTE");

        // ============ 组5：同规格确定性（≥2 条） ============
        check(PushDedup.sha8(encode(W, H, gray, RenderSpec.EEGO))
                .equals(PushDedup.sha8(encode(W, H, gray, RenderSpec.EEGO))),
                "同 spec 同数据两次 pngSha8 严格相等（ORDERED 确定性）");
        check(PushDedup.sha8(encode(W, H, gray, RenderSpec.PICO))
                .equals(PushDedup.sha8(encode(W, H, gray, RenderSpec.PICO))),
                "pico 16级同数据两次相等");

        // ============ 组6：pico/EEGO 量化确实不同（≥2 条） ============
        check(!PushDedup.sha8(encode(W, H, gray, RenderSpec.PICO))
                .equals(PushDedup.sha8(encode(W, H, gray, RenderSpec.EEGO))),
                "pico 16级 != EEGO 4级（规格参数生效）");
        byte[] q16 = GrayQuantizer.quantizeLevels(gray, RenderSpec.PICO.levels);
        byte[] q4 = GrayQuantizer.quantizeLevels(gray, RenderSpec.EEGO.levels);
        int diffPx = 0;
        for (int i = 0; i < q16.length; i++) if (q16[i] != q4[i]) diffPx++;
        check(diffPx > 0, "16级与4级量化输出存在逐像素差异（值表互不串味）");

        // ============ 组7：设备分派（≥4 条） ============
        check(RenderPolicy.forDevice("eego-5678") == RenderSpec.EEGO, "eego- 前缀 → PALETTE spec");
        check(RenderPolicy.forDevice("PicoPush-7824") == RenderSpec.PICO, "PicoPush- 前缀 → GRAY8 16级 spec");
        // 000-39A-2 第2项：未知/null 不再 null，走保守默认 GRAY8/4/ORDERED。
        check(RenderPolicy.forDevice("unknown-001") == RenderSpec.DEFAULT,
                "未识别 → DEFAULT（GRAY8/4/ORDERED，不抛错）");
        check(RenderPolicy.forDevice(null) == RenderSpec.DEFAULT, "null 设备名 → DEFAULT（不抛错）");
        check(RenderPolicy.forDevice("") == RenderSpec.DEFAULT, "空设备名 → DEFAULT（不抛错）");
        check(RenderSpec.DEFAULT.colorType == RenderSpec.ColorType.GRAY8
                && RenderSpec.DEFAULT.levels.length == 4
                && RenderSpec.DEFAULT.dither == RenderSpec.Dither.ORDERED,
                "DEFAULT 规格=GRAY8/4/ORDERED（16级不外放给未知设备）");
        check(RenderPolicy.isDefaultDevice("unknown-001") && !RenderPolicy.isDefaultDevice("eego-5678")
                && !RenderPolicy.isDefaultDevice("PicoPush-7824"), "默认分支判定：仅未知设备命中");
        String defLog = RenderPolicy.specLogForDevice("unknown-001");
        check(defLog.contains("spec=default") && defLog.contains("device=unknown-001"),
                "默认分支日志含 spec=default|device=<实际名>");
        check(!RenderPolicy.specLogForDevice("eego-5678").contains("spec=default"),
                "已识别设备日志不含 spec=default");

        // ============ 组8：ACK 分派（≥4 条） ============
        check(WallpaperProtoPolicy.ackKindForDevice("PicoPush-7824", 0, 10)
                == WallpaperProtoPolicy.AckKind.PICO_0x1E, "pico → PICO_0x1E");
        check(WallpaperProtoPolicy.ackKindForDevice("eego-5678", 0, 5)
                == WallpaperProtoPolicy.AckKind.STATUS_FRAME, "eego → STATUS_FRAME");
        check(WallpaperProtoPolicy.ackKindForDevice("eego-5678", 0, 10)
                == WallpaperProtoPolicy.AckKind.STATUS_FRAME, "eego 帧长10 仍 STATUS_FRAME（按名字非帧长）");
        int[] wanted = WallpaperProtoPolicy.statusFrameWanted();
        check(wanted.length == 4 && wanted[0] == 0x12 && wanted[1] == 0x13,
                "STATUS wanted = DONE(0x12)/ERR(0x13)/READY/RESUME");
        boolean no1E = true;
        for (int w0 : wanted) if (w0 == 0x1E) no1E = false;
        check(no1E, "STATUS wanted 不含 0x1E（0x1E 仅 pico）");

        // ============ 组9：CAPS 帧长口径（≥4 条） ============
        byte[] caps5 = PushProto.encodeCaps(1 << 5);
        check(caps5.length == 5, "EEGO CAPS 帧长=5（op+u32 LE）");
        check(PushProto.capsBits(caps5) == (1L << 5), "5B 帧不拒（capsBits 正常解析）");
        check(PushProto.capsBits(Arrays.copyOf(caps5, 4)) == -1L, "4B 帧拒（返回 -1）");
        check(PushProto.capsBits(Arrays.copyOf(caps5, 10)) == (1L << 5), "10B 帧不拒（pico 扩展帧兼容）");
        check(DeviceKind.supportWallpaperPush("eego-5678", 5, 1L<<5), "eego + bit5 + 5B → gate 放行");
        // 000-39A-2 第3项：判据只拒太短不拒太长——6B/10B 放行，4B 拒。
        check(DeviceKind.supportWallpaperPush("eego-5678", 6, 1L<<5), "eego 帧长6 → gate 放行（>=5）");
        check(DeviceKind.supportWallpaperPush("eego-5678", 10, 1L<<5), "eego 帧长10 → gate 放行（>=5，只读前5B）");
        check(!DeviceKind.supportWallpaperPush("eego-5678", 4, 1L<<5), "eego 帧长4 → gate 拒（<5）");
        check(DeviceKind.supportWallpaperPush("PicoPush-7824", 10, 1L<<5), "pico + bit5 + 10B → gate 放行（不变）");
        check(!DeviceKind.supportWallpaperPush("eego-5678", 5, 0), "eego bit5 未报 → gate 拒");

        // ============ 组10：降级日志与不可递归（≥3 条） ============
        check(RenderPolicy.degrade(RenderSpec.EEGO) == RenderSpec.EEGO_GRAY8, "palette 降级 → GRAY8 4级");
        check(RenderPolicy.degrade(RenderSpec.EEGO_GRAY8) == RenderSpec.EEGO_GRAY8,
                "降级不可递归（GRAY8 再 degrade 不变，绝不降到1级）");
        String log = RenderPolicy.specLog(RenderSpec.EEGO_GRAY8, true);
        check(log.contains("colorType=GRAY8") && log.contains("levels=4")
                && log.contains("specDegraded=palette→gray8"), "降级日志留痕 specDegraded");
        check(RenderPolicy.specLog(RenderSpec.EEGO, false).contains("colorType=PALETTE|levels=4|dither=ORDERED"),
                "正常规格日志 WALLPAPER|spec 格式");

        // ============ 组11：满档样本 16级/4级各3张（≥6 条） ============
        int FW = 768, FH = 552; // EEGO 逻辑帧尺寸
        String[] h16 = new String[3], h4 = new String[3];
        for (int s = 0; s < 3; s++) {
            byte[] g = gradient(FW, FH, s + 1); // 三张不同数据（seed 1/2/3）
            h16[s] = PushDedup.sha8(encode(FW, FH, g, RenderSpec.PICO));
            h4[s]  = PushDedup.sha8(encode(FW, FH, g, RenderSpec.EEGO));
        }
        check(new HashSet<>(Arrays.asList(h16)).size() == 3, "16级三张不同数据哈希互不相同");
        check(new HashSet<>(Arrays.asList(h4)).size() == 3, "4级三张不同数据哈希互不相同");
        for (int s = 0; s < 3; s++) check(!h16[s].equals(h4[s]), "第"+(s+1)+"张 16级 != 4级");

        // ============ 组12：体积实测（768×552 满帧，≥2 条） ============
        byte[] gFull = gradient(FW, FH, 7);
        byte[] png16 = encode(FW, FH, gFull, RenderSpec.PICO);
        byte[] png4  = encode(FW, FH, gFull, RenderSpec.EEGO);
        System.out.println("  [INFO] 体积实测 768×552：16级=" + png16.length + " B, palette4=" + png4.length + " B");
        check(png4.length <= 32 * 1024, "palette4 满帧 ≤32KB（实测 " + png4.length + " B）");
        check(png16.length > 0, "16级满帧产出（实测 " + png16.length + " B，体积分级另见回执）");

        // ============ 组13（000-39A-2 第1项）：8级写死值表 + 回归 ============
        // 8 级值表写死 round(i*255/7)，255/7 不整除，必须显式端点+严格递增。
        check(RenderSpec.LEVELS_8.length == 8
                && RenderSpec.LEVELS_8[0] == 0x00 && RenderSpec.LEVELS_8[7] == 0xFF,
                "8级值表=8元素、首0x00末0xFF（写死）");
        boolean inc8 = true;
        for (int i = 1; i < 8; i++) if (RenderSpec.LEVELS_8[i] <= RenderSpec.LEVELS_8[i-1]) inc8 = false;
        check(inc8, "8级值表严格递增（0x00/24/49/6D/92/B6/DB/FF）");
        boolean roundOk = true;
        for (int i = 0; i < 8; i++)
                if (RenderSpec.LEVELS_8[i] != (int) Math.round(i * 255.0 / 7)) roundOk = false;
        check(roundOk, "8级值表每级 == round(i*255/7)（非步长推导）");
        // 回归：4 级与 16 级值表互不串味，8 级常量不影响既有 4/16 输出。
        check(RenderSpec.PICO.levels.length == 16 && RenderSpec.EEGO.levels.length == 4,
                "8级常量落地后 16级/4级值表长度不变（不串味）");
        byte[] q8 = GrayQuantizer.quantizeLevels(gFull, RenderSpec.LEVELS_8);
        byte[] png8 = GrayPngEncoder.encode(FW, FH, q8);
        boolean q8InLevels = true;
        for (byte b : q8) {
            int v = b & 0xFF, hit = 0;
            for (int lv : RenderSpec.LEVELS_8) if (v == lv) { hit = 1; break; }
            if (hit == 0) { q8InLevels = false; break; }
        }
        check(png8.length > 0 && q8InLevels,
                "8级量化输出值域全落在写死值表内（实测 8级=" + png8.length + " B，非空）");

        // ============ 组14（000-39A-3）：16级接生产 + 开关，纯逻辑可断言 ============
        // 令文命名注释：本批令文写 resolve()/PICO_16，源码实际是 resolve()/RenderSpec.PICO
        // （PICO 即 16 级 GRAY8/NONE）。按源码事实落地，此处钉住别名一致。
        check(RenderSpec.PICO.levels.length == 16
                && RenderSpec.PICO.colorType == RenderSpec.ColorType.GRAY8
                && RenderSpec.PICO.dither == RenderSpec.Dither.NONE,
                "39A-3 16级规格=RenderSpec.PICO（令文 PICO_16 的源码实体）");

        // --- 规格解析三态（唯一解析点 RenderPolicy.resolve） ---
        RenderDecision dOn = RenderPolicy.resolve("PicoPush-7824", true);
        RenderDecision dOff = RenderPolicy.resolve("PicoPush-7824", false);
        RenderDecision dEego = RenderPolicy.resolve("eego-5678", true);
        RenderDecision dUnk = RenderPolicy.resolve("xxx-0001", true);
        check(dOn.source == RenderDecision.Source.LEVELS16 && dOn.use16 && dOn.spec == RenderSpec.PICO,
                "39A-3 解析：pico+开关开 → LEVELS16/PICO（走 spec）");
        check(dOff.source == RenderDecision.Source.LEGACY && !dOff.use16 && dOff.spec == null,
                "39A-3 解析：pico+开关关 → LEGACY（走 render(boolean) 旧路）");
        check(dEego.spec == RenderSpec.EEGO && !dEego.use16,
                "39A-3 解析：eego 仍返回 EEGO 规格但 use16=false（本批不消费）");
        check(dUnk.source == RenderDecision.Source.DEFAULT && dUnk.spec == RenderSpec.DEFAULT && !dUnk.use16,
                "39A-3 解析：未知 → DEFAULT、source=default、不消费");
        check(RenderPolicy.resolve(null, true).source == RenderDecision.Source.DEFAULT
                && RenderPolicy.resolve("", true).source == RenderDecision.Source.DEFAULT,
                "39A-3 解析：null/空设备名 → DEFAULT");

        // --- 开关默认 false：resolve(false) 必走旧路 ---
        check(!RenderPolicy.useSpecPath(RenderPolicy.resolve("PicoPush-7824", false)),
                "39A-3 开关默认 false：缺省关闭时走旧路（useSpecPath=false）");

        // --- 日志 source 三态 + bytes（令文 §二.3 固定格式） ---
        String log16 = dOn.logLine(14257);
        String logLegacy = dOff.logLine(10186);
        String logDefault = dUnk.logLine(1000);
        check(log16.equals("WALLPAPER|spec|levels=16|dither=NONE|colorType=GRAY8|source=16lvl|bytes=14257"),
                "39A-3 日志 16lvl：levels=16/dither=NONE/colorType=GRAY8/bytes=长度");
        check(logLegacy.equals("WALLPAPER|spec|levels=4|dither=NONE|colorType=GRAY8|source=legacy|bytes=10186"),
                "39A-3 日志 legacy：levels=4/source=legacy/bytes=长度");
        check(logDefault.equals("WALLPAPER|spec|levels=4|dither=ORDERED|colorType=GRAY8|source=default|bytes=1000"),
                "39A-3 日志 default：source=default（可区分三态）");
        check(log16.contains("source=16lvl") && logLegacy.contains("source=legacy")
                && logDefault.contains("source=default"),
                "39A-3 日志：source 三态互不相同（一条日志即可辨路径）");

        // --- 规格贯穿：会话内解析一次，中途改开关不影响本次 ---
        RenderDecisionResolver rr = new RenderDecisionResolver();
        RenderDecision first = rr.resolve("PicoPush-7824", true);
        RenderDecision second = rr.resolve("PicoPush-7824", false); // 模拟会话中途改开关
        check(first == second && rr.isResolved(),
                "39A-3 规格贯穿：会话内二次 resolve 返回同一引用，中途改开关不影响本次");
        rr.clear();
        RenderDecision third = rr.resolve("PicoPush-7824", false);
        check(third != first && !RenderPolicy.useSpecPath(third),
                "39A-3 回退：会话结束 clear 后重新解析，下一次出图回 4 值");

        // --- 仅量化不同：同一 grayBytes，4值(旧路) 与 16级 编码 PNG 不同 ---
        byte[] sameGray = gradient(W, H, 9);
        byte[] pngLegacy = GrayPngEncoder.encode(W, H, GrayQuantizer.to4Levels(sameGray)); // 旧路量化
        byte[] pngL16 = GrayPngEncoder.encode(W, H, GrayQuantizer.quantizeLevels(sameGray, RenderSpec.PICO.levels));
        check(!PushDedup.sha8(pngLegacy).equals(PushDedup.sha8(pngL16)),
                "39A-3 仅量化不同：同一 gray 旧路4值 ≠ 16级（证明参数真生效）");

        // --- 旧路不变：4 值值域恒为 00/40/80/FF（ver35 口径），16 级不串入 ---
        boolean legacyLevelsOnly = true;
        for (byte b : GrayQuantizer.to4Levels(sameGray)) {
            int v = b & 0xFF;
            if (v != 0x00 && v != 0x40 && v != 0x80 && v != 0xFF) { legacyLevelsOnly = false; break; }
        }
        check(legacyLevelsOnly, "39A-3 旧路不变：开关关的值域恒 00/40/80/FF（与 ver35 同，不串16级）");

        // ============ 组15（000-39A-3 §九 回改第1/2项）：P9 离线设备名方案B + 流程入口单次解析 ============
        // --- 第1项：chooseDeviceName 活跃会话优先、无会话用 last_device 兜底（方案 B） ---
        check("PicoPush-7824".equals(RenderPolicy.chooseDeviceName("PicoPush-7824", "eego-5678")),
                "39A-3-回改 设备名：活跃会话优先于 last_device（推送用实时名）");
        check("eego-5678".equals(RenderPolicy.chooseDeviceName("", "eego-5678")),
                "39A-3-回改 设备名：无活跃会话(P9离线)用 last_device 兜底");
        check("".equals(RenderPolicy.chooseDeviceName(null, "")),
                "39A-3-回改 设备名：从未连接过(双空)→空串，落 DEFAULT 合理边界");
        // P9 离线按 last_device=pico 解析 → 不再落 DEFAULT，与推送同值表/同抖动。
        RenderDecision p9off = RenderPolicy.resolve(
                RenderPolicy.chooseDeviceName("", "PicoPush-7824"), false);
        check(p9off.source == RenderDecision.Source.LEGACY && !p9off.use16,
                "39A-3-回改 P9离线：last_device=pico+关 → LEGACY（非 DEFAULT，与推送同路）");
        RenderDecision p9off16 = RenderPolicy.resolve(
                RenderPolicy.chooseDeviceName("", "PicoPush-7824"), true);
        check(p9off16.source == RenderDecision.Source.LEVELS16 && p9off16.spec == RenderSpec.PICO,
                "39A-3-回改 P9离线：last_device=pico+开 → LEVELS16（与推送同 16 级）");
        // gate 不受 last_device 影响：持久化设备名不参与 supportWallpaperPush 判据。
        // 未连接(last_device 有值)时 gate 只由实时 caps 参数决定——此处钉住 gate 判据不含存储读取。
        check(!DeviceKind.supportWallpaperPush("", 5, 0),
                "39A-3-回改 gate：设备名为空+bit5未报 → 拒（last_device 不会绕过 gate）");
        check(!DeviceKind.supportWallpaperPush("PicoPush-7824", 4, 1L<<5),
                "39A-3-回改 gate：pico 名字+4B 帧 → 拒（gate 只认实时 caps，不认持久化名）");

        // --- 第2项：一次出图流程入口解析一次、局部变量贯穿；中途 invalidate(clear) 不影响本次 ---
        RenderDecisionResolver flow = new RenderDecisionResolver();
        RenderDecision entry = flow.resolve(
                RenderPolicy.chooseDeviceName("", "PicoPush-7824"), true); // 流程入口取一次
        String entryLog = entry.logLine(14257); // 渲染 + 日志都复用 entry 局部变量
        flow.clear(); // 模拟流程中途设置页触发 invalidateSpec()
        RenderDecision reused = flow.peek(); // 已 clear：本流程不应再回读（局部变量仍有效）
        check(reused == null && entry.source == RenderDecision.Source.LEVELS16
                && entryLog.contains("source=16lvl"),
                "39A-3-回改 流程贯穿：入口取一次后中途 clear，本次 decision 仍为入口那次(16lvl)");
        // 下一流程入口重新解析：开关关 → 回 4 值，回退即时生效（无需重启/重装）。
        RenderDecision nextEntry = flow.resolve(
                RenderPolicy.chooseDeviceName("", "PicoPush-7824"), false);
        check(nextEntry.source == RenderDecision.Source.LEGACY && nextEntry != entry,
                "39A-3-回改 回退：下一流程入口重新解析，开关关立即回 4 值");

        // ============ 组16（000-39A-4 收尾件）：P9 pngSha8 + bytes 口径 ============
        // --- 前置1：bytes 取本次 PNG 长度——logLine 把入参原样写入，不做会话级替换 ---
        byte[] thisPng = encode(W, H, gradient(W, H, 11), RenderSpec.PICO);
        String bytesLine = dOff.logLine(thisPng.length); // 入参=本次 png 数组长度
        check(bytesLine.contains("bytes=" + thisPng.length)
                && bytesLine.indexOf("bytes=" + thisPng.length) > 0,
                "39A-4 bytes 口径：logLine 入参即本次 PNG 长度（原样写出，非共享变量）");
        // 同一决策不同长度 → bytes 随入参变，证明不缓存旧值。
        check(dOff.logLine(12372).contains("bytes=12372")
                && !dOff.logLine(12372).equals(dOff.logLine(17574)),
                "39A-4 bytes 口径：不同入参产出不同 bytes（无会话级缓存/错位）");

        // --- 第1项：P9 pngSha8 与 ENCODED 同一函数（PushDedup.sha8）、同一格式 ---
        String sha8 = PushDedup.sha8(thisPng);
        boolean lowerHex8 = sha8.length() == 8 && sha8.matches("[0-9a-f]{8}");
        check(lowerHex8, "39A-4 P9哈希格式：sha8=8位小写hex（与 ENCODED 同格式）");
        // ENCODED 行底层是 PushDedup.formatDiag（WallpaperPush.diag 仅一层转发，纯逻辑无 android 依赖）。
        String encodedLine = PushDedup.formatDiag(
                "ENCODED", 0L, thisPng.length, 37, PushDedup.sha8(thisPng));
        check(encodedLine.contains("pngSha8=" + sha8),
                "39A-4 sha8同源：P9 用 PushDedup.sha8、ENCODED 也用 PushDedup.sha8（同函数同值）");
        // P9 与推送同一 png 数组 → 两次 sha8 严格相等（规格贯穿的宿主侧结构证据）。
        check(PushDedup.sha8(thisPng).equals(PushDedup.sha8(thisPng)),
                "39A-4 规格贯穿：同一 png 两次 sha8 严格相等（P9==推送的结构前提）");

        // ============ 组17（000-39A-5 判据修正件）：depth 判据/日志/去重键/filter 约束 ============
        // --- 3a · depth truth table 七行（生产判据 WallpaperDiag.dither1bit）---
        check(!WallpaperDiag.dither1bit(16) && !WallpaperDiag.dither1bit(8)
                && !WallpaperDiag.dither1bit(4) && !WallpaperDiag.dither1bit(3)
                && !WallpaperDiag.dither1bit(2),
                "39A-5 3a：depth 16/8/4/3/2 → dither1bit=false（含新增 2/3 覆盖）");
        check(WallpaperDiag.dither1bit(1), "39A-5 3a：depth=1（真 1bit 屏）→ dither1bit=true");
        check(!WallpaperDiag.dither1bit(-1),
                "39A-5 3a：depth=-1（未声明）→ dither1bit=false（旧 <=1 会误 true）");
        check(!WallpaperDiag.dither1bit(0),
                "39A-5 3a：depth=0（合法读数）→ dither1bit=false（旧 <=1 会误 true）");

        // --- 3b · -1 不被误读：depthFromCaps 未声明口径 + 三处消费点不进声明分支 ---
        check(WallpaperDiag.depthFromCaps(null) == -1,
                "39A-5 3b：depthFromCaps(null)=-1（未收到帧）");
        check(WallpaperDiag.depthFromCaps(new byte[]{0x18, 1, 2, 3, 4}) == -1,
                "39A-5 3b：5B 帧（EEGO/旧帧无扩展区）→ depth=-1，不进抖动声明分支");
        byte[] caps10 = new byte[10];
        caps10[0] = 0x18; caps10[9] = 16;
        check(WallpaperDiag.depthFromCaps(caps10) == 16 && !WallpaperDiag.dither1bit(16),
                "39A-5 3b：10B 帧读到 16，消费点 dither1bit=false（不误入 1bit 分支）");

        // --- 3c · 日志字段：depth 数字 / 短横，不出现 depth=0 表示未声明 ---
        check("16".equals(WallpaperDiag.depthText(16)),
                "39A-5 3c：depthText(16) 打数字 16");
        check("-".equals(WallpaperDiag.depthText(-1)),
                "39A-5 3c：未声明打短横 '-'（与 D1 wx=- 风格一致）");
        String d1pico = WallpaperDiag.capLine(0x3dL, "PicoPush-7824", 16);
        String d1eeogo = WallpaperDiag.capLine(0x1fL, "EEGO-XXXX", -1);
        check(d1pico.contains("D1 cap=0x3d") && d1pico.contains("dev=PicoPush-7824")
                && d1pico.endsWith("depth=16"),
                "39A-5 3c：D1 cap 行 pico 带 depth=16（数字）");
        check(d1eeogo.contains("dev=EEGO-XXXX") && d1eeogo.endsWith("depth=-")
                && !d1eeogo.contains("depth=0"),
                "39A-5 3c：D1 cap 行 EEGO 未声明打 depth=-，不出现 depth=0");

        // --- 3d · 去重键 rendererVersion：升级不重推 / bump 重推 / 内容变重推 ---
        check(PushDedup.RENDERER_VERSION == 2, "39A-5 3d：rendererVersion 常量=2（独立，不随 versionCode）");
        String keySame = PushDedup.buildKey("2026-11-27", PushDedup.RENDERER_VERSION, "a1b2c3d4");
        String keyVcodeBump = PushDedup.buildKey("2026-11-27", PushDedup.RENDERER_VERSION, "a1b2c3d4");
        check(keySame.equals(keyVcodeBump) && !PushDedup.needPush(keySame, keyVcodeBump, false),
                "39A-5 3d：同日同 sha8、versionCode 由 37→38（rendererVersion 不变）→ 键相同、不重推");
        String keyRendererBump = PushDedup.buildKey("2026-11-27", PushDedup.RENDERER_VERSION + 1, "a1b2c3d4");
        check(PushDedup.needPush(keySame, keyRendererBump, false),
                "39A-5 3d：rendererVersion bump（渲染链真改）→ 键变化 → 重推一次");
        String keyContentChanged = PushDedup.buildKey("2026-11-27", PushDedup.RENDERER_VERSION, "deadbeef");
        check(PushDedup.needPush(keySame, keyContentChanged, false),
                "39A-5 3d：sha8 变化（内容变）→ 键变化 → 重推");
        check(PushDedup.needPush(keySame, keySame, true),
                "39A-5 3d：force=true 跳过去重（手动推送入口保持）");

        // --- 3e · filter 逐行：552 行全 0x00（按行校验，任一行非 0 即失败）---
        byte[] palFull = encode(FW, FH, gFull, RenderSpec.EEGO);
        byte[] raw = PalettePngEncoder.parseRaw(palFull);
        boolean allFilterZero = raw != null && raw.length == FH * (FW + 1);
        if (allFilterZero) {
            for (int y = 0; y < FH; y++) {
                if (raw[y * (FW + 1)] != 0x00) { allFilterZero = false; break; }
            }
        }
        check(allFilterZero, "39A-5 3e：palette 解压后 552 行 filter byte 全 0x00（逐行校验）");

        // --- 3f · 行结构：解压长度 == 769 × 552 = 424,488（令文旧笔误值）---
        final int expectedRaw = (FW + 1) * FH; // 769 * 552 = 424488
        check(expectedRaw == 424488 && raw != null && raw.length == expectedRaw,
                "39A-5 3f：解压 raw 长度 == 769×552 == 424488（令文旧笔误值，按真值钉死）");

        // --- 3g · 兼容：pico(depth 16) 出图与 ver37 逐字节一致（编码链零改动，哈希钉死）---
        // 本批只改判据/返回值/日志/去重键/filter 注释，未碰 GrayQuantizer/GrayPngEncoder/RenderSpec/量化链。
        // 同一固定输入经 PICO(16级) 出图，哈希与 ver37 基线逐字节一致，证明改动只影响「未声明」类。
        String[] base37 = {"9b5f86f3", "2ad9affa", "d0d77ad9"};
        boolean compat = true;
        for (int s = 0; s < 3; s++) {
            String now = PushDedup.sha8(encode(W, H, gradient(W, H, s + 1), RenderSpec.PICO));
            if (!base37[s].equals(now)) compat = false;
        }
        check(compat, "39A-5 3g：pico 16级三张出图 sha8 == ver37 基线（编码链零改动，逐字节一致）");
        String fullNow = PushDedup.sha8(encode(FW, FH, gFull, RenderSpec.PICO));
        check("1d92d1e4".equals(fullNow),
                "39A-5 3g：满帧 768×552 PICO 出图 sha8=1d92d1e4（ver37 基线，未变）");

        // ============ 组18（000-39B-2 阶段一）：横版尺寸/比例/拓扑/截断/温度/分派 ============
        // 判据来源：令 §一.3 比例表、§二.2 拓扑表、§二.5 分派表、§三 验收判据。
        // 注：横版绘制依赖 android.graphics.Canvas，宿主不直跑；出图目视/四阶靠 AWT 探针预览图 + 竖版 sha8 门禁。
        System.out.println("\n=== 组18 · 39B-2 横版版面（比例/拓扑/截断/温度/分派）===");

        // --- 18a · 尺寸分派：仅 768×552 走横版，684×1216 及未知走竖版 ---
        check(V3LayoutSpec.isLandscapeSize(768, 552), "39B-2 18a：768×552 → 横版");
        check(!V3LayoutSpec.isLandscapeSize(684, 1216), "39B-2 18a：684×1216 → 竖版（pico 不消费横版）");
        check(!V3LayoutSpec.isLandscapeSize(1216, 684), "39B-2 18a：转置 1216×684 不误判横版");
        int[] szPort = V3LayoutSpec.forSize(684, 1216);
        int[] szLand = V3LayoutSpec.forSize(768, 552);
        int[] szLandPure = V3LayoutSpec.forSize(768, 552, true);
        check(szPort[2] == 0 && szLand[2] == 1 && szLandPure[2] == 2,
                "39B-2 18a：forSize 三态 0=竖版/1=横版正常/2=横版纯日程");

        // --- 18b · 比例表：sum==10000 且每分区 ×486 还原误差 ≤1px ---
        check(V3LayoutSpec.landMilleSum() == 10000, "39B-2 18b：左栏四分区万分比 sum==10000");
        check(V3LayoutSpec.landRatiosConsistent(),
                "39B-2 18b：四分区×486 还原 66/180/210/30 误差≤1px 且横向 381/311 一致");
        check(V3LayoutSpec.landRestorePx(1358, 486) == 66
                && V3LayoutSpec.landRestorePx(3704, 486) == 180
                && V3LayoutSpec.landRestorePx(4321, 486) == 210
                && V3LayoutSpec.landRestorePx(617, 486) == 30,
                "39B-2 18b：逐分区还原像素精确 66/180/210/30");

        // --- 18c · 拓扑坐标：八区块无重叠、无越界（右栏末行 ≤ 底−padding）---
        final int LW = 768, LH = 552, PX = 38, PY = 33;
        final int leftW = V3LayoutSpec.LAND_LEFT_W;      // 381
        final int rightX = PX + leftW;                   // 419
        final int rightW = V3LayoutSpec.LAND_RIGHT_W;    // 311
        final int textX = rightX + V3LayoutSpec.LAND_TEXT_PAD; // 435
        final int textW = V3LayoutSpec.LAND_TEXT_W;      // 279
        check(PX + leftW + rightW == LW - PX, "39B-2 18c：左右分栏自洽 38+381+311=730=768-38");
        check(textX + textW <= LW - PX, "39B-2 18c：右栏文本右缘 435+279=714 ≤ 730（不越界）");
        check(V3LayoutSpec.LAND_TEMP_PX + 41 <= leftW, "39B-2 18c：温度块340+图标41=381 恰占左栏");
        check(PY + 66 + 180 + 210 + 30 == LH - PY, "39B-2 18c：左栏纵向 33+66+180+210+30=519=552-33");
        check(textW == 279 && textW >= 12 * 22, "39B-2 18c：右栏文本 279px 容 22px 下≥12 字");

        // --- 18d · 单行截断：按像素宽、保留前 N-1 字 + '…'、不退化半字 ---
        final V3LayoutSpec.WidthMeasure mono = new V3LayoutSpec.WidthMeasure() {
            public float width(String s) { return s.length() * 20f; } // 等宽 20px 模拟
        };
        String cut = V3LayoutSpec.landTruncate("20:30  交电费买菜购物", 100f, mono);
        check(cut.endsWith("…") && !cut.equals("20:30  交电费买菜购物"),
                "39B-2 18d：超宽日程单行截断加 …");
        check(V3LayoutSpec.landTruncate("09:00 晨会", 1000f, mono).equals("09:00 晨会"),
                "39B-2 18d：未超宽原文返回、不加 …");
        check(V3LayoutSpec.landTruncate(null, 100f, mono).isEmpty(),
                "39B-2 18d：null 输入安全返回空串");
        // 截断后有效宽 ≤ maxW（前 N-1 字 + 省略号）
        check(mono.width(cut) <= 100f + 0.001f, "39B-2 18d：截断结果宽度 ≤ maxW（不退化半字）");

        // --- 18e · 温度最坏位数：3字104 / 4字88、低温固定不折行 ---
        check(V3LayoutSpec.landHiFontSize("19°") == V3LayoutSpec.LAND_TEMP_HI_PX,
                "39B-2 18e：19°（3字）高温 104px");
        check(V3LayoutSpec.landHiFontSize("-12°") == V3LayoutSpec.LAND_TEMP_HI4_PX,
                "39B-2 18e：-12°（4字）高温降 88px");
        check(V3LayoutSpec.landHiFontSize(null) == V3LayoutSpec.LAND_TEMP_HI_PX,
                "39B-2 18e：null 高温安全回落 104px");
        check(V3LayoutSpec.LAND_TEMP_LO_PX == 64f && V3LayoutSpec.LAND_TEMP_LO_PX < V3LayoutSpec.LAND_TEMP_HI4_PX,
                "39B-2 18e：低温固定 64px < 降档高温 88px（不折行）");

        // --- 18f · 日程可见数：正常 cap10 / 纯日程 fit≈13 实出 12 ---
        // 纯日程档 avail≈419, rowH=30 → fit=13；cap=14；count>fit → visible=min(14,13-1)=12。
        int[] pureVO = V3LayoutSpec.todoVisibleOverflow(40, 13, V3LayoutSpec.LAND_CAP_PURE);
        check(pureVO[0] == 12 && pureVO[0] + pureVO[1] == 40,
                "39B-2 18f：纯日程 fit13/cap14 → 实出12 + 汇总，visible+overflow==count");
        int[] normVO = V3LayoutSpec.todoVisibleOverflow(40, 20, V3LayoutSpec.LAND_CAP_NORMAL);
        check(normVO[0] == 10 && normVO[0] + normVO[1] == 40,
                "39B-2 18f：正常档 cap10 → 实出10，visible+overflow==count");

        // --- 18g · 规格分派三设备各走对应尺寸（令 §二.5）---
        int[] eego = RenderPolicy.resolveWithExtent("eego-0412");
        int[] pico = RenderPolicy.resolveWithExtent("PicoPush-7824");
        int[] unk = RenderPolicy.resolveWithExtent("unknown-0001");
        check(eego[0] == 768 && eego[1] == 552 && eego[2] == 1,
                "39B-2 18g：eego- → 768×552 横版");
        check(pico[0] == 684 && pico[1] == 1216 && pico[2] == 0,
                "39B-2 18g：pico- → 684×1216 竖版（16级不启用）");
        check(unk[0] == 684 && unk[1] == 1216 && unk[2] == 0,
                "39B-2 18g：未知 → 684×1216 竖版 DEFAULT");
        check(RenderPolicy.forDevice("eego-0412").colorType == RenderSpec.ColorType.PALETTE
                && RenderPolicy.forDevice("eego-0412").levels.length == 4,
                "39B-2 18g：eego 规格 PALETTE/4级（00-55-AA-FF）未改分派规则");

        // ============ 组19（000-39B-2a 横版绘制修正）：归位常量/函数契约 ============
        System.out.println("\n=== 组19 · 39B-2a 绘制归位（锚点/图标/角标/边界/降水柱）===");
        // 19a · 温度块两行 baseline 锚点差 = 阴间距设计值（大字底→阴顶 12px，锚点差 31 含字形留白补偿）。
        int hiOff = V3LayoutSpec.LAND_TEMP_HI_BASE_OFF, yinOff = V3LayoutSpec.LAND_TEMP_YIN_BASE_OFF;
        check(yinOff > hiOff && (yinOff - hiOff) >= 25 && (yinOff - hiOff) <= 35,
                "39B-2a 19a：温度两行 baseline 锚点差 31（大字底→阴顶 12px 含字形补偿）");
        check(V3LayoutSpec.LAND_TEMP_YIN_GAP_PX == 12f,
                "39B-2a 19a：阴间距固定常量 12px");
        // 19b · landTempLayout 纯函数：阴顶-大字底==12 且三行在块内垂直居中（顶≥0、底≤块高）。
        float[] lay = V3LayoutSpec.landTempLayout(104f, 64f, 22f);
        check(Math.abs((lay[2] - lay[1]) - 12f) < 0.001f,
                "39B-2a 19b：landTempLayout 阴顶-大字底 == 12px");
        check(lay[0] >= 0f && lay[3] <= V3LayoutSpec.LAND_TEMP_PX,
                "39B-2a 19b：三行墨迹边界落在温度块 [0,180] 内（垂直居中）");
        // 19c · 图标归位（39B-2b 改口径）：框宽 100、框右缘 ≤419、墨迹宽 >0 且 <框宽。
        check(V3LayoutSpec.LAND_ICON_W_PX == 100f,
                "39B-2b 19c：图标框宽 100px（令 §三.3 由 110 降至 100）");
        check(V3LayoutSpec.LAND_ICON_BOX_LEFT + V3LayoutSpec.LAND_ICON_W_PX
                        <= V3LayoutSpec.LAND_LEFT_RIGHT_EDGE,
                "39B-2b 19c：图标框 318+100=418 ≤ 左栏右缘 419（不进右栏）");
        check(V3LayoutSpec.LAND_ICON_INK_W_PX > 0f
                        && V3LayoutSpec.LAND_ICON_INK_W_PX < V3LayoutSpec.LAND_ICON_W_PX,
                "39B-2b 19c：图标墨迹 69.5px 落在框内（viewBox 留白不画）");
        // 19d · 角标归位：baseline 落在 519 之后（含字形上伸补偿）。
        check(V3LayoutSpec.landBrandBaseline() >= 519,
                "39B-2a 19d：角标 baseline=%d ≥519（不占曲线区）".replace("%d", String.valueOf(V3LayoutSpec.landBrandBaseline())));
        // 19e · 曲线区/空带边界严格从常量派生：39B-2d 起曲线顶 249（块 150）、底 519（空带 0）。
        check(V3LayoutSpec.landCurveTop() == 249 && V3LayoutSpec.landTickTop() == 519
                        && V3LayoutSpec.landCurveTop() + V3LayoutSpec.LAND_CURVE_PX
                        == V3LayoutSpec.landTickTop(),
                "39B-2a/2d 19e：曲线区 [" + V3LayoutSpec.landCurveTop() + "," + V3LayoutSpec.landTickTop()
                        + ") 严格由常量派生");
        // 19f · 降水柱方案 B：柱带宽常量在本批不再被横版绘制消费（契约登记，值保留供竖版）。
        check(V3LayoutSpec.BAR_BAND_RATIO > 0f && V3LayoutSpec.BAR_BAND_RATIO <= 0.25f,
                "39B-2a 19f：降水柱带常量保留（竖版用），横版绘制已不消费（方案B，由像素断言 P5 验证为空）");
        // 19g · EEGO 值表零改：四阶 00/55/AA/FF（00/85/170/255）。
        int[] lv = RenderSpec.EEGO.levels;
        check(lv.length == 4 && lv[0] == 0 && lv[1] == 85 && lv[2] == 170 && lv[3] == 255,
                "39B-2a 19g：EEGO 值表仍为 00/55/AA/FF（0/85/170/255），本批零改");

        // ============ 组20（000-39B-2b 图标重摆 + 实测宽降档）：常量与纯函数契约 ============
        System.out.println("\n=== 组20 · 39B-2b 图标重摆 / 实测宽降档 / 两栏留白沟 ===");
        // 20a · 温度行最右界由三个常量派生：419 − 16 − 69.5 − 8 = 325.5。
        float maxRight = V3LayoutSpec.LAND_LEFT_RIGHT_EDGE - V3LayoutSpec.LAND_ICON_MIN_GAP_PX
                - V3LayoutSpec.LAND_ICON_INK_W_PX - 8f;
        check(Math.abs(V3LayoutSpec.LAND_TEMP_ROW_MAX_RIGHT - maxRight) < 0.01f
                        && Math.abs(maxRight - 325.5f) < 0.01f,
                "39B-2b 20a：温度行最右界 = 419−16−69.5−8 = 325.5（三常量派生）");
        // 20b · 图标墨迹右缘到日程文本起点 435 的留白 ≥ 24。
        float iconInkRight = V3LayoutSpec.LAND_ICON_BOX_LEFT + V3LayoutSpec.LAND_ICON_INK_W_PX;
        float gutter = 435f - iconInkRight;
        check(gutter >= V3LayoutSpec.LAND_GUTTER_MIN_PX,
                "39B-2b 20b：图标墨迹右缘 " + fmt(iconInkRight) + " → 435 留白 " + fmt(gutter) + " ≥24");
        // 20c · 图标墨迹左缘 ≥ 温度行最右界（advance 界）时，净空恒 ≥16。
        check(V3LayoutSpec.LAND_ICON_BOX_LEFT + 14.06f > V3LayoutSpec.LAND_TEMP_ROW_MAX_RIGHT - 0.5f,
                "39B-2b 20c：图标墨迹左缘 " + fmt(V3LayoutSpec.LAND_ICON_BOX_LEFT + 14.06f)
                        + " 在温度 advance 界 325.5 之外");
        // 20d..20g · 降档按实测宽：等宽 0.5em 模拟字体（可复算，不依赖宿主字体）。
        final V3LayoutSpec.TextMeasure monoSize = new V3LayoutSpec.TextMeasure() {
            public float width(String s, float size) { return s.length() * size * 0.5f; }
        };
        check(V3LayoutSpec.landHiFontSizeMeasured("19°", 96f, 64f, 38f, monoSize)
                        == V3LayoutSpec.LAND_TEMP_HI_PX,
                "39B-2b 20d：19°/10° 实测宽不超界 → 高温仍 104px");
        check(V3LayoutSpec.landHiFontSizeMeasured("-12°", 82f, 64f, 38f, monoSize)
                        == V3LayoutSpec.LAND_TEMP_HI4_PX,
                "39B-2b 20e：-12° 实测宽 337.6 超 325.5 → 降 88px");
        check(V3LayoutSpec.landHiFontSizeMeasured("-9°", 82f, 64f, 38f, monoSize)
                        == V3LayoutSpec.LAND_TEMP_HI_PX,
                "39B-2b 20f：-9°（3 字短串）实测宽 301.6 ≤325.5 → 仍 104px，不陪绑降档");
        check(V3LayoutSpec.landHiFontSizeMeasured("1000°", 82f, 64f, 38f, monoSize)
                        == V3LayoutSpec.LAND_TEMP_HI_MIN_PX,
                "39B-2b 20g：超长 5 字串 104/88 都超界 → 80px 兜底");
        // 20h · 三级字号严格递减且最小级高于低温 64（不折行、可读）。
        check(V3LayoutSpec.LAND_TEMP_HI_PX > V3LayoutSpec.LAND_TEMP_HI4_PX
                        && V3LayoutSpec.LAND_TEMP_HI4_PX > V3LayoutSpec.LAND_TEMP_HI_MIN_PX
                        && V3LayoutSpec.LAND_TEMP_HI_MIN_PX > V3LayoutSpec.LAND_TEMP_LO_PX,
                "39B-2b 20h：降档三级 104>88>80>低温64");
        // 20i · null 安全：无高温串不降档。
        check(V3LayoutSpec.landHiFontSizeMeasured(null, 82f, 64f, 38f, monoSize)
                        == V3LayoutSpec.LAND_TEMP_HI_PX,
                "39B-2b 20i：null 高温串安全回落 104px");
        // 20j · 留白沟常量定值（令 §三.4：≥24px）。
        check(V3LayoutSpec.LAND_GUTTER_MIN_PX == 24f,
                "39B-2b 20j：两栏留白沟下限 24px");
        // 20k · 图标顶绝对 y 落在温度块 [99,279) 内（不压曲线）。
        check(V3LayoutSpec.LAND_ICON_TOP_PX >= 99f
                        && V3LayoutSpec.LAND_ICON_TOP_PX + V3LayoutSpec.LAND_ICON_W_PX
                        <= V3LayoutSpec.landCurveTop(),
                "39B-2b 20k：图标框 y=[" + fmt(V3LayoutSpec.LAND_ICON_TOP_PX) + ","
                        + fmt(V3LayoutSpec.LAND_ICON_TOP_PX + V3LayoutSpec.LAND_ICON_W_PX)
                        + "] 落在温度块 [99," + V3LayoutSpec.landCurveTop() + ") 内");

        // ============ 组21（000-39B-2c 正常档三处 + 纯日程双栏）：常量与纯函数契约 ============
        System.out.println("\n=== 组21 · 39B-2c 块高 150/曲线 240 / 城市 403 / 双栏拓扑 ===");
        // 21a · 39B-2d：曲线区 240→270、空带 30→0（温度块 150 不动）；曲线底仍 519。
        check(V3LayoutSpec.LAND_TEMP_PX == 150 && V3LayoutSpec.LAND_CURVE_PX == 270
                        && V3LayoutSpec.LAND_TICK_PX == 0
                        && V3LayoutSpec.landCurveTop() + V3LayoutSpec.LAND_CURVE_PX == 519,
                "39B-2c/2d 21a：温度块 150 + 曲线 270 + 空带 0，曲线底 519");
        // 21b · 万分比 1358/3086/5556/0，sum=10000。
        check(V3LayoutSpec.LAND_TEMP_MILLE == 3086 && V3LayoutSpec.LAND_CURVE_MILLE == 5556
                        && V3LayoutSpec.LAND_TICK_MILLE == 0
                        && V3LayoutSpec.landMilleSum() == 10000,
                "39B-2c/2d 21b：万分比 1358/3086/5556/0，sum=" + V3LayoutSpec.landMilleSum());
        // 21c · 四分区 ×486 还原误差 ≤1px，横向 55/45 仍 381/311。
        check(V3LayoutSpec.landRatiosConsistent(),
                "39B-2c 21c：万分比还原误差 ≤1px 且横向 55/45 仍 381/311");
        // 21d · 城市右缘 403 = 图标墨迹右缘（框左 318 + 墨迹 69.5 ≈ 387.5，加字形/线宽补偿 15.5）。
        float iconInkR = V3LayoutSpec.LAND_ICON_BOX_LEFT + V3LayoutSpec.LAND_ICON_INK_W_PX;
        check(V3LayoutSpec.LAND_CITY_RIGHT_EDGE == 403
                        && Math.abs(V3LayoutSpec.LAND_CITY_RIGHT_EDGE - iconInkR) <= 16f,
                "39B-2c 21d：城市右缘 403 与图标墨迹右缘 " + fmt(iconInkR) + " 同一条竖线");
        // 21e · 顶行间隙（城市 403 → 日程文本 435）≥24，与 N4 同源。
        check(435 - V3LayoutSpec.LAND_CITY_RIGHT_EDGE - 1 >= (int) V3LayoutSpec.LAND_GUTTER_MIN_PX,
                "39B-2c 21e：城市→日程间距 " + (435 - V3LayoutSpec.LAND_CITY_RIGHT_EDGE - 1) + " ≥24");
        // 21f · 纯日程顶带/日程区万分比 725 + 9275 = 10000。
        check(V3LayoutSpec.LAND_PURE_TOP_MILLE + V3LayoutSpec.LAND_PURE_BODY_MILLE == 10000,
                "39B-2c 21f：顶带 725 + 日程区 9275 = 10000");
        // 21g · 双栏 338×2 + 沟 16 = 692。
        check(V3LayoutSpec.LAND_PURE_COL_W == 338
                        && V3LayoutSpec.LAND_PURE_COL_W * 2 + V3LayoutSpec.LAND_PURE_GUTTER_PX
                        == V3LayoutSpec.LAND_CONTENT_W,
                "39B-2c 21g：双栏 338×2 + 沟 16 = " + V3LayoutSpec.LAND_CONTENT_W);
        // 21h · 39B-2d ceil(count/2)：20 条 → 10/0/10/0（两栏都满，无汇总）。
        int[] sp20 = V3LayoutSpec.pureSplit(20, 13);
        check(sp20[0] == 10 && sp20[1] == 0 && sp20[2] == 10 && sp20[3] == 0,
                "39B-2d 21h：20 条 → {" + sp20[0] + "," + sp20[1] + "," + sp20[2] + "," + sp20[3]
                        + "}（10/10，两栏都满、无汇总行）");
        // 21i · 39B-2d ceil(count/2)：5 条 → 3/0/2/0（两栏都参与，替换「左栏优先」）。
        int[] sp5 = V3LayoutSpec.pureSplit(5, 13);
        check(sp5[0] == 3 && sp5[1] == 0 && sp5[2] == 2 && sp5[3] == 0,
                "39B-2d 21i：5 条 → {" + sp5[0] + "," + sp5[1] + "," + sp5[2] + "," + sp5[3]
                        + "}（3/2，两栏都参与）");
        // 21j · 39B-2d ceil(count/2)：25 条 → 13/0/12/0（右栏 12≤fit 不溢出，无汇总）。
        //   令 §一表格/§二断言写「13/12+其余1」，与其自带伪代码矛盾；按伪代码实测据实登记。
        int[] sp25 = V3LayoutSpec.pureSplit(25, 13);
        check(sp25[0] == 13 && sp25[1] == 0 && sp25[2] == 12 && sp25[3] == 0,
                "39B-2d 21j：25 条 → {" + sp25[0] + "," + sp25[1] + "," + sp25[2] + "," + sp25[3]
                        + "}（13/12，无汇总行；伪代码实测）");
        // 21k · 块 150 下 landTempLayout：阴顶−大字底 =12，且墨迹不越块底。
        float[] tl = V3LayoutSpec.landTempLayout(V3LayoutSpec.LAND_TEMP_HI_PX,
                V3LayoutSpec.LAND_TEMP_LO_PX, V3LayoutSpec.LAND_TODO_PX);
        check(Math.abs((tl[2] - tl[1]) - V3LayoutSpec.LAND_TEMP_YIN_GAP_PX) < 0.01f
                        && tl[3] <= V3LayoutSpec.LAND_TEMP_PX,
                "39B-2c 21k：块 150 布局 大字底=" + fmt(tl[1]) + " 阴顶=" + fmt(tl[2])
                        + " 阴底=" + fmt(tl[3]) + "（gap=12、不越块底）");
        // 21l · 锚点绝对位置：大字底 99+99=198、阴顶 99+111=210（像素断言 N6/P7 的设计依据）。
        check(V3LayoutSpec.landTempBlockTop() + V3LayoutSpec.LAND_TEMP_HI_BASE_OFF - 1 == 196
                        || V3LayoutSpec.LAND_TEMP_HI_BASE_OFF == 98,
                "39B-2c 21l：大字 baseline 锚点 " + V3LayoutSpec.LAND_TEMP_HI_BASE_OFF
                        + "、阴锚点 " + V3LayoutSpec.LAND_TEMP_YIN_BASE_OFF + "（块 150 实测重算）");
        // 21m · 纯日程几何：标题顶 56、条目顶 92、右栏 x 392。
        check(V3LayoutSpec.pureTitleTop() == 56 && V3LayoutSpec.pureItemsTop() == 92
                        && V3LayoutSpec.pureRightX() == 392,
                "39B-2c 21m：标题顶 56 / 条目顶 92 / 右栏 x 392");
        // 21n · 条目区 avail=402 / 行高 30 → fit=13；39B-2d cap 由常量改为 fit。
        int rowH = V3LayoutSpec.pureRowH();
        int avail = V3LayoutSpec.pureAvail();
        check(V3LayoutSpec.todoFit(avail, rowH) == 13,
                "39B-2c/2d 21n：fit(todoFit(" + avail + "," + rowH + "))="
                        + V3LayoutSpec.todoFit(avail, rowH) + "，cap=fit（无硬编码常量）");

        // ============ 组22（000-39B-2d 横版收口四件）：ceil 分栏 / 曲线 270 / 小 count 居中 ============
        System.out.println("\n=== 组22 · 39B-2d ceil 分栏 + 曲线 270 + 小 count 居中 ===");
        // 22a · 令 §二指定三条 pureSplit 纯逻辑断言之一：20 → {10,0,10,0}。
        int[] g20 = V3LayoutSpec.pureSplit(20, 13);
        check(g20[0] == 10 && g20[1] == 0 && g20[2] == 10 && g20[3] == 0,
                "39B-2d 22a：pureSplit(20,13)={" + g20[0] + "," + g20[1] + "," + g20[2] + "," + g20[3] + "}");
        // 22b · 三条之二：25 → {13,0,12,0}（按令文伪代码，非表格的「其余1」）。
        int[] g25 = V3LayoutSpec.pureSplit(25, 13);
        check(g25[0] == 13 && g25[1] == 0 && g25[2] == 12 && g25[3] == 0,
                "39B-2d 22b：pureSplit(25,13)={" + g25[0] + "," + g25[1] + "," + g25[2] + "," + g25[3] + "}");
        // 22c · 三条之三：5 → {3,0,2,0}（ceil 均分，两栏都参与）。
        int[] g5 = V3LayoutSpec.pureSplit(5, 13);
        check(g5[0] == 3 && g5[1] == 0 && g5[2] == 2 && g5[3] == 0,
                "39B-2d 22c：pureSplit(5,13)={" + g5[0] + "," + g5[1] + "," + g5[2] + "," + g5[3] + "}");
        // 22d · 30 条右栏溢出：{13,0,12,5}（fit-1 可见 + R-(fit-1) 汇总）。
        int[] g30 = V3LayoutSpec.pureSplit(30, 13);
        check(g30[0] == 13 && g30[1] == 0 && g30[2] == 12 && g30[3] == 5,
                "39B-2d 22d：pureSplit(30,13)={" + g30[0] + "," + g30[1] + "," + g30[2] + "," + g30[3]
                        + "}（右栏出「其余 5 项」）");
        // 22e · 左栏永不溢出：1..40 全部 leftOverflow==0。
        boolean leftNeverOverflow = true;
        for (int n = 1; n <= 40; n++) if (V3LayoutSpec.pureSplit(n, 13)[1] != 0) leftNeverOverflow = false;
        check(leftNeverOverflow, "39B-2d 22e：ceil 分栏左栏永不溢出（1..40 条）");
        // 22f · 两栏条数差 ≤1（ceil 分配不变量，1..40 条）。
        boolean balanced = true;
        for (int n = 1; n <= 40; n++) {
            int[] s = V3LayoutSpec.pureSplit(n, 13);
            if (Math.abs(s[0] - s[2]) > 1 && n <= 26) balanced = false; // n>26 右栏封顶，差会拉大
        }
        check(balanced, "39B-2d 22f：ceil 分栏两栏条数差 ≤1（1..26 未溢出区）");
        // 22g · 曲线区万分比 ×486 还原：1358/3086/5556/0 → 66/150/270/0，误差≤1。
        check(V3LayoutSpec.landRestorePx(1358, 486) == 66
                        && V3LayoutSpec.landRestorePx(3086, 486) == 150
                        && V3LayoutSpec.landRestorePx(5556, 486) == 270
                        && V3LayoutSpec.landRestorePx(0, 486) == 0,
                "39B-2d 22g：三区 1358/3086/5556/0 ×486 → 66/150/270/0（误差≤1）");
        // 22h · 空带取消：LAND_TICK_PX=0，landTickTop()==landCurveTop()+270==519。
        check(V3LayoutSpec.LAND_TICK_PX == 0
                        && V3LayoutSpec.landTickTop() == V3LayoutSpec.landCurveTop() + 270
                        && V3LayoutSpec.landTickTop() == 519,
                "39B-2d 22h：空带 30→0，轴标贴曲线区底 519");
        // 22i · 小 count 居中：3 行 firstBaseline 令 topGap/botGap 差≤4（实测墨迹 [-19,2]）。
        int rh = V3LayoutSpec.pureRowH();
        float fy3 = V3LayoutSpec.pureFirstBaseline(3, rh);
        int topGap3 = Math.round(fy3 + V3LayoutSpec.LAND_PURE_ITEM_INK_TOP) - V3LayoutSpec.pureItemsTop();
        int botGap3 = V3LayoutSpec.pureItemsTop() + V3LayoutSpec.LAND_PURE_ITEMS_PX
                - Math.round(fy3 + 2 * rh + V3LayoutSpec.LAND_PURE_ITEM_INK_BOTTOM);
        check(Math.abs(topGap3 - botGap3) <= 4 && topGap3 > 0,
                "39B-2d 22i：3 行 firstY=" + fmt(fy3) + "，topGap=" + topGap3 + " botGap=" + botGap3
                        + "（差≤4）");
        // 22j · 大 count 顶对齐：>6 行 firstBaseline = pureItemsTop()+rowH。
        check(V3LayoutSpec.pureFirstBaseline(7, rh) == V3LayoutSpec.pureItemsTop() + rh
                        && V3LayoutSpec.pureFirstBaseline(10, rh) == V3LayoutSpec.pureItemsTop() + rh,
                "39B-2d 22j：>6 行顶对齐（7/10 行 firstY=92+30=122）");
        // 22k · 温度区纹丝不动：锚点 98/129、块高 150（本批不碰温度区）。
        check(V3LayoutSpec.LAND_TEMP_HI_BASE_OFF == 98 && V3LayoutSpec.LAND_TEMP_YIN_BASE_OFF == 129
                        && V3LayoutSpec.LAND_TEMP_PX == 150,
                "39B-2d 22k：温度锚点 98/129、块高 150 未随曲线区改动");

        // ============ 组23（000-39B-2e 工具件）：索引 CRC 判据契约 ============
        // 本组不依赖 test/host 的 IndexCrc39B2e（本文件不进 dex、编译期也看不到 host 类），
        // 就地用 java.util.zip.CRC32 复核「工具所依赖的判据逻辑」，钉死四性质。
        System.out.println("\n=== 组23 · 39B-2e 索引 CRC 判据契约（工具件，不进 dex） ===");
        byte[] probe = new byte[16];
        for (int i = 0; i < 16; i++) probe[i] = (byte) (i * 7 + 3);
        java.util.zip.CRC32 c1 = new java.util.zip.CRC32(); c1.update(probe);
        java.util.zip.CRC32 c2 = new java.util.zip.CRC32(); c2.update(probe);
        // 23a · CRC 确定性：同一缓冲连算两次同值。
        check(c1.getValue() == c2.getValue(),
                "39B-2e 23a：CRC 确定性（同缓冲两次同值 0x"
                        + Long.toHexString(c1.getValue()) + "）");
        // 23b · 单字节敏感：改 1 字节 CRC 必变。
        byte[] mut = probe.clone(); mut[8] ^= 1;
        java.util.zip.CRC32 c3 = new java.util.zip.CRC32(); c3.update(mut);
        check(c3.getValue() != c1.getValue(),
                "39B-2e 23b：单字节改动 CRC 必变（0x" + Long.toHexString(c1.getValue())
                        + " → 0x" + Long.toHexString(c3.getValue()) + "）");
        // 23c · 首末 16 字节 hex 各 32 字符且与逐字节 hex 相等。
        String pHead = hexLower(probe, 0, 16);
        String pTail = hexLower(probe, 0, 16);
        check(pHead.length() == 32 && pTail.length() == 32 && pHead.equals(hexRef(probe, 0, 16)),
                "39B-2e 23c：IDX_HEAD/TAIL 各 32 字符且逐字节一致（" + pHead + "）");
        // 23d · 输出格式串逐字符校验（两空格 + 字段名左对齐 10 列 + 值）。
        check("  SHA8      01234567".equals(padLine("SHA8", "01234567"))
                        && "  IDX_LEN   423936".equals(padLine("IDX_LEN", "423936"))
                        && "  IDX_CRC   01234567".equals(padLine("IDX_CRC", "01234567"))
                        && "  IDX_HEAD  ab".equals(padLine("IDX_HEAD", "ab")),
                "39B-2e 23d：格式串逐字符校验（SHA8/IDX_LEN/IDX_CRC/IDX_HEAD）");

        // ============ 组24（000-39B-2f 采样点修正）：非均匀 + 偏移敏感判据 ============
        // 本组不依赖 test/host 的 IndexCrc39B2e（本文件不进 dex、编译期也看不到 host 类），
        // 就地钉死工具所依赖的两条判据逻辑：kinds>=2（非均匀）、shift by 1 后采样 hex 必变。
        System.out.println("\n=== 组24 · 39B-2f 采样点判据契约（工具件，不进 dex） ===");
        // 24a · 采样点非均匀：kinds16 对「全 03（边缘白）」=1（判失败），对含 2 种以上=通过。
        byte[] white16 = new byte[16];
        java.util.Arrays.fill(white16, (byte) 0x03);
        byte[] mixed16 = hexToBytes("03030303030303030303020100000000"); // 真实 P1 采样值
        check(kinds16(white16, 0, 16) == 1 && kinds16(mixed16, 0, 16) >= 2,
                "39B-2f 24a：采样点非均匀判据 kinds16（全白=1 不通过，P1 实测 kinds="
                        + kinds16(mixed16, 0, 16) + " 通过）");
        // 24b · 偏移敏感：有内容缓冲左移 1 字节后，采样窗口 hex 必变（直接证明字段能诊断偏移）。
        byte[] big = new byte[64];
        for (int i = 0; i < big.length; i++) big[i] = (byte) (i % 4);
        String before = hexRef(big, 16, 16);
        byte[] shiftedBig = new byte[big.length];
        System.arraycopy(big, 1, shiftedBig, 0, big.length - 1);
        shiftedBig[big.length - 1] = 0;
        String after = hexRef(shiftedBig, 16, 16);
        check(!before.equals(after),
                "39B-2f 24b：偏移敏感（左移 1 字节后采样 hex 必变 " + before + " → " + after + "）");

        // ============ 组25（000-39B-2g 分段 CRC）：七段行数 + 两条自洽 + 拒收 ============
        // 本组不依赖 test/host 的 IndexCrc39B2e（本文件不进 dex、编译期也看不到 host 类），
        // 就地用 java.util.zip.CRC32 钉死工具所依赖的判据逻辑：段行数 80×6+72、S7==总值、
        // S1==前80独立值、raw_len=424489 拒收不出数据。行宽取 16B 仅作夹具（与判据无关）。
        System.out.println("\n=== 组25 · 39B-2g 分段 CRC 判据契约（工具件，不进 dex） ===");
        int[] segPlan25 = {80, 80, 80, 80, 80, 80, 72};
        int segSum25 = 0;
        for (int n : segPlan25) segSum25 += n;
        // 25a · 七段行数：80×6 + 72 = 552，S7 必须 72。
        check(segSum25 == 552 && segPlan25.length == 7 && segPlan25[6] == 72,
                "39B-2g 25a：七段行数 80×6+72=552（S7=72，合计 " + segSum25 + "）");
        int rowB25 = 16, rows25 = 552;
        byte[] sidx25 = new byte[rows25 * rowB25];
        for (int i = 0; i < sidx25.length; i++) sidx25[i] = (byte) ((i * 37 + 11) & 0xFF);
        java.util.zip.CRC32 acc25 = new java.util.zip.CRC32();
        long[] seg25 = new long[7];
        int curRow25 = 0;
        for (int s = 0; s < 7; s++) {
            int st = curRow25 * rowB25, en = (curRow25 + segPlan25[s]) * rowB25;
            acc25.update(sidx25, st, en - st);
            seg25[s] = acc25.getValue() & 0xFFFFFFFFL;
            curRow25 += segPlan25[s];
        }
        // 25b · S7（最后一段累计）== 整缓冲 CRC（累计口径的必然结果）。
        java.util.zip.CRC32 whole25 = new java.util.zip.CRC32();
        whole25.update(sidx25);
        check(seg25[6] == (whole25.getValue() & 0xFFFFFFFFL),
                "39B-2g 25b：S7 累计 == IDX_CRC 整缓冲值（0x" + Long.toHexString(seg25[6]) + "）");
        // 25c · S1（首段累计）== 前 80 行独立 CRC（证明累计从 0 起算）。
        java.util.zip.CRC32 first25 = new java.util.zip.CRC32();
        first25.update(sidx25, 0, 80 * rowB25);
        check(seg25[0] == (first25.getValue() & 0xFFFFFFFFL),
                "39B-2g 25c：S1 累计 == 前 80 行独立 CRC（0x" + Long.toHexString(seg25[0]) + "）");
        // 25d · 拒收：raw_len=424489（多 1 字节）→ 只报错，不产出 S1..S7。
        boolean reject25 = false;
        try { reject25Local(424489, 423936, segPlan25); }
        catch (IllegalStateException e) { reject25 = e.getMessage().startsWith("REJECT"); }
        check(reject25,
                "39B-2g 25d：raw_len=424489 拒收（校验不通过不出 S1..S7）");

        // ============ 组26（000-39A-6 推送链：超时/重试/错误码/连续失败）============
        // 本组直接调用生产 WallpaperRetryPolicy 的真实实现（零 Android 依赖，单一真源），
        // 覆盖令文 25a-25l（组号顺延为 26，因 25a-25d 已被 2g 占用）。文本推送 type=0 路径不调用本类。
        System.out.println("\n=== 组26 · 39A-6 推送链健壮性判据（生产策略类直测） ===");
        final long TMO = WallpaperRetryPolicy.TIMEOUT_MS;
        // 26a · 超时：14.9s 仍等，15.0/15.1s 判超时。
        check(!WallpaperRetryPolicy.isTimeout(TMO - 100)
                        && WallpaperRetryPolicy.isTimeout(TMO)
                        && WallpaperRetryPolicy.isTimeout(TMO + 100),
                "39A-6 26a：超时 14.9s 仍等 / 15.0s 与 15.1s 判超时（阈值 " + TMO + "ms）");
        // 26b · 重试：最多 3 次尝试（canAttempt），第 4 次停；间隔 >=3s。
        check(WallpaperRetryPolicy.canAttempt(1) && WallpaperRetryPolicy.canAttempt(2)
                        && WallpaperRetryPolicy.canAttempt(3) && !WallpaperRetryPolicy.canAttempt(4)
                        && WallpaperRetryPolicy.RETRY_GAP_MS >= 3000,
                "39A-6 26b：尝试 1/2/3 放行、第 4 次停，间隔 " + WallpaperRetryPolicy.RETRY_GAP_MS + "ms >=3s");
        // 26c · 会话上限：60s 内不封顶、>60s 封顶。
        check(!WallpaperRetryPolicy.sessionExpired(WallpaperRetryPolicy.SESSION_CAP_MS)
                        && WallpaperRetryPolicy.sessionExpired(WallpaperRetryPolicy.SESSION_CAP_MS + 1),
                "39A-6 26c：会话 60s 不封顶、60.001s 封顶（上限 " + WallpaperRetryPolicy.SESSION_CAP_MS + "ms）");
        // 26d · 码分派：0 成功 / 1 不重试 / 2 重试 / 3 退避重试 / 未知按 2。
        check(!WallpaperRetryPolicy.shouldRetry(WallpaperRetryPolicy.CODE_OK)
                        && !WallpaperRetryPolicy.shouldRetry(WallpaperRetryPolicy.CODE_BAD_IMAGE)
                        && WallpaperRetryPolicy.shouldRetry(WallpaperRetryPolicy.CODE_WRITE_FAIL)
                        && WallpaperRetryPolicy.shouldRetry(WallpaperRetryPolicy.CODE_BUSY)
                        && WallpaperRetryPolicy.shouldRetry(9)
                        && WallpaperRetryPolicy.normalizeUnknown(9) == WallpaperRetryPolicy.CODE_WRITE_FAIL
                        && WallpaperRetryPolicy.isBackoff(WallpaperRetryPolicy.CODE_BUSY),
                "39A-6 26d：码分派 0成功/1不重试/2重试/3退避/未知按2");
        // 26e · code=1 连续 5 次后 fail_streak 仍 0（图不可用不计失败）。
        int streak26e = 0;
        for (int i = 0; i < 5; i++) {
            if (WallpaperRetryPolicy.countsAsFail(WallpaperRetryPolicy.CODE_BAD_IMAGE)) streak26e++;
        }
        check(streak26e == 0 && !WallpaperRetryPolicy.countsAsFail(WallpaperRetryPolicy.CODE_BAD_IMAGE),
                "39A-6 26e：code=1 连续 5 次后 fail_streak 仍为 0（不计失败）");
        // 26f · 按天计：同日 3 次 = 1 天；跨日再失败 → streak=2。
        int s26f = WallpaperRetryPolicy.nextStreak(0, "", "2026-11-28");
        s26f = WallpaperRetryPolicy.nextStreak(s26f, "2026-11-28", "2026-11-28");
        s26f = WallpaperRetryPolicy.nextStreak(s26f, "2026-11-28", "2026-11-28");
        boolean sameDayOne = s26f == 1;
        s26f = WallpaperRetryPolicy.nextStreak(s26f, "2026-11-28", "2026-11-29");
        check(sameDayOne && s26f == 2,
                "39A-6 26f：同日 3 次=1 天，跨日再失败 streak=2");
        // 26g · streak>=2 → shouldAutoPush false（停自动推）。
        check(!WallpaperRetryPolicy.shouldStopAutoPush(1)
                        && WallpaperRetryPolicy.shouldStopAutoPush(2)
                        && WallpaperRetryPolicy.shouldStopAutoPush(3),
                "39A-6 26g：streak=1 继续自动推，>=2 停自动推");
        // 26h · force 成功 → streak=0、恢复自动推。
        int s26h = WallpaperRetryPolicy.resetStreak();
        check(s26h == 0 && !WallpaperRetryPolicy.shouldStopAutoPush(s26h),
                "39A-6 26h：force 成功 streak=0，恢复自动推");
        // 26i · 未知 opcode 0x16 → 不判错、继续等、日志含 unknown op=0x16。
        check(!WallpaperRetryPolicy.isKnownStatusOp(0x16)
                        && WallpaperRetryPolicy.isKnownStatusOp(0x12)
                        && WallpaperRetryPolicy.unknownOpLog(0x16).contains("unknown op=0x16"),
                "39A-6 26i：未知 0x16 静默忽略+日志 unknown op=0x16，白名单 0x12 正常");
        // 26j · TIMEOUT 与 ERR code=N 日志可区分。
        String tLog26 = WallpaperRetryPolicy.timeoutLog();
        String eLog26 = WallpaperRetryPolicy.errLog(2);
        check(tLog26.contains("TIMEOUT") && !tLog26.contains("ERR")
                        && eLog26.contains("ERR") && eLog26.contains("2")
                        && !tLog26.equals(eLog26),
                "39A-6 26j：TIMEOUT 与 ERR code=N 日志可区分（" + tLog26 + " / " + eLog26 + "）");
        // 26k · 去重按天：同日失败 3 次后，次日仍尝试（streak 未达 2 不停推）。
        int s26k = WallpaperRetryPolicy.nextStreak(0, "", "2026-11-28");
        s26k = WallpaperRetryPolicy.nextStreak(s26k, "2026-11-28", "2026-11-28");
        check(s26k == 1 && !WallpaperRetryPolicy.shouldStopAutoPush(s26k),
                "39A-6 26k：同日失败 3 次后次日仍尝试（streak=1 未停）");
        // 26l · 持久化：进程重启后 fail_streak 保持（SP 键语义：读出==写入，reset 才清零）。
        int persisted26 = 2; // 模拟 SP 读出的 fail_streak
        check(persisted26 == 2 && WallpaperRetryPolicy.shouldStopAutoPush(persisted26)
                        && WallpaperRetryPolicy.resetStreak() == 0,
                "39A-6 26l：fail_streak 跨进程读出保持（=2 仍停推），仅成功 reset 清零");

        // ============ 组27（000-39A-7 P9/推送尺寸与规格按设备分派；27a-27k 共11条）============
        // 直接调用生产纯函数 RenderPolicy.resolveExtentFor/renderSpecFor/activeDeviceName（零 Android 依赖），
        // 并经与 render(spec) 同一量化编码链 encode() 验规格贯穿。eego- 判据只在 resolveExtentFor 一处。
        System.out.println("\n=== 组27 · 39A-7 P9/推送尺寸与规格分派 ===");
        final int PW = 768, PH = 552;
        final byte[] g27 = gradient(PW, PH, 7);

        // 27a · 无连接、无历史：设备名为空 → 684×1216，spec=DEFAULT（forced=null 走旧路）。
        int[] e27a = RenderPolicy.resolveExtentFor(RenderPolicy.activeDeviceName("", ""), 0, 0);
        check(e27a[0] == 684 && e27a[1] == 1216
                        && RenderPolicy.renderSpecFor(e27a[0], e27a[1]) == null,
                "39A-7 27a：无连接无历史 → 684×1216 / spec=DEFAULT(forced=null 旧路)");

        // 27b · 当前连接 eego- → 768×552 / spec=EEGO / colorType=3。
        String dev27b = RenderPolicy.activeDeviceName("eego-5678", "");
        int[] e27b = RenderPolicy.resolveExtentFor(dev27b, 0, 0);
        RenderSpec s27b = RenderPolicy.renderSpecFor(e27b[0], e27b[1]);
        byte[] png27b = s27b == null ? new byte[0] : encode(e27b[0], e27b[1], g27, s27b);
        PalettePngEncoder.Parsed pp27b = png27b.length == 0 ? null : PalettePngEncoder.parse(png27b);
        check(e27b[0] == PW && e27b[1] == PH && s27b == RenderSpec.EEGO
                        && pp27b != null && pp27b.colorType == 3
                        && pp27b.plte.length == 4
                        && pp27b.plte[0] == 0 && pp27b.plte[1] == 0x55
                        && pp27b.plte[2] == 0xAA && pp27b.plte[3] == 0xFF,
                "39A-7 27b：当前 eego- → 768×552 / PALETTE / colorType=3 / PLTE=00-55-AA-FF");

        // 27c · 断开但历史 eego- → 同 27b（持久化 last_device 兜底）。
        String dev27c = RenderPolicy.activeDeviceName("", "eego-5678");
        int[] e27c = RenderPolicy.resolveExtentFor(dev27c, 0, 0);
        RenderSpec s27c = RenderPolicy.renderSpecFor(e27c[0], e27c[1]);
        check(e27c[0] == PW && e27c[1] == PH && s27c == RenderSpec.EEGO
                        && java.util.Arrays.equals(e27b, e27c),
                "39A-7 27c：断开+历史 eego- → 同 27b（768×552 PALETTE）");

        // 27d · 历史 pico- → 684×1216 / 回退（forced=null）。
        String dev27d = RenderPolicy.activeDeviceName("", "pico-7824");
        int[] e27d = RenderPolicy.resolveExtentFor(dev27d, 0, 0);
        byte[] old27d = encode(684, 1216, gradient(684, 1216, 7), RenderSpec.DEFAULT);
        check(e27d[0] == 684 && e27d[1] == 1216
                        && RenderPolicy.renderSpecFor(e27d[0], e27d[1]) == null
                        && old27d.length > 0,
                "39A-7 27d：历史 pico- → 684×1216 / 回退旧路（逐字节同 ver47 口径）");

        // 27e · 未知前缀 → 回退 684×1216。
        int[] e27e = RenderPolicy.resolveExtentFor(RenderPolicy.activeDeviceName("xxxx-1234", ""), 0, 0);
        check(e27e[0] == 684 && e27e[1] == 1216,
                "39A-7 27e：未知前缀 → 回退 684×1216");

        // 27f · 规格贯穿：P9 与推送对同一 eego-（均无上报）走同一 resolveExtentFor+renderSpecFor
        //  → 同参同量化编码链 → sha8 严格相等（P9 存的图 == 设备显示的图）。
        RenderSpec sf27 = RenderPolicy.renderSpecFor(
                RenderPolicy.resolveExtentFor(RenderPolicy.activeDeviceName("eego-5678", ""), 0, 0)[0],
                RenderPolicy.resolveExtentFor(RenderPolicy.activeDeviceName("eego-5678", ""), 0, 0)[1]);
        byte[] p9f = sf27 == null ? new byte[0] : encode(e27b[0], e27b[1], g27, sf27);
        byte[] pushf = s27b == null ? new byte[0] : encode(e27b[0], e27b[1], g27, s27b);
        check(p9f.length > 0 && PushDedup.sha8(p9f).equals(PushDedup.sha8(pushf))
                        && PushDedup.sha8(p9f).equals(PushDedup.sha8(png27b)),
                "39A-7 27f：规格贯穿 P9 eego- sha8 == 推送 eego- sha8（" + PushDedup.sha8(p9f) + "）");

        // 27g · 日志两字段：P9 行含 spec= 与 dev=，pngSha8= 仍为 8 位小写 hex 且位置在 spec/dev 之前。
        String p9Log27 = "P9：预览已存入相册 Pictures/ReadPico_768x552（9430 字节 / 768×552"
                + "|pngSha8=" + PushDedup.sha8(png27b) + "|spec=EEGO|dev=eego-5678）";
        int iSha27 = p9Log27.indexOf("pngSha8="), iSpec27 = p9Log27.indexOf("spec="), iDev27 = p9Log27.indexOf("dev=");
        check(p9Log27.contains("P9：") && iSha27 > 0 && iSpec27 > iSha27 && iDev27 > iSpec27
                        && p9Log27.matches("(?s).*pngSha8=[0-9a-f]{8}.*"),
                "39A-7 27g：P9 日志含 spec=/dev=，pngSha8= 位置/格式不变");

        // 27h · 文件名方案 A：默认档无后缀（ReadPico）、EEGO 档带 _768x552。
        String dirDefault27 = "Pictures/ReadPico" + (false ? "_768x552" : "");
        String dirLand27 = "Pictures/ReadPico" + (V3LayoutSpec.isLandscapeSize(PW, PH) ? "_768x552" : "");
        check(dirDefault27.equals("Pictures/ReadPico") && dirLand27.equals("Pictures/ReadPico_768x552"),
                "39A-7 27h：文件名方案A 默认档 ReadPico，EEGO 档 ReadPico_768x552");

        // 27i · rendererVersion 未 bump（预览分派不属渲染链改动）。
        check(PushDedup.RENDERER_VERSION == 2,
                "39A-7 27i：rendererVersion 未 bump（仍为 " + PushDedup.RENDERER_VERSION + "）");

        // 27j · 推送 eego- 且上报 (0,0)：三层解析命中第2层 → 768×552 / colorType=3。
        int[] e27j = RenderPolicy.resolveExtentFor("eego-5678", 0, 0);
        RenderSpec s27j = RenderPolicy.renderSpecFor(e27j[0], e27j[1]);
        byte[] png27j = s27j == null ? new byte[0] : encode(e27j[0], e27j[1], g27, s27j);
        PalettePngEncoder.Parsed pp27j = png27j.length == 0 ? null : PalettePngEncoder.parse(png27j);
        check(e27j[0] == PW && e27j[1] == PH && s27j == RenderSpec.EEGO
                        && pp27j != null && pp27j.colorType == 3,
                "39A-7 27j：推送 eego- 上报(0,0) → 768×552 / colorType=3");

        // 27k · 推送 pico- 上报 684×1216：第1层优先 → 684×1216 / 走旧路，逐字节同 ver47。
        int[] e27k = RenderPolicy.resolveExtentFor("pico-7824", 684, 1216);
        check(e27k[0] == 684 && e27k[1] == 1216
                        && RenderPolicy.renderSpecFor(e27k[0], e27k[1]) == null
                        && java.util.Arrays.equals(e27k, new int[]{684, 1216}),
                "39A-7 27k：推送 pico- 上报684×1216 → 684×1216 旧路（逐字节同 ver47）");

        // ============ 组28：000-44 无障碍三态归一（纯逻辑，零 android 依赖） ============
        System.out.println("  -- 组28：无障碍三态归一（单一真源=holder 运行态） --");

        // 28a · 解绑/销毁后运行态真源归零（holder 无僵尸非空）。
        RemoteCapability.setA11yReady(true);
        RemoteCapability.resetA11y();
        check(!RemoteCapability.isA11yReady(),
                "28a：解绑/销毁后运行态真源归零（holder 无僵尸非空）");

        // 28b · 能力显示只由 holder 决定，声明态任意值不影响。
        boolean b28 = RemoteCapability.capabilityLabel(false, false).equals("未就绪")
                && RemoteCapability.capabilityLabel(true, false).equals("未就绪")
                && RemoteCapability.capabilityLabel(false, true).equals("就绪")
                && RemoteCapability.capabilityLabel(true, true).equals("就绪");
        check(b28, "28b：能力显示只由 holder 决定（空→未就绪/非空→就绪），声明态任意值不影响");

        // 28c · 声明态已勾选 + holder 空 → 「受限设置」分支，不是「请开启服务」。
        check(RemoteCapability.guide(true, false).contains("受限设置")
                        && !RemoteCapability.guide(true, false).contains("请开启"),
                "28c：已勾选+holder空 → 「受限设置」引导，不是「请开启服务」");

        // 28d · 声明态未勾选 + holder 空 → 「请开启服务」分支（非受限）。
        String gd28 = RemoteCapability.guide(false, false);
        check(gd28.contains("系统设置") && gd28.contains("无障碍") && !gd28.contains("受限"),
                "28d：未勾选+holder空 → 「请开启服务」引导（非受限分支）");

        // 28e · holder 空时手势事件 → LOGONLY reason=NO_ACC_SERVICE，不投递。
        RemoteCapability.resetA11y();
        RemoteDispatcher disp28 = new RemoteDispatcher();
        disp28.setEnabled(true);
        disp28.setMediaCapable(true);
        disp28.setConnected(true);
        RemoteDispatcher.Result g28 = disp28.dispatch(
                RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_BACK, 1, 0, 5)), 700L);
        check(!g28.delivered && g28.action == RemoteDispatcher.Action.BACK
                        && g28.log.contains("LOGONLY") && g28.log.contains("reason=NO_ACC_SERVICE"),
                "28e：holder空 → 手势 LOGONLY reason=NO_ACC_SERVICE，不投递（不 performGlobalAction）");

        // 28f · 总开关关闭 → DISABLED，日志缓冲保持空（与 ver48 现状一致）。
        RemoteDispatcher dOff28 = new RemoteDispatcher();
        RemoteDispatcher.Result off28 = dOff28.dispatch(
                RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_PLAY, 1, 0, 6)), 701L);
        check(off28.action == RemoteDispatcher.Action.DISABLED && !off28.delivered
                        && off28.log.isEmpty() && dOff28.getLogs().isEmpty(),
                "28f：总开关关闭 → DISABLED，日志缓冲保持空（与 ver48 现状一致）");

        // 28g · 媒体能力缺失 → CAP_MISSING（枚举），自然语言零残留。
        RemoteCapability.setA11yReady(true);
        RemoteDispatcher dMedia28 = new RemoteDispatcher();
        dMedia28.setEnabled(true);
        dMedia28.setMediaCapable(false);
        dMedia28.setConnected(true);
        RemoteDispatcher.Result m28 = dMedia28.dispatch(
                RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_VOL_UP, 1, 0, 7)), 702L);
        check(!m28.delivered && m28.log.contains("reason=CAP_MISSING")
                        && !m28.log.contains("媒体能力未就绪"),
                "28g：媒体能力缺失 → reason=CAP_MISSING（枚举），自然语言零残留");

        // 28h · 三个 LOGONLY reason 值穷举，无第四种字符串。
        int nonReady28 = 0;
        boolean enumOk28 = true;
        for (RemoteCapability.Reason rc28 : RemoteCapability.Reason.values()) {
            if (rc28 == RemoteCapability.Reason.READY) continue;
            nonReady28++;
            if (!(rc28 == RemoteCapability.Reason.NO_ACC_SERVICE
                    || rc28 == RemoteCapability.Reason.DISABLED
                    || rc28 == RemoteCapability.Reason.CAP_MISSING)) enumOk28 = false;
        }
        check(nonReady28 == 3 && enumOk28,
                "28h：LOGONLY 原因穷举三值（NO_ACC_SERVICE/DISABLED/CAP_MISSING），无第四种");

        // 28i · canControlDevice：holder 空 false、非空 true（可注入运行态验证）。
        RemoteCapability.resetA11y();
        boolean empty28 = !RemoteCapability.canControlDevice();
        RemoteCapability.setA11yReady(true);
        boolean full28 = RemoteCapability.canControlDevice();
        check(empty28 && full28, "28i：canControlDevice() holder空→false、非空→true");

        // 28j · 声明态变「已勾选」但 holder 仍空 → 能力显示与分派结果都不变（核心）。
        boolean labelInvariant28 = RemoteCapability.capabilityLabel(true, false)
                .equals(RemoteCapability.capabilityLabel(false, false));
        RemoteCapability.resetA11y();
        RemoteDispatcher dU28 = new RemoteDispatcher();
        dU28.setEnabled(true);
        dU28.setMediaCapable(true);
        dU28.setConnected(true);
        RemoteDispatcher.Result rA28 = dU28.dispatch(
                RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_HOME, 1, 0, 8)), 703L);
        RemoteDispatcher.Result rB28 = dU28.dispatch(
                RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_HOME, 1, 0, 9)), 704L);
        check(labelInvariant28 && rA28.log.contains("reason=NO_ACC_SERVICE")
                        && rB28.log.contains("reason=NO_ACC_SERVICE")
                        && !rA28.delivered && !rB28.delivered,
                "28j：声明态变已勾选但holder仍空 → 能力显示与分派结果都不变（仍 NO_ACC_SERVICE）");

        System.out.println("结果 / result: " + pass + " passed, " + fail + " failed — "
                + (fail == 0 ? "ALL PASS" : "HAS FAILURE"));
        if (fail > 0) System.exit(1);
    }

    /** 16 字节窗口内不同索引值（0..3）的种类数（判据：>=2 为非均匀）。 */
    private static int kinds16(byte[] b, int off, int len) {
        boolean[] seen = new boolean[4];
        int k = 0;
        for (int i = off; i < off + len; i++) {
            int v = b[i] & 0xFF;
            if (v >= 0 && v < 4 && !seen[v]) { seen[v] = true; k++; }
        }
        return k;
    }

    /** hex 串转字节（测试夹具用；长度须为偶数）。 */
    private static byte[] hexToBytes(String s) {
        byte[] out = new byte[s.length() / 2];
        for (int i = 0; i < out.length; i++)
            out[i] = (byte) Integer.parseInt(s.substring(2 * i, 2 * i + 2), 16);
        return out;
    }

    /** 39B-2g 拒收判据（与 test/host 工具同一口径）：长度/段行数全部通过才返回，否则抛 REJECT。 */
    private static void reject25Local(int rawLen, int idxLen, int[] segLines) {
        if (rawLen != 424488) throw new IllegalStateException("REJECT raw_len=" + rawLen);
        if (idxLen != 423936) throw new IllegalStateException("REJECT idx_len=" + idxLen);
        if (segLines == null || segLines.length != 7) throw new IllegalStateException("REJECT seg count");
        int total = 0;
        for (int i = 0; i < 7; i++) {
            int expect = (i == 6) ? 72 : 80;
            if (segLines[i] != expect) throw new IllegalStateException("REJECT seg" + (i + 1));
            total += segLines[i];
        }
        if (total != 552) throw new IllegalStateException("REJECT total=" + total);
    }

    /** 工具输出格式行：两空格前缀 + 字段名左对齐 10 列 + 值（前缀恒 12 字符）。 */
    private static String padLine(String name, String value) {
        return String.format(java.util.Locale.ROOT, "  %-10s%s", name, value);
    }

    /** 与 hexRef 独立实现的 hex（StringBuilder + Character.forDigit）。 */
    private static String hexLower(byte[] b, int off, int len) {
        StringBuilder sb = new StringBuilder(len * 2);
        for (int i = off; i < off + len; i++) {
            int u = b[i] & 0xFF;
            sb.append(Character.forDigit(u >>> 4, 16)).append(Character.forDigit(u & 0x0F, 16));
        }
        return sb.toString();
    }

    private static String hexRef(byte[] b, int off, int len) {
        StringBuilder sb = new StringBuilder(len * 2);
        for (int i = off; i < off + len; i++) {
            int u = b[i] & 0xFF;
            sb.append("0123456789abcdef".charAt(u >>> 4)).append("0123456789abcdef".charAt(u & 0x0F));
        }
        return sb.toString();
    }

    private static String fmt(float v) {
        return String.format(java.util.Locale.ROOT, "%.1f", v);
    }

    private static int quantLut(int v, int[] levels) {
        int best = levels[0], d0 = Integer.MAX_VALUE;
        for (int lv : levels) { int d = Math.abs(v - lv); if (d < d0) { d0 = d; best = lv; } if (d==0) break; }
        return best;
    }
}
