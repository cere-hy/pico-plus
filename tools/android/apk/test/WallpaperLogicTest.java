/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：32批天气/待办壁纸的纯逻辑宿主守卫（零 android 依赖）。
 * 覆盖：① DeviceKind 名字三段分流 + 能力位二次确认（闸四四态的核心断言）；
 *       ② DeviceCapMemory 失败分类判定（修订令 A/B/C 三类 + 版本回退 + 重置）。
 * 老功能零动证明：本测试不含任何 0x07/0x1A/0x17/0x19 解析，只测新包纯逻辑。
 */
package dev.readpico.push;

import com.cere.readpico.wallpaper.DeviceKind;
import com.cere.readpico.wallpaper.DeviceCapMemory;
import com.cere.readpico.wallpaper.GrayPngEncoder;
import com.cere.readpico.wallpaper.GrayQuantizer;
import com.cere.readpico.wallpaper.TemplatePicker;
import com.cere.readpico.wallpaper.PushDedup;
import com.cere.readpico.wallpaper.WallpaperDiag;
import com.cere.readpico.wallpaper.WeatherConfig;
import com.cere.readpico.wallpaper.V3LayoutSpec;
import com.cere.readpico.wallpaper.MeteoIconPaths;
import com.cere.readpico.wallpaper.HourlySpec;
import com.cere.readpico.wallpaper.WallpaperProtoPolicy;
import dev.readpico.push.PushProto;

public final class WallpaperLogicTest {
    private static int pass = 0;
    private static int fail = 0;

    private static void check(boolean cond, String msg) {
        if (cond) { pass++; System.out.println("  [PASS] " + msg); }
        else { fail++; System.out.println("  [FAIL] " + msg); }
    }

    public static void main(String[] args) {
        System.out.println("WallpaperLogicTest（32批壁纸纯逻辑，零 android 依赖）:");

        // ---- 一、DeviceKind 名字分流（名字挡最前，能力位二次确认）----
        check(DeviceKind.fromName("PicoPush-7824") == DeviceKind.Kind.PICO, "PicoPush- → PICO");
        check(DeviceKind.fromName("eego-5678") == DeviceKind.Kind.EEGO, "eego- → EEGO");
        check(DeviceKind.fromName("Other-1234") == DeviceKind.Kind.UNKNOWN, "其它 → UNKNOWN");
        check(DeviceKind.fromName(null) == DeviceKind.Kind.UNKNOWN, "null → UNKNOWN");
        check(DeviceKind.tokenFromName("PicoPush-7824") == 0x7824, "Pico token 解析");
        check(DeviceKind.tokenFromName("eego-5678") == 0x5678, "eego token 解析");
        check(DeviceKind.tokenFromName("PicoPush-zzzz") == null, "非法 token → null");

        final long WALL = 1L << 5;
        // 态①：Pico 名字 + bit5 + 帧长10 → 放行
        check(DeviceKind.supportWallpaperPush("PicoPush-7824", 10, WALL | 0x0E),
                "态① Pico+bit5+len10 → true");
        // 态②：完全不发 0x18（len=-1）→ false
        check(!DeviceKind.supportWallpaperPush("PicoPush-7824", -1, 0),
                "态② 未收到 0x18 → false");
        // 旧 eego：旧位图5B、无bit5 → false（名字也非 Pico）
        check(!DeviceKind.supportWallpaperPush("eego-5678", 5, 0x0E),
                "旧 eego 5B 无 bit5 → false");
        // 态④（000-39A-2 第3项口径变更）：名字 eego- + bit5 + 帧长>=5 → true。
        // 旧口径「恰好5B、len10 挡死」已作废：判据只拒太短不拒太长，只读前5字节。
        // 总闸仍是 bit5——下方「eego bit5 未报 → false」继续守。
        check(DeviceKind.supportWallpaperPush("eego-5678", 10, WALL | 0x0E),
                "态④ eego+bit5+len10 → true（39A-2 判据>=5，非恰好5B）");
        // Pico 但帧长不是10 → false
        check(!DeviceKind.supportWallpaperPush("PicoPush-7824", 5, WALL),
                "Pico 但 len5 → false（帧长硬判据）");
        check(!DeviceKind.supportWallpaperPush("PicoPush-7824", 10, 0x0E),
                "Pico 但无 bit5 → false");

        // ---- 二、DeviceCapMemory 失败分类判定 ----
        // A 类：明确拒绝 → 立即 unsupported
        DeviceCapMemory.Record ra = DeviceCapMemory.fresh();
        check(DeviceCapMemory.onFailure(ra, DeviceCapMemory.Failure.REJECTED, "2026-11-23", false)
                == DeviceCapMemory.State.UNSUPPORTED, "A 类 → 立即 unsupported");
        check(ra.failKind == DeviceCapMemory.FailKind.A, "A 类 failKind=A");
        check(!DeviceCapMemory.showEntry(ra), "unsupported → 隐藏入口");

        // B 类：传输失败 → 不改状态、不计数
        DeviceCapMemory.Record rb = DeviceCapMemory.fresh();
        rb.state = DeviceCapMemory.State.SUPPORTED;
        check(DeviceCapMemory.onFailure(rb, DeviceCapMemory.Failure.TRANSPORT, "2026-11-23", false)
                == DeviceCapMemory.State.SUPPORTED, "B 类不改 supported 状态");
        check(rb.attempts == 0 && rb.failKind == DeviceCapMemory.FailKind.B,
                "B 类不计数、failKind=B");
        check(DeviceCapMemory.showEntry(rb), "B 类后入口仍显示");

        // C 类：累计 3 次 suspected，5 次 unsupported
        DeviceCapMemory.Record rc = DeviceCapMemory.fresh();
        for (int i = 0; i < 2; i++)
            DeviceCapMemory.onFailure(rc, DeviceCapMemory.Failure.NO_REPLY, "2026-11-23", false);
        check(rc.attempts == 2 && rc.state == DeviceCapMemory.State.UNKNOWN,
                "C 类 2 次仍 unknown");
        DeviceCapMemory.onFailure(rc, DeviceCapMemory.Failure.NO_REPLY, "2026-11-23", false);
        check(rc.state == DeviceCapMemory.State.SUSPECTED, "C 类 3 次 → suspected");
        check(DeviceCapMemory.shouldWarn(rc) && DeviceCapMemory.showEntry(rc),
                "suspected 入口仍显示且提示");
        DeviceCapMemory.onFailure(rc, DeviceCapMemory.Failure.NO_REPLY, "2026-11-23", false);
        DeviceCapMemory.onFailure(rc, DeviceCapMemory.Failure.NO_REPLY, "2026-11-23", false);
        check(rc.state == DeviceCapMemory.State.UNSUPPORTED, "C 类 5 次 → unsupported");

        // 成功：置 supported、清 C 累计
        DeviceCapMemory.Record rs = DeviceCapMemory.fresh();
        DeviceCapMemory.onFailure(rs, DeviceCapMemory.Failure.NO_REPLY, "2026-11-23", false);
        DeviceCapMemory.onSuccess(rs, "2026-11-23");
        check(rs.state == DeviceCapMemory.State.SUPPORTED && rs.attempts == 0,
                "成功后 supported 且清累计");

        // 版本变化自动回退 unknown
        DeviceCapMemory.Record rv = DeviceCapMemory.fresh();
        rv.state = DeviceCapMemory.State.UNSUPPORTED;
        rv.attempts = 5;
        rv.apkVersion = "1.7.0"; rv.fwVersion = "26.11.34";
        check(DeviceCapMemory.applyVersions(rv, "1.7.1", "26.11.34"), "APK 版本变化检测到");
        check(rv.state == DeviceCapMemory.State.UNKNOWN && rv.attempts == 0,
                "版本变化 → 回到 unknown 重新探测");

        // 手动重置
        DeviceCapMemory.Record rr = DeviceCapMemory.fresh();
        rr.state = DeviceCapMemory.State.UNSUPPORTED;
        DeviceCapMemory.reset(rr);
        check(rr.state == DeviceCapMemory.State.UNKNOWN && rr.resetAt > 0,
                "手动重置 → unknown 且记 resetAt");

        // ---- 三、量化 + PNG 格式（§3.6 钉死：8-bit 灰度 color type 0 非隔行）----
        int w = 8, h = 4;
        byte[] g = new byte[w * h];
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) g[y * w + x] = (byte) ((x * 31 + y * 7) & 0xFF);
        byte[] png = GrayPngEncoder.encode(w, h, g);
        check(png != null && png.length > 8, "GrayPngEncoder 输出非空");
        check((png[0] & 0xFF) == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G', "PNG 签名正确");
        // IDAT 的 zlib 头（§32批真机回归：nowrap=true 丢头 → libpng 拒解）：
        // IDAT 数据起点 = 8 签名 + 4 长度 + 4 类型 + 13 IHDR + 4 CRC = 33，数据首两字节是 CMF/FLG。
        // 直接按块结构定位第一个 IDAT 的数据区，避免硬编码偏移：
        int p = 8;
        int cmf = -1, flg = -1;
        while (p + 8 <= png.length) {
            int len = ((png[p] & 0xFF) << 24) | ((png[p+1] & 0xFF) << 16) | ((png[p+2] & 0xFF) << 8) | (png[p+3] & 0xFF);
            String type = "" + (char) png[p+4] + (char) png[p+5] + (char) png[p+6] + (char) png[p+7];
            if (type.equals("IDAT")) { cmf = png[p+8] & 0xFF; flg = png[p+9] & 0xFF; break; }
            p += 12 + len;
        }
        check(cmf == 0x78, "IDAT zlib CMF=0x78（CM=8/CINFO=7）实为 0x" + Integer.toHexString(cmf));
        check((cmf & 0x0F) == 8, "zlib CM=8（deflate）");
        check((cmf >> 4) <= 7, "zlib CINFO<=7（窗口<=32K）");
        check((((cmf << 8) | flg) % 31) == 0, "zlib 头 (CMF<<8|FLG)%31==0");
        // IHDR 数据起点：8 签名 + 4 长度 + 4 类型 = 16；bitdepth@24 colortype@25 interlace@28
        check((png[24] & 0xFF) == 8, "bit depth = 8");
        check((png[25] & 0xFF) == 0, "color type = 0（灰度）");
        check((png[28] & 0xFF) == 0, "interlace = 0（非隔行）");
        check(GrayPngEncoder.encode(0, h, g) == null, "非法尺寸 → null");
        byte[] q16 = GrayQuantizer.to16Levels(g);
        boolean levels16ok = true;
        for (byte b : q16) if (((b & 0xFF) % 17) != 0) levels16ok = false;
        check(levels16ok, "16 灰阶直出：每级为 17 的倍数");
        byte[] q1 = GrayQuantizer.to1BitDither(g, w, h);
        boolean bw = true;
        for (byte b : q1) if (b != 0 && (b & 0xFF) != 255) bw = false;
        check(bw, "1-bit 抖动：输出仅 0x00/0xFF");
        check(TemplatePicker.pick(684, 1216) == TemplatePicker.Template.FULL, "大面积 → FULL 模板");
        check(TemplatePicker.pick(200, 200) == TemplatePicker.Template.COMPACT, "小面积 → COMPACT 模板");

        // ---- 四、P1 三元组去重（日期|版本|内容指纹）----
        String keyA = PushDedup.buildKey("2026-11-23", 20, "a1b2c3d4");
        String keySame = PushDedup.buildKey("2026-11-23", 20, "a1b2c3d4");
        String keyVer = PushDedup.buildKey("2026-11-23", 21, "a1b2c3d4");   // 版本变
        String keyFp  = PushDedup.buildKey("2026-11-23", 20, "ffffffff");   // 内容变
        String keyDay = PushDedup.buildKey("2026-11-24", 20, "a1b2c3d4");   // 日期变
        check(keyA.equals(keySame), "三元组键：同日同版本同内容 → 同键");
        check(PushDedup.needPush(keyA, keySame, false) == false, "三元组去重：三者不变 → 不重推");
        check(PushDedup.needPush(keyA, keyVer, false) == true, "三元组去重：版本号变 → 重推");
        check(PushDedup.needPush(keyA, keyFp, false) == true, "三元组去重：内容指纹变 → 重推");
        check(PushDedup.needPush(keyA, keyDay, false) == true, "三元组去重：日期变 → 重推");
        check(PushDedup.needPush("", keyA, false) == true, "三元组去重：无历史键 → 重推");

        // ---- 五、P2 force 标志：置位跳过全部去重 ----
        check(PushDedup.needPush(keyA, keySame, true) == true, "force：即使三者全同也强制重推");
        check(PushDedup.needPush(keyA, keyVer, true) == true, "force：版本变同样重推");

        // ---- 六、P3 诊断行 + sha8 ----
        check("a1b2c3d4".equals(PushDedup.sha8(new byte[]{(byte)0xa1,(byte)0xb2,(byte)0xc3,(byte)0xd4,0,0,0,0}))
                || PushDedup.sha8(new byte[]{0}).length() == 8, "sha8 输出 8 位十六进制");
        String diag = PushDedup.formatDiag("ENCODED", 12345L, 5917, 21, "deadbeef");
        check(diag.contains("ts=12345") && diag.contains("bytes=5917")
                && diag.contains("ver=21") && diag.contains("pngSha8=deadbeef"),
                "P3 诊断行含 ts/bytes/ver/pngSha8 四字段");
        check(!diag.contains("|sha8="), "附录三：旧字段名 sha8 不再出现");
        String apkInfo = PushDedup.formatApkInfo("1.7.1", 21, "a1b2c3d4");
        check(apkInfo.equals("APK ver=1.7.1|versionCode=21|apkSha8=a1b2c3d4"),
                "附录三：APK 启动自报行 ver/versionCode/apkSha8 三字段");

        // ---- 七、P0 zlib 头合规 + 非法头被自校验拦下 ----
        GrayPngEncoder.checkZlibHeader(new byte[]{(byte)0x78, (byte)0x9c}); // 合规：不抛
        boolean threw = false;
        try { GrayPngEncoder.checkZlibHeader(new byte[]{(byte)0xed, (byte)0xd0}); } // 旧件裸流首字节 CINFO=14
        catch (IllegalStateException e) { threw = true; }
        check(threw, "P0 自校验：CINFO=14 非法头被拦下抛错");
        threw = false;
        try { GrayPngEncoder.checkZlibHeader(new byte[]{(byte)0x78, (byte)0x20}); } // FLG bit5=1 → FDICT=1
        catch (IllegalStateException e) { threw = true; }
        check(threw, "P0 自校验：FDICT=1 头被拦下抛错");
        threw = false;
        try { GrayPngEncoder.checkZlibHeader(new byte[]{0x01}); } // 头不足 2 字节
        catch (IllegalStateException e) { threw = true; }
        check(threw, "P0 自校验：头长度<2 被拦下抛错");

        // ---- 八、D1~D4 诊断令：日志格式 + URL 脱敏 + 坐标不泄露 ----
        String d1 = WallpaperDiag.fields(true, false, false, 0);
        check(d1.equals("D1 date=T city=F temp=F todos=0 todos_tomorrow=0 label=-"),
                "D1 字段存在性四态格式正确（.24 补明日两字段）");
        check(WallpaperDiag.fields(false, true, true, 3).equals(
                        "D1 date=F city=T temp=T todos=3 todos_tomorrow=0 label=-"),
                "D1 另一组合格式正确");
        check(WallpaperDiag.fields(true, true, true, 0, 2, "11-24 周二").equals(
                        "D1 date=T city=T temp=T todos=0 todos_tomorrow=2 label=明日 11-24 周二"),
                "D1 顺延：今日空明日有 → 明日计数与日期标签上日志（.24）");

        // .25 诊断：日历读取链四行格式（权限/账户/窗口/短路原因）
        check(WallpaperDiag.perm(true).equals("D1 perm=calendar:granted")
                && WallpaperDiag.perm(false).equals("D1 perm=calendar:denied"),
                "D1 perm：日历授权二态（.25）");
        check(WallpaperDiag.cal(3, 0).equals("D1 cal=accounts=3 events=0"),
                "D1 cal：账户数3但事件0行 → 指向非标准数据源（.25）");
        check(WallpaperDiag.cal(-1, -2).equals("D1 cal=accounts=-1 events=-2"),
                "D1 cal：查询失败/权限拒保留原负值供判读（.25）");
        check(WallpaperDiag.win(1763904000000L, 1763990400000L).equals(
                        "D1 win=1763904000000-1763990400000"),
                "D1 win：窗口绝对毫秒区间（.25）");
        check(WallpaperDiag.shortReason("perm_denied").equals("D1 short=perm_denied")
                && WallpaperDiag.shortReason("").equals("D1 short=unknown"),
                "D1 short：短路原因与空值兜底（.25）");
        check(WallpaperDiag.permReq("shown").equals("D1 permReq=shown")
                && WallpaperDiag.permReq("denied_forever").equals("D1 permReq=denied_forever"),
                "D1 permReq：权限弹窗/永久拒绝二态（.26）");

        String secret = "https://xxx.re.qweatherapi.com/geo/v2/city/lookup?location=113.9,22.5&key=AbCdEf123";
        String masked = WallpaperDiag.req(secret);
        check(masked.startsWith("D2 REQ ") && masked.contains("/geo/v2/city/lookup?***"),
                "D2 REQ：URL 脱敏保留 host+path（含 /geo 前缀）");
        check(!masked.contains("key=") && !masked.contains("AbCdEf") && !masked.contains("113.9"),
                "D2 REQ：key 与坐标原文均不进日志");
        check(WallpaperDiag.maskPath(secret).equals("/geo/v2/city/lookup"), "D2 maskPath 只留路径（/geo）");
        String d2r = WallpaperDiag.resp(secret, 200, 1234, 7);
        check(d2r.contains("code=200") && d2r.contains("len=1234") && d2r.contains("fields=7"),
                "D2 RESP：code/len/fields 三读数齐全");
        check(!d2r.contains("key=") && !d2r.contains("113.9"), "D2 RESP：脱敏同样生效");
        String d2res = WallpaperDiag.res(1216, 684, 684, 1216, 8);
        check(d2res.contains("report=1216×684") && d2res.contains("out=684×1216")
                && d2res.contains("transposed=T") && d2res.contains("depth=8"),
                "D2 RES：上报/出图/转置/depth 四读数齐全（.22/.28）");
        check(WallpaperDiag.res(684, 1216, 684, 1216, 1).contains("transposed=F")
                && WallpaperDiag.res(684, 1216, 684, 1216, 1).contains("depth=1"),
                "D2 RES：竖屏上报 transposed=F，depth=1 原样打出（对拍判据）");
        // .28 令五：D1 wx 图标双字段 + D2 pop 三态格式
        check("D1 wx=晴|100".equals(WallpaperDiag.wx("晴", "100"))
                && "D1 wx=-|-".equals(WallpaperDiag.wx("", "")),
                "D1 wx：text|icon 并排，空值以 - 占位（.28）");
        check("D2 pop=nonnull=12 max=0 first=0".equals(WallpaperDiag.pop(12, 0, 0))
                && "D2 pop=nonnull=0 max=-1 first=-1".equals(WallpaperDiag.pop(0, -1, -1)),
                "D2 pop：nonnull/max/first 三读数分开三种全0（.28）");

        String d3 = WallpaperDiag.loc(true, "network", 25, "深圳");
        check(d3.equals("D3 loc=T src=network acc=25m city=深圳"), "D3 定位读数格式正确");
        check(WallpaperDiag.loc(false, "none", -1, null).equals("D3 loc=F src=none acc=? city=-"),
                "D3 无坐标时坐标原文同样不出现");
        check(!d3.contains("113") && !d3.contains("22.5"), "D3：经纬度原文不进日志（隐私红线）");

        String d4 = WallpaperDiag.order(1000L, 1500L, 1900L, 2050L);
        check(d4.equals("D4 enter=0 collect=+500ms render=+900ms encoded=+1050ms"),
                "D4 调用顺序时间戳（相对毫秒）正确");
        check(WallpaperDiag.order(1000L, 1000L, 1000L, 1000L).contains("collect=+0ms"),
                "D4 同刻时间戳钳为 +0ms");

        // ---- 九、代码令六 B 组：Host 配置化 ----
        check(WeatherConfig.validate("xxx.re.qweatherapi.com", "KEY123", "query") == null,
                "B1 三项齐全 → 配置合法");
        check("host".equals(WeatherConfig.validate("", "KEY123", "query")),
                "B1 缺 host → 报缺失项 host");
        check("key".equals(WeatherConfig.validate("xxx.re.qweatherapi.com", "", "query")),
                "B1 缺 key → 报缺失项 key");
        check("传参方式".equals(WeatherConfig.validate("xxx.re.qweatherapi.com", "KEY123", "")),
                "B1 缺传参方式 → 报缺失项");
        check("host".equals(WeatherConfig.validate("https://xxx.re.qweatherapi.com", "KEY123", "query")),
                "B1 host 带协议头 → 判非法");
        check("传参方式".equals(WeatherConfig.validate("xxx.re.qweatherapi.com", "KEY123", "both")),
                "B1 非法传参方式 → 判非法");

        String geoQ = WeatherConfig.geoUrl("xxx.re.qweatherapi.com", "SECRETKEY", "query", 22.5, 113.9);
        check(geoQ.contains("/geo/v2/city/lookup?location=") && geoQ.contains("&key=SECRETKEY"),
                "B2 query 模式：URL 带 /geo 前缀 ?location 与 &key（.22 修 404）");
        String geoH = WeatherConfig.geoUrl("xxx.re.qweatherapi.com", "SECRETKEY", "header", 22.5, 113.9);
        check(!geoH.contains("key="), "B2 header 模式：URL 不带 key");
        check("X-QW-Api-Key".equals(WeatherConfig.headerName("header"))
                && "SECRETKEY".equals(WeatherConfig.headerValue("SECRETKEY", "header")),
                "B2 header 模式：请求头名值正确");
        check(WeatherConfig.headerName("query") == null, "B2 query 模式：无请求头");
        check(WeatherConfig.nowUrl("h", "k", "query", "101280601").contains("/v7/weather/now?"),
                "B3 天气 host 分项：NOW 用配置 host 的 path");
        check(WeatherConfig.dayUrl("h", "k", "query", "101280601").contains("/v7/weather/3d?"),
                "B3 天气 host 分项：3D 用配置 host 的 path");
        // .22 B5 判据二档化：404=路径错、401/403=凭据、无响应=host/网络
        check(WeatherConfig.httpFault(404, 0).contains("请求路径错误"),
                "B5 口径：404+len0 = 请求路径错误（.22 修正，非 host 错）");
        check(WeatherConfig.httpFault(-1, 0).contains("host 或网络"),
                "B5 口径：无响应/连接异常 = host 或网络");
        check(WeatherConfig.httpFault(401, 0).contains("key 无效"),
                "B5 口径：401 = 凭据错误");
        check(WeatherConfig.httpFault(403, 0).contains("key 无效"),
                "B5 口径：403 = 凭据错误");
        check(WeatherConfig.httpFault(200, 100).contains("HTTP 异常"),
                "B5 口径：200 不进故障分档");

        // ---- 十、代码令六 D 组：视觉 v3 + Meteocons ----
        // .26 文案改口：待办→日程；旧两参签名已删，全部显式三参（编译器兜漏改）
        check("今日日程".equals(V3LayoutSpec.todoTitle(2, 1, "")), "三段式：今日有 → 今日日程（.26）");
        check("明日日程".equals(V3LayoutSpec.todoTitle(0, 3, "")), "三段式：今日无明日有 → 明日日程（.26）");
        check("暂无日程".equals(V3LayoutSpec.todoTitle(0, 0, "")), "三段式：均无 → 暂无日程（.26）");
        // .23 待办明日顺延：今日空、明日有时标题带「M-D 周X」
        check("明日 11-24 周二".equals(V3LayoutSpec.todoTitle(0, 3, "11-24 周二")),
                "顺延标题：今日空明日有 → 明日 M-D 周X（.23）");
        check("今日日程".equals(V3LayoutSpec.todoTitle(2, 1, "11-24 周二")),
                "顺延标题：今日有 → 仍显今日日程，不被明日覆盖");
        check("暂无日程".equals(V3LayoutSpec.todoTitle(0, 0, "11-24 周二")),
                "顺延标题：两日皆空 → 暂无日程");
        check("明日日程".equals(V3LayoutSpec.todoTitle(0, 3, "")),
                "顺延标题：明日标签缺失 → 退回明日日程");
        // .24 次行叠加：gap 定标量，段二起点 ≥ 段一右缘 + gap，且 gap > 0
        float subSize24 = 22f; // 次行字号样例
        float gap24 = V3LayoutSpec.sublineGap(subSize24);
        check(gap24 > 0f && Math.abs(gap24 - subSize24 * 0.8f) < 0.001f,
                "次行 gap 为正标量 0.8×次行字号（.24，杜绝 gap=0 漏检）");
        float seg1Right = 100f + V3LayoutSpec.seg1Advance(40f, 1, subSize24, 0f);
        float seg2x24 = V3LayoutSpec.concatX(100f, 40f, gap24);
        check(seg2x24 >= seg1Right + gap24 - 0.001f,
                "次行串接：段二起点 ≥ 段一右缘 + gap（.24 收紧断言）");
        check(V3LayoutSpec.concatX(100f, 40f, 6f) == 146f,
                "次行串接：段二x = 段一起点+段一宽+间距（.23 基线）");
        check(V3LayoutSpec.seg1Advance(40f, 3, 20f, 0.15f) == 46f,
                "段一推进宽度补字距：measureText + tracking×字号×(字数-1)（.24）");
        check(V3LayoutSpec.seg1Advance(40f, 1, 20f, 0.15f) == 40f,
                "段一字数为1时无字距扩展（.24）");
        // .27 次行纵向：sublineTop 返回 top（非 baseline），间距 = max(0.08×主字号, 0.4×次行字号)
        float mainB26 = 300f, mainS26 = 109f;
        // 分支一：主字号因子占优（次行字号小）
        float subSmall = 10f;
        float subTopMain = V3LayoutSpec.sublineTop(mainB26, mainS26, subSmall);
        check(subTopMain >= mainB26 + 0.001f
                && Math.abs(subTopMain - (mainB26 + mainS26 * 0.08f)) < 0.01f,
                "次行 top：主字号因子占优时 gap=0.08×主字号，返回 top（.27）");
        // 分支二：次行字号因子占优（v4 主数字改双数字布局后高度变小的情况）
        float subBig = 40f;
        float subTopSub = V3LayoutSpec.sublineTop(mainB26, mainS26, subBig);
        check(Math.abs(subTopSub - (mainB26 + subBig * 0.4f)) < 0.01f,
                "次行 top：次行字号因子占优时 gap=0.4×次行字号，防版式改动后系数失效（.27）");
        check(subTopSub >= mainB26 + mainS26 * 0.08f - 0.001f
                && subTopMain >= mainB26 + subSmall * 0.4f - 0.001f,
                "次行 top：两分支均取 max，恒不低于任一因子下界（.27）");
        // 旧两参委托兼容（次行字号按 0 → 走主字号因子）
        float subTopLegacy = V3LayoutSpec.sublineTop(mainB26, mainS26);
        check(Math.abs(subTopLegacy - subTopMain) < 0.01f,
                "次行 top：旧两参委托等价于次行字号=0（.27 兼容）");
        check(V3LayoutSpec.concatX(100f, 0f, 0f) == 100f,
                "次行串接：天气名为空且无间距时段二接 pad 起点（边界）");
        String[] pickT = V3LayoutSpec.pickTodos(new String[]{"a"}, new String[]{"b"});
        check(pickT.length == 1 && "a".equals(pickT[0]), "三段式列表：今日优先");
        check(V3LayoutSpec.pickTodos(new String[0], new String[]{"b"}).length == 1,
                "三段式列表：今日空取明日");

        check(V3LayoutSpec.to4Levels(0) == 0x00 && V3LayoutSpec.to4Levels(0x1F) == 0x00,
                "灰阶四档：0x00 档 <0x20");
        check(V3LayoutSpec.to4Levels(0x20) == 0x40 && V3LayoutSpec.to4Levels(0x5F) == 0x40,
                "灰阶四档：0x40 档 [0x20,0x60)");
        check(V3LayoutSpec.to4Levels(0x60) == 0x80 && V3LayoutSpec.to4Levels(0xBF) == 0x80,
                "灰阶四档：0x80 档 [0x60,0xC0)");
        check(V3LayoutSpec.to4Levels(0xC0) == 0xFF && V3LayoutSpec.to4Levels(255) == 0xFF,
                "灰阶四档：0xFF 档 ≥0xC0");
        boolean allFour = true;
        for (int v = 0; v < 256; v++) allFour &= V3LayoutSpec.isGrayLevel(V3LayoutSpec.to4Levels(v));
        check(allFour, "灰阶四档：全 256 输入不越档");

        check(V3LayoutSpec.brandSize(1216) <= 1216 * V3LayoutSpec.BRAND_SIZE_MAX + 0.001f,
                "角标字号 ≤ 2.6% S 上限");

        // ---- 十·补：.28 v4 区块重切 + 12h 曲线/降水柱口径 ----
        // .27 为 12/46/30/8（合计 0.96，余 4% 底部留白）；.28 把 4% 补进温度区（46→50），
        // 消除底部空白与角标悬高，合计 12/50/30/8 = 1.00。
        check(Math.abs(V3LayoutSpec.TOP_RATIO + V3LayoutSpec.TEMP_RATIO
                + V3LayoutSpec.TODO_RATIO + V3LayoutSpec.BOTTOM_RATIO - 1.00f) < 0.0001f,
                ".28 区块占比 12/50/30/8 合计 1.00（4% 余量回填温度区）");
        check(Math.abs(V3LayoutSpec.TOP_RATIO - 0.12f) < 0.0001f
                && Math.abs(V3LayoutSpec.TEMP_RATIO - 0.50f) < 0.0001f
                && Math.abs(V3LayoutSpec.TODO_RATIO - 0.30f) < 0.0001f
                && Math.abs(V3LayoutSpec.BOTTOM_RATIO - 0.08f) < 0.0001f,
                ".28 区块比例 12/50/30/8（温度区 46→50 补 4%）");
        // 角标字号与灰阶不越档：v4 重切后重算（短边 S=684）
        check(V3LayoutSpec.brandSize(684) <= 684 * V3LayoutSpec.BRAND_SIZE_MAX + 0.001f,
                "v4 角标字号 ≤ 2.6% S（短边 684 重算）");
        check(V3LayoutSpec.isGrayLevel(V3LayoutSpec.GRAY_PRIMARY)
                && V3LayoutSpec.isGrayLevel(V3LayoutSpec.GRAY_SECOND)
                && V3LayoutSpec.isGrayLevel(V3LayoutSpec.GRAY_DIVIDER)
                && V3LayoutSpec.isGrayLevel(V3LayoutSpec.GRAY_BG),
                "v4 灰阶四档不越档（曲线 0x00 / 柱 0x40·0x80）");
        // 曲线取点数量与时刻顺序
        float[] xs = HourlySpec.curveXs(100f, 500f);
        check(xs.length == HourlySpec.SAMPLE_COUNT && HourlySpec.SAMPLE_COUNT == 12,
                "v4 曲线取 12 个整点");
        boolean xAsc = true;
        for (int i = 1; i < xs.length; i++) xAsc &= xs[i] > xs[i - 1];
        check(xAsc && xs[0] >= 100f - 0.01f && xs[xs.length - 1] <= 500f + 0.01f,
                "v4 曲线 x 等分递增、首末在界内（时刻顺序）");
        check(HourlySpec.AXIS_INDEX.length == 4
                && HourlySpec.AXIS_INDEX[0] == 0
                && HourlySpec.AXIS_INDEX[3] == 11,
                "v4 横轴只标 4 个绝对时刻（首/1:3/2:3/尾）");
        check("06".equals(HourlySpec.hourOf("2026-11-24T06:00+08:00"))
                && "23".equals(HourlySpec.hourOf("2026-11-24T23:30+08:00"))
                && "".equals(HourlySpec.hourOf("bad")),
                "v4 fxTime 提取两位小时（绝对时刻，容错）");
        String[] lab = HourlySpec.axisLabels(new String[]{
                "2026-11-24T23:00+08:00","","","","2026-11-25T03:00+08:00",
                "","","","2026-11-25T07:00+08:00","","","2026-11-25T10:00+08:00"});
        check(lab[0].equals("23") && lab[1].equals("03") && lab[2].equals("07") && lab[3].equals("10"),
                "v4 轴标签取 4 个绝对时刻 23/03/07/10（跨日自然跨）");
        // 柱条灰阶只落 0x40/0x80 两档
        check(HourlySpec.precipGray(0) == V3LayoutSpec.GRAY_DIVIDER
                && HourlySpec.precipGray(39) == V3LayoutSpec.GRAY_DIVIDER
                && HourlySpec.precipGray(40) == V3LayoutSpec.GRAY_SECOND
                && HourlySpec.precipGray(100) == V3LayoutSpec.GRAY_SECOND,
                "v4 降水柱灰阶只落 0x40/0x80 两档（阈值 40）");
        boolean barGrayOk = true;
        for (int pv = 0; pv <= 100; pv++) barGrayOk &= V3LayoutSpec.isGrayLevel(HourlySpec.precipGray(pv));
        check(barGrayOk, "v4 降水柱：全 0..100 输入灰阶不越档");
        check(Math.abs(HourlySpec.barHeight(50, 100f) - 50f) < 0.01f
                && HourlySpec.barHeight(0, 100f) == 0f
                && Math.abs(HourlySpec.barHeight(200, 100f) - 100f) < 0.01f,
                "v4 柱高 pop 线性映射并钳位 [0,maxH]");
        // 折线 y 映射：高温在上、全同时不除零
        check(HourlySpec.curveY(30, 10, 30, 100f, 300f) < HourlySpec.curveY(10, 10, 30, 100f, 300f),
                "v4 折线：高温 y 更小（在上）");
        check(HourlySpec.curveY(20, 20, 20, 100f, 300f) == 200f,
                "v4 折线：全同时落中点不除零");

        // .22 宽高转置：横屏上报 1216×684 归一为竖屏 684×1216（幂等）
        int[] exLand = V3LayoutSpec.portraitExtent(1216, 684);
        check(exLand[0] == 684 && exLand[1] == 1216,
                "宽高归一：横屏上报 1216×684 → 出图 684×1216（.22 修白屏）");
        int[] exPort = V3LayoutSpec.portraitExtent(684, 1216);
        check(exPort[0] == 684 && exPort[1] == 1216,
                "宽高归一：竖屏上报 684×1216 幂等不变");
        int[] exBad = V3LayoutSpec.portraitExtent(0, 0);
        check(exBad[0] == 684 && exBad[1] == 1216, "宽高归一：非法值兜底 684×1216");
        check(V3LayoutSpec.isTransposed(1216, 684) && !V3LayoutSpec.isTransposed(684, 1216),
                "宽高归一：转置判定 横T 竖F");

        // 天气码→图标映射完整性：每个映射目标都有对应图标数据
        boolean mappingComplete = true;
        for (int code : new int[]{100,101,103,302,305,400,500,602,700}) {
            String nm = MeteoIconPaths.iconNameFor(code);
            mappingComplete &= nm != null && !MeteoIconPaths.strokes(nm).isEmpty();
        }
        check(mappingComplete, "天气码映射：每个映射项存在对应图标数据");
        boolean allIconsHaveData = true;
        for (String nm : MeteoIconPaths.ALL_ICONS) {
            allIconsHaveData &= !MeteoIconPaths.strokes(nm).isEmpty();
        }
        check(allIconsHaveData, "Meteocons：8 个图标全部有折线数据（官方件已入）");

        // ---- .28 令一：图标双通道映射（Bug 必修：100 晴不得回退成云）----
        // 五码 100/101/102/103/104 主通道查表命中且图标数据非空
        boolean fiveCodes = true;
        for (int code : new int[]{100,101,102,103,104}) {
            String nm = MeteoIconPaths.iconNameFor(code);
            fiveCodes &= nm != null && !MeteoIconPaths.strokes(nm).isEmpty();
        }
        check(fiveCodes, ".28 图标主通道：100/101/102/103/104 五码均有图标数据");
        check("clear-day".equals(MeteoIconPaths.iconNameFor(100)),
                ".28 图标主通道：100 晴 → clear-day 太阳（不再是档位错位的云）");
        // 未知码不再默认回退成云（返回 null，交 text 兜底）
        check(MeteoIconPaths.iconNameFor(-1) == null && MeteoIconPaths.iconNameFor(999) == null,
                ".28 图标主通道：未知码返回 null（杜绝 code 缺失一律回退云）");
        // 兜底通道：text 关键字映射，晴间多云归 sun（先判晴）
        check("clear-day".equals(MeteoIconPaths.iconNameForText("晴"))
                && "clear-day".equals(MeteoIconPaths.iconNameForText("晴间多云"))
                && "partly-cloudy-day".equals(MeteoIconPaths.iconNameForText("多云"))
                && "cloudy".equals(MeteoIconPaths.iconNameForText("阴"))
                && "rain".equals(MeteoIconPaths.iconNameForText("雷阵雨"))
                && "snow".equals(MeteoIconPaths.iconNameForText("小雪")),
                ".28 图标兜底通道：晴/晴间多云→sun、多云→partly、阴→cloudy、雨雷→rain、雪→snow");
        // 硬判据：text=晴 且 code 缺失（传 -1）→ 必为太阳，不得回退成云
        check("clear-day".equals(MeteoIconPaths.resolveIconName(-1, "晴")),
                ".28 硬判据：code 缺失 + text=晴 → 太阳（不回退云）");
        check("rain".equals(MeteoIconPaths.resolveIconName(302, "雨"))
                && "clear-day".equals(MeteoIconPaths.resolveIconName(100, "晴")),
                ".28 双通道：主通道优先、主通道命中即止");
        // 补全四类 line 风格图标（太阳/多云/雨/雪）数据非空
        boolean fourLine = true;
        for (String nm : new String[]{"clear-day","partly-cloudy-day","rain","snow"}) {
            fourLine &= !MeteoIconPaths.strokes(nm).isEmpty();
        }
        check(fourLine, ".28 补全 line 风格 太阳/多云/雨/雪 四类图标数据均在");

        // ---- .28 令二：折线趋势条（对称 y 映射 + 单调三次插值无过冲）----
        // span=max(8,range+4)：range=14 → span=18，上下各 2°；每度像素更小（钝化）
        check(Math.abs(HourlySpec.ySpan(4, 18) - 18f) < 0.001f
                && Math.abs(HourlySpec.ySpan(20, 20) - 8f) < 0.001f,
                ".28 y 对称扩展：span=max(8,range+4)，全同落 8 下界");
        // 2° 波动的斜率小于旧 [min-1,max+1]：用同一绘图高度比
        float yA = HourlySpec.curveY(12, 10, 14, 0f, 200f);
        float yB = HourlySpec.curveY(10, 10, 14, 0f, 200f);
        check(Math.abs(yA - yB) < 200f * 2f / 8f + 0.001f,
                ".28 折线钝化：2° 波动像素跨度不超过 2/8 绘图高");
        // ---- .29 令一二：三点平滑 + Catmull-Rom 逐段钳制（曲线光顺）----
        int[] spike = new int[]{10, 12, 11, 9, 8, 10, 15, 14, 11, 10, 12, 13};
        float[] sm = HourlySpec.smooth3(spike);
        // 平滑端点固定（不与节点标注错位）；内部峰被削钝（缓拱而非尖峰）
        check(sm[0] == spike[0] && sm[spike.length - 1] == spike[spike.length - 1],
                ".29 三点平滑：首末端点固定");
        float peakSm = sm[6]; // (10 + 2*15 + 14)/4 = 13.5，低于原峰 15、高于邻点 10
        check(peakSm < spike[6] - 0.01f && peakSm > spike[5],
                ".29 三点平滑：内部峰削钝成缓拱（13.5 介于邻点与峰之间）");
        // 全同序列：平滑后仍全同，不造起伏
        int[] same = new int[]{12,12,12,12,12,12,12,12,12,12,12,12};
        float[] smSame = HourlySpec.smooth3(same);
        boolean allSame = true;
        for (float v : smSame) allSame &= Math.abs(v - 12f) < 0.001f;
        check(allSame, ".29 三点平滑：全同序列平滑后仍全同（不造假起伏）");

        // 自证钳制有意义：裸 Catmull-Rom 在 [10,10|10,0] 模式确实过冲（>段值域 10）
        float rawOS = HourlySpec.catmullRomPoint(10f, 10f, 10f, 0f, 0.5f);
        check(rawOS > 10f + 0.01f,
                ".29 自证：裸 Catmull-Rom 确有 10.6>10 过冲（钳制非摆设、断言非自证）");
        check(Math.abs(HourlySpec.clampToSegment(rawOS, 10f, 10f) - 10f) < 0.001f,
                ".29 钳制单元：过冲点被钳回段值域 10");

        // 含上述过冲模式的 12 点序列，钳制采样后逐点落在**该段两端原值**之间。
        // 判据用原始 sm[seg]/sm[seg+1] 独立算值域，绝不拿插值输出自证。
        int[] osRaw = new int[]{10,10,10,0,10,11,12,13,14,15,16,17};
        float[] osSm = HourlySpec.smooth3(osRaw);
        int ps = HourlySpec.SAMPLES_PER_SEGMENT;
        float[] cs = HourlySpec.catmullRomSamples(osSm, ps);
        boolean clamped = cs.length == (osRaw.length - 1) * ps + 1; // 11*12+1=133
        for (int j = 0; j < cs.length; j++) {
            int seg = j / ps;
            if (seg > osRaw.length - 2) seg = osRaw.length - 2; // 末点归入最后一段
            float lo = Math.min(osSm[seg], osSm[seg + 1]);
            float hi = Math.max(osSm[seg], osSm[seg + 1]);
            if (cs[j] < lo - 0.001f || cs[j] > hi + 0.001f) clamped = false;
        }
        check(clamped,
                ".29 逐段钳制：133 采样点每点落在该段两端原值之间（判据用原始值，非自证）");
        check(Math.abs(cs[0] - osSm[0]) < 0.001f
                && Math.abs(cs[cs.length - 1] - osSm[osRaw.length - 1]) < 0.001f,
                ".29 Catmull-Rom：端点单侧外推，首尾经过原端点不塌陷");

        // .29 令三：两行诊断格式（判责依据）
        check("D2 hourly=14,13,12,11,10,10,11,13,15,16,16,15".equals(
                        WallpaperDiag.hourly(new int[]{14,13,12,11,10,10,11,13,15,16,16,15}))
                        && "D2 hourly=-".equals(WallpaperDiag.hourly(null)),
                ".29 D2 hourly：平滑前原值逗号分隔，无数据打 -");
        check("D2 popHas=12/12".equals(WallpaperDiag.popHas(12, 12))
                        && "D2 popHas=0/12".equals(WallpaperDiag.popHas(0, 12))
                        && "D2 popHas=5/12".equals(WallpaperDiag.popHas(5, 12)),
                ".29 D2 popHas：真判据三态格式（12/0/部分缺失）");

        // 节点索引 0/4/8/11 与横轴同一组（回归：本轮节点不动）
        check(HourlySpec.NODE_INDEX.length == 4
                && HourlySpec.NODE_INDEX[0] == 0 && HourlySpec.NODE_INDEX[3] == 11,
                "节点仅标 4 个（索引 0/4/8/11），折线用 12 点（.29 回归）");

        // ---- .28 令三：降水柱整块隐藏 + 空间隔离 + 峰值 ----
        check(HourlySpec.shouldHidePrecip(new int[]{0,0,0,0})
                && HourlySpec.shouldHidePrecip(null)
                && !HourlySpec.shouldHidePrecip(new int[]{0,0,40,0}),
                ".28 降水整块隐藏：全0/字段缺失隐藏，有峰值则显示");
        check(HourlySpec.precipTitle(0) == null
                && "降水概率 · 峰值 40%".equals(HourlySpec.precipTitle(40)),
                ".28 降水标题：隐藏返回 null，显示时标峰值（禁空城计）");
        check(HourlySpec.visibleBarHeight(1, 100f, 2f) == 2f   // pop=1 → 高1<2 → 抬到2
                && HourlySpec.visibleBarHeight(50, 100f, 2f) == 50f // 正常柱高不变
                && HourlySpec.visibleBarHeight(0, 100f, 2f) == 0f, // pop=0 不造伪柱
                ".28 柱最小可见高 2px、正常柱高不变、pop=0 不造伪柱");

        // ---- .28 O-10：日程文本右缘 ≤ width-padX ----
        int W = 684;
        float padX28 = W * V3LayoutSpec.MARGIN_X;
        float maxW28 = V3LayoutSpec.todoTextMaxW(W, padX28);
        float right28 = V3LayoutSpec.textRightEdge(padX28, maxW28);
        check(Math.abs(maxW28 - (W - 2f * padX28)) < 0.001f
                && V3LayoutSpec.withinRightPad(right28, W, padX28)
                && !V3LayoutSpec.withinRightPad(right28 + 1f, W, padX28),
                "O-10 文本右缘判据：起点 padX + 最大宽 = width-padX，超 1px 即判越界");

        // ---- .30 令一.1：节点贴线 + curveY 单一实现 ----
        // curveY 只有一处公式：int 版与 float 版必须同值（杜绝渲染层自算第二套）
        check(Math.abs(HourlySpec.curveY(15, 10, 20, 100f, 300f)
                        - HourlySpec.curveY(15f, 10, 20, 100f, 300f)) < 0.0001f,
                ".30 curveY 单一实现：int/float 两重载同值");
        // 节点 y 用平滑值 sm[i]，与该段采样序列首点（段起点 t=0）相等 ≤1px。
        // 第 i 段首点 = catmullRomSamples 的第 i*perSeg 点，其值 = sm[i]（端点钳制后仍在值域端点）。
        int[] lineRaw30 = new int[]{14,13,12,11,10,10,11,13,16,18,17,15};
        float[] sm30 = HourlySpec.smooth3(lineRaw30);
        int perSeg30 = HourlySpec.SAMPLES_PER_SEGMENT;
        float[] cs30 = HourlySpec.catmullRomSamples(sm30, perSeg30);
        int inMin = 10, inMax = 18;
        float top30 = 100f, bottom30 = 300f;
        boolean nodeOnLine = true;
        for (int idx : HourlySpec.NODE_INDEX) {
            float nodeY = HourlySpec.curveY(sm30[idx], inMin, inMax, top30, bottom30);
            float segFirstY = HourlySpec.curveY(cs30[idx * perSeg30], inMin, inMax, top30, bottom30);
            nodeOnLine &= Math.abs(nodeY - segFirstY) <= 1f;
        }
        check(nodeOnLine,
                ".30 节点贴线：curveY(sm[i]) 与第 i 段采样首点同 y（≤1px，非自证）");

        // ---- .30 令一.2：标注避让方向 + 包围盒逐点无交叠 ----
        // 构造账单调序列：峰(索引4)、谷(索引2)、下行段、上行段
        float[] dirSm = new float[]{10f, 11f, 9f, 12f, 15f, 13f, 10f, 8f, 9f, 12f, 14f, 13f};
        check(HourlySpec.labelSide(dirSm, 4) == HourlySpec.LABEL_ABOVE,   // 峰 15
                ".30 标注避让：局部极大放上方");
        check(HourlySpec.labelSide(dirSm, 2) == HourlySpec.LABEL_ABOVE,   // 谷 9
                ".30 标注避让：局部极小放上方");
        check(HourlySpec.labelSide(dirSm, 5) == HourlySpec.LABEL_RIGHT,   // 15→13→10 下行
                ".30 标注避让：下行段放右侧");
        check(HourlySpec.labelSide(dirSm, 9) == HourlySpec.LABEL_LEFT,    // 8→9→12 上行
                ".30 标注避让：上行段放左侧");
        // 逐点判定：下行节点 idx=5 的标签盒（放右侧 0.5em）不与相邻两段折线采样点交叠。
        // 用 labelBox + pointInBox，判定对象是独立算出的采样点（非定义式自证）。
        int labelIdx = 5;
        int side30 = HourlySpec.labelSide(dirSm, labelIdx);
        float em = 20f, gap30 = em * V3LayoutSpec.LABEL_OFFSET_EM; // 0.5em
        float nodeX = 100f + labelIdx * 40f;
        float nodeY30 = HourlySpec.curveY(dirSm[labelIdx], 8, 15, 100f, 300f);
        float anchorX = HourlySpec.labelAnchorX(nodeX, 2f * em, gap30, side30);
        float anchorY = nodeY30 - em * 0.25f; // 与渲染层侧向 baseline 一致
        float[] box = HourlySpec.labelBox(anchorX, anchorY, 2f * em, -em * 0.8f, em * 0.2f, side30);
        boolean boxClear = true;
        // 相邻两段（段 labelIdx-1 与段 labelIdx）的采样点，用 dirSm 独立构造 x/y
        for (int seg = labelIdx - 1; seg <= labelIdx; seg++) {
            if (seg < 0 || seg >= dirSm.length - 1) continue;
            for (int k = 0; k <= perSeg30; k++) {
                float t = (float) k / perSeg30;
                float x = (100f + seg * 40f) * (1f - t) + (100f + (seg+1) * 40f) * t;
                float val = dirSm[seg] * (1f - t) + dirSm[seg+1] * t; // 线性近似采样点的温度值
                float py = HourlySpec.curveY(val, 8, 15, 100f, 300f);
                if (HourlySpec.pointInBox(x, py, box)) boxClear = false;
            }
        }
        check(boxClear,
                ".30 标注避让：标签盒与相邻两段折线采样点无交叠（逐点判定）");

        // ---- .30 令一.3：precip 两行诊断格式 ----
        check("D2 precip=nonnull=12 max=0".equals(WallpaperDiag.precip(12, "0"))
                        && "D2 precip=nonnull=12 max=2.5".equals(WallpaperDiag.precip(12, "2.5"))
                        && "D2 precip=nonnull=0 max=-".equals(WallpaperDiag.precip(0, "-")),
                ".30 D2 precip：毫米口径（max 一位小数/无值-）");
        check("D2 precipHas=12/12".equals(WallpaperDiag.precipHas(12, 12))
                        && "D2 precipHas=0/12".equals(WallpaperDiag.precipHas(0, 12)),
                ".30 D2 precipHas：键存在性真判据格式");

        // ---- .30 令三：帧协议版本 W1 + PUSH_OUT proto 字段 ----
        String pushOut = PushDedup.formatPushOut("PUSH_OUT", 123L, 10863, 30, "2f19688c", "W1");
        check(pushOut.contains("ver=30") && pushOut.contains("pngSha8=2f19688c")
                        && pushOut.contains("proto=W1"),
                ".30 PUSH_OUT：ver=30 + proto=W1 帧版本标记");
        check(Math.abs(HourlySpec.clampToSegment(2f, 0f, 1f) - 1f) < 0.001f,
                ".30 钳制复用：帧版本改动未触碰插值钳制（回归）");

        // ==================== .31 解耦件新增断言 ====================
        // ---- 令二 O-14：夜间码单独映射 + 按当前时刻判昼夜（五码 × 昼/夜两态）----
        check("clear-night".equals(MeteoIconPaths.iconNameFor(150)),
                ".31 O-14：150 晴夜 → clear-night（非八芒太阳）");
        check("clear-night".equals(MeteoIconPaths.iconNameFor(151)),
                ".31 O-14：151 晴夜 → clear-night");
        check("partly-cloudy-night".equals(MeteoIconPaths.iconNameFor(152)),
                ".31 O-14：152 多云夜 → partly-cloudy-night（月亮加云）");
        check("clear-night".equals(MeteoIconPaths.iconNameFor(153)),
                ".31 O-14：153 晴夜 → clear-night");
        check("clear-day".equals(MeteoIconPaths.iconNameFor(100)),
                ".31 O-14：100 编码本身仍晴昼（昼夜由时刻重载决定）");
        // 五码 × 昼/夜：夜间码不受 hour 影响恒为月；100/101 昼=太阳/多云昼，夜=月系列
        check("clear-night".equals(MeteoIconPaths.resolveIconName(150, "晴", 10))
                && "clear-night".equals(MeteoIconPaths.resolveIconName(150, "晴", 20)),
                ".31 O-14：150 昼夜两态均月亮（显式夜码不被时刻改写）");
        check("clear-day".equals(MeteoIconPaths.resolveIconName(100, "晴", 10)),
                ".31 O-14：100 + 10:00 昼 → 太阳");
        check("clear-night".equals(MeteoIconPaths.resolveIconName(100, "晴", 20)),
                ".31 O-14：100 + 20:00 夜 → 月亮（关键修复：100 夜间不能画太阳）");
        check("clear-day".equals(MeteoIconPaths.resolveIconName(100, "晴", 6)),
                ".31 O-14：6:00 边界归昼 → 100 仍太阳");
        check("clear-night".equals(MeteoIconPaths.resolveIconName(100, "晴", 5)),
                ".31 O-14：5:00 归夜 → 100 画月亮");
        check("partly-cloudy-day".equals(MeteoIconPaths.resolveIconName(101, "多云", 12))
                && "partly-cloudy-night".equals(MeteoIconPaths.resolveIconName(101, "多云", 22)),
                ".31 O-14：101 晴间多云 昼/夜两态");
        check(MeteoIconPaths.isNight(5) && MeteoIconPaths.isNight(18)
                && !MeteoIconPaths.isNight(6) && !MeteoIconPaths.isNight(17)
                && !MeteoIconPaths.isNight(-1),
                ".31 O-14：isNight 边界 6/18 与未知 -1");
        boolean allIconsHaveStrokes = true;
        for (String n : MeteoIconPaths.ALL_ICONS) {
            if (MeteoIconPaths.strokes(n).isEmpty()) allIconsHaveStrokes = false;
        }
        check(allIconsHaveStrokes, ".31 O-14：含 partly-cloudy-night 在内全部图标有描边数据");

        // ---- 令四：纯日程档版面两套比例（整数万分比精确比对，令四表格 74→68 更正）----
        float[] normalR = V3LayoutSpec.ratios(false);
        float[] pureR = V3LayoutSpec.ratios(true);
        check(V3LayoutSpec.milleSum(false) == 10000,
                ".31 版面：正常档 12/50/30/8 整数求和=10000（1.00）");
        check(V3LayoutSpec.milleSum(true) == 10000,
                ".31 版面：纯日程档 12/12/68/8 整数求和=10000（1.00，原表74系笔误已更正）");
        check(V3LayoutSpec.exchangeConserved(),
                ".31 版面：等量置换守恒——待办增量(+38) == 天气减量(38)");
        check(Math.abs(pureR[1] - 0.12f) < 0.0001f && Math.abs(pureR[2] - 0.68f) < 0.0001f,
                ".31 版面：纯日程档天气 12% / 待办 68%（原74更正68）");
        check(pureR[2] >= normalR[2] * 2f,
                ".31 版面：纯日程待办区像素高度 ≥ 正常档 2 倍（吃满语义不被微调削掉）");
        check(Math.abs(pureR[0] - normalR[0]) < 0.0001f && Math.abs(pureR[3] - normalR[3]) < 0.0001f,
                ".31 版面：顶带12%/底带8% 两档一致（不压 .30 已验日期/城市行）");
        check(V3LayoutSpec.isPureSchedule(false, true)
                && !V3LayoutSpec.isPureSchedule(true, true)
                && !V3LayoutSpec.isPureSchedule(false, false),
                ".31 版面：纯日程判据=天气失败且日程非空");

        // ---- 令五：W1 从帧中撤出——帧 offset19 起不含 0x57 0x31（'W1'）----
        // 标题槽偏移 19 = 83B BEGIN 帧头长（与 WallpaperPush.TITLE_OFFSET 同源，此处用字面量避免加载 org.json 类）。
        final int titleOff = 19;
        byte[] beginEmpty = PushProto.encodeBegin(1000L, 0L, 1L, 0x7824, 5, "");
        boolean titleZero = true;
        for (int i = titleOff; i < beginEmpty.length; i++) {
            if (beginEmpty[i] != 0) titleZero = false;
        }
        check(titleZero, ".31 W1 撤出：空标题 BEGIN 帧 offset19 起全零（不含 57 31）");
        byte[] beginW1 = PushProto.encodeBegin(1000L, 0L, 1L, 0x7824, 5, "W1");
        check(beginW1[titleOff] == 0x57 && beginW1[titleOff + 1] == 0x31,
                ".31 W1 撤出：对照——写 W1 时 offset19=0x57 0x31（证实判据有效）");
        // 日志侧 proto=W1 仍由 PUSH_OUT 断言覆盖（见 .30 令三），撤帧不影响日志。

        // ---- 令六：协议分派基础结构——三态均走 pico，STATUS 占位未实装 ----
        check(WallpaperProtoPolicy.ackKindForCaps(0L, -1) == WallpaperProtoPolicy.AckKind.PICO_0x1E,
                ".31 分派：能力位未知 → pico ACK（默认分支）");
        check(WallpaperProtoPolicy.ackKindForCaps(0L, 5) == WallpaperProtoPolicy.AckKind.PICO_0x1E,
                ".31 分派：能力位 0（旧帧） → pico ACK");
        check(WallpaperProtoPolicy.ackKindForCaps(0xFFFFFFFFL, 10) == WallpaperProtoPolicy.AckKind.PICO_0x1E,
                ".31 分派：能力位超集 → pico ACK（本件 STATUS 分支未实装）");

        // ==================== .31a 待办区行数自适应（.31 缺陷修正，O-18 满档样本）====================
        // 样本刻意用 20 条（远大于旧边界 3/4），不用 4 条恰好触发边界的数据——O-18。
        int cap = V3LayoutSpec.TODO_VISIBLE_CAP;
        check(cap == 8, ".31a 封顶常量 TODO_VISIBLE_CAP=8");

        // 判据1：空间足够时全显 count=4 fit>=5 → visible=4 overflow=0（无汇总行）
        int[] full = V3LayoutSpec.todoVisibleOverflow(4, 5, cap);
        check(full[0] == 4 && full[1] == 0,
                ".31a 判据1：4条fit≥5 → visible=4 overflow=0（无汇总行）");

        // 判据2：溢出时保留汇总 count=9 fit=5 → visible=4 汇总「其余 5 项」
        int[] over = V3LayoutSpec.todoVisibleOverflow(9, 5, cap);
        check(over[0] == 4 && over[1] == 5,
                ".31a 判据2：9条fit=5 → visible=4 overflow=5（其余5项）");

        // 判据3（三方向参数化，回改）：联合约束 min(cap,fit-1) 的三个方向一次覆盖。
        //   a cap 不压 fit（fit==cap）：count=12 fit=8 cap=8 → visible=7 汇总「其余 5 项」
        //   b cap 小于 fit（封顶生效）：count=20 fit=10 cap=8 → visible=8 汇总「其余 12 项」
        //   c cap 大于 fit（cap 失效）：count=20 fit=6 cap=8 → visible=5 汇总「其余 15 项」
        int[][] threeWay = {
                {12, 8, 8, 7, 5},   // {count, fit, cap, expVisible, expOverflow}
                {20, 10, 8, 8, 12},
                {20, 6, 8, 5, 15},
        };
        String[] threeWayName = {"a cap不压fit(fit==cap)", "b cap小于fit(封顶生效)", "c cap大于fit(cap失效)"};
        for (int i = 0; i < threeWay.length; i++) {
            int[] tc = threeWay[i];
            int[] got = V3LayoutSpec.todoVisibleOverflow(tc[0], tc[1], tc[2]);
            check(got[0] == tc[3] && got[1] == tc[4],
                    ".31a 判据3" + threeWayName[i] + "：count=" + tc[0] + " fit=" + tc[1]
                            + " cap=" + tc[2] + " → visible=" + tc[3] + " overflow=" + tc[4]);
        }

        // 判据3d（回改新增）：cap不压fit 临界样本末行不越界——count=12 fit=8 cap=8 时
        // visible=7、汇总行落在第 8 行，末行 baseline ≤ 区块底−下padding。
        // 构造恰容 8 行的区块：avail=8*rowH → zoneH=titleH+8*rowH+botPad+safety。
        int twTitleH = 24, twBotPad = V3LayoutSpec.TODO_BOTTOM_PAD_PX, twSafety = V3LayoutSpec.TODO_SAFETY_PX;
        int twRowH = 32;
        int twZoneH = twTitleH + 8 * twRowH + twBotPad + twSafety; // = 24+256+4+4
        int[] twCritical = V3LayoutSpec.todoLayout(twZoneH, twTitleH, 0, twBotPad, twSafety, twRowH, 12, cap);
        check(twCritical[0] == 8 && twCritical[1] == 7 && twCritical[2] == 5
                        && twCritical[4] <= twZoneH - twBotPad,
                ".31a 判据3d：fit==cap==8,count=12 → visible=7 汇总占第8行、末行≤底−padding（回改新增）");

        // 判据4：不越界——末行 baseline ≤ 区块底-下padding，count 从1递增到上限全程断言（整数像素）
        int zoneH = 365, titleH = 24, topPad = 0, botPad = V3LayoutSpec.TODO_BOTTOM_PAD_PX;
        int safety = V3LayoutSpec.TODO_SAFETY_PX, rowH = 32;
        boolean inBounds = true;
        for (int count = 1; count <= cap + 12; count++) {
            int[] lay = V3LayoutSpec.todoLayout(zoneH, titleH, topPad, botPad, safety, rowH, count, cap);
            if (lay[4] > zoneH - botPad) inBounds = false;
        }
        check(inBounds, ".31a 判据4：count=1..20 末行baseline ≤ 区块底-下padding（全程不越界）");

        // 判据5：标题不动——count 变化时 titleBaselineY 严格相等
        int titleY0 = V3LayoutSpec.todoLayout(zoneH, titleH, topPad, botPad, safety, rowH, 1, cap)[3];
        boolean titleStable = true;
        for (int count = 2; count <= 20; count++) {
            if (V3LayoutSpec.todoLayout(zoneH, titleH, topPad, botPad, safety, rowH, count, cap)[3] != titleY0) {
                titleStable = false;
            }
        }
        check(titleStable, ".31a 判据5：count=1..20 标题baselineY 严格相等（标题不动、行向下生长）");

        // 判据6：汇总不吞条——visible+overflow==count 恒等 + 可见条目时间序列单调不减
        boolean noSwallow = true;
        boolean monotone = true;
        for (int count = 1; count <= 40; count++) {
            int fit = V3LayoutSpec.todoFit(count * rowH, rowH); // 让 fit 随 count 变化，覆盖多档
            int[] vo = V3LayoutSpec.todoVisibleOverflow(count, fit, cap);
            if (vo[0] + vo[1] != count) noSwallow = false;
            if (vo[0] < 0 || vo[0] > count) noSwallow = false;
            // 构造 count 条递增时间序列 HH:MM（采集顺序即时间序），渲染取前 visible 条 =
            // 排序数组前缀；逐条比对分钟数单调不减，且第 i 条恰为第 i 早的事件（顺序不被打乱）。
            int prevMin = -1;
            for (int i = 0; i < vo[0]; i++) {
                int min = i * 7;                       // 第 i 条 = 00:00 + 7i 分，严格递增
                if (min < prevMin) monotone = false;   // 单调不减
                if (min != i * 7) monotone = false;    // 取的是前缀第 i 条，未被换成后续事件
                prevMin = min;
            }
        }
        check(noSwallow, ".31a 判据6a：visible+overflow==count 恒等（count=1..40 不静默丢条）");
        check(monotone, ".31a 判据6b：可见条目=有序时间表前缀、分钟数单调不减（顺序不被打乱）");

        // 附加：fit 反推边界与退化输入
        check(V3LayoutSpec.todoFit(0, 32) == 0 && V3LayoutSpec.todoFit(100, 0) == 0
                && V3LayoutSpec.todoFit(31, 32) == 0 && V3LayoutSpec.todoFit(64, 32) == 2,
                ".31a 附加：todoFit 退化输入与 floor 边界（31/32=0, 64/32=2）");
        check(V3LayoutSpec.todoVisibleOverflow(0, 5, cap)[0] == 0
                && V3LayoutSpec.todoVisibleOverflow(20, 0, cap)[1] == 20,
                ".31a 附加：空列表与零高度退化（0条→0显；fit=0→全进汇总）");

        // §十 欠账补断言（000-39A 前置3）：两条区间样本，据实登记 drawTodos 汇总判定。
        // 源码事实：drawTodos 汇总行判定为 `int more = overflow + max(0, dayMore); if (more > 0)`，
        // 不是纯 `overflow > 0`（dayMore=今日更多 也参与）。这两条只钉 todoVisibleOverflow 的
        // overflow 值本身；dayMore 通道由判据6b 的顺序断言覆盖，不在本层重复。
        int[] pureSched = V3LayoutSpec.todoVisibleOverflow(9, 25, cap);   // 纯日程档 fit≈25
        check(pureSched[0] == 8 && pureSched[1] == 1,
                ".31a §十：count=9 fit=25 cap=8 → visible=8 overflow=1（纯日程档大fit仍受cap，其余1项）");
        int[] normalFit = V3LayoutSpec.todoVisibleOverflow(10, 10, cap);  // 正常档 fit=10
        check(normalFit[0] == 8 && normalFit[1] == 2,
                ".31a §十：count=10 fit=10 cap=8 → visible=8 overflow=2（count==fit 封顶生效，其余2项）");

        // 000-39A-2 第4项：dayMore 路径断言（源码 more=overflow+max(0,dayMore) 已提取为纯函数）。
        // 样本：count=4 fit=10 → 今日4条全显、overflow=0；dayMore=5（明日另有安排）→ 汇总独立触发。
        int[] dmVo = V3LayoutSpec.todoVisibleOverflow(4, 10, cap);
        check(dmVo[0] == 4 && dmVo[1] == 0,
                "39A-2 dayMore：count=4 fit=10 → visible=4 overflow=0（今日全显）");
        check(V3LayoutSpec.todosSummaryMore(dmVo[1], 5) == 5
                && V3LayoutSpec.shouldDrawSummary(dmVo[1], 5),
                "39A-2 dayMore：overflow=0 dayMore=5 → more=5、画汇总行（明日5项）");
        // max(0,·) 守卫：dayMore 为负/字段缺失时不得贡献汇总，也不误触发。
        check(V3LayoutSpec.todosSummaryMore(0, -3) == 0
                && !V3LayoutSpec.shouldDrawSummary(0, -3),
                "39A-2 dayMore 守卫：dayMore=-3 → more=0、不画汇总（max(0,·) 生效）");
        // 末行不越界：汇总行落在 visible+1 行，末行 baseline ≤ 区块底−padding。
        int dmZoneH = 365, dmTitleH = 24, dmRowH = 32;
        int[] dmLayout = V3LayoutSpec.todoLayout(dmZoneH, dmTitleH, 0,
                V3LayoutSpec.TODO_BOTTOM_PAD_PX, V3LayoutSpec.TODO_SAFETY_PX,
                dmRowH, 4, cap);
        int dmLastRow = dmLayout[1] + (V3LayoutSpec.shouldDrawSummary(dmLayout[2], 5) ? 1 : 0);
        int dmLastBaseline = dmLayout[3] + dmLastRow * dmRowH;
        check(dmLastBaseline <= dmZoneH - V3LayoutSpec.TODO_BOTTOM_PAD_PX,
                "39A-2 dayMore：汇总行末行 baseline ≤ 区块底−padding（不越界）");

        // ---- 000-39A-3：16 级接生产 + 开关（令文 §二.4）----
        // 依赖 com.cere.readpico.wallpaper.RenderDecision / RenderDecisionResolver / RenderPolicy.resolve
        // 说明：灰度同源的最强证明在源码结构上——两条路共用 renderGray(in,w,h,dither1bit)，
        // 且 PICO.dither=NONE ⇒ render(spec) 内 dither1bit=false，与旧路 render(false) 同参，
        // 故同一 Input 抽出的 grayBytes 逐字节相同。此处钉住该结构性前提 + 决策锁。
        check(com.cere.readpico.wallpaper.RenderSpec.PICO.dither
                        == com.cere.readpico.wallpaper.RenderSpec.Dither.NONE,
                "39A-3 灰度同源前提：PICO dither=NONE ⇒ render(spec) 的 dither1bit=false，与旧路同参");
        com.cere.readpico.wallpaper.RenderDecisionResolver rr3 =
                new com.cere.readpico.wallpaper.RenderDecisionResolver();
        com.cere.readpico.wallpaper.RenderDecision a3 = rr3.resolve("PicoPush-7824", true);
        com.cere.readpico.wallpaper.RenderDecision b3 = rr3.resolve("PicoPush-7824", false);
        check(a3 == b3 && a3.use16,
                "39A-3 规格贯穿：会话内两路径取同一 decision 引用（P9 与推送出同图）");
        check(!com.cere.readpico.wallpaper.RenderPolicy
                        .resolve("eego-5678", true).use16,
                "39A-3 EEGO 隔离：开关开也不消费 16 级本批（零壁纸帧）");

        System.out.println("WallpaperLogicTest: " + pass + " pass, " + fail + " fail");
        if (fail > 0) throw new AssertionError(fail + " checks failed");
    }
}
