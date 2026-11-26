/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：32批「诊断令-数据注入链」D1~D4 的日志格式化（零 android / 零 org.json 依赖，可宿主测）。
 *
 *   D1 渲染入口 data 关键字段是否存在：date / city / temp / todos 各 T/F；
 *   D2 天气请求前后：URL 脱敏 + 状态码 + 响应长度 + 解析字段数；
 *   D3 定位回调：坐标有无 + 来源(provider/缓存) + 精度半径 + 反编码城市名；
 *   D4 调用顺序时间戳：enter / collect / render / encoded 相对毫秒。
 *
 * 隐私红线：坐标原文与 API key 一律不进日志。maskUrl() 剥掉整个 query（key 与
 * location 都在 query），只留 host+path + "?***"；loc() 只打坐标有无，不打经纬度。
 * 本类只做字符串/布尔格式化，不碰任何数据聚合与降级逻辑。
 */
package com.cere.readpico.wallpaper;

public final class WallpaperDiag {

    private WallpaperDiag() {}

    /**
     * 39A-5 第3项：D1 cap 行的 depth 字段格式化。
     * 未收到 depth（-1）打短横 "-"，与既有 D1 wx=- / city=- 风格一致；
     *  legitimate 读数（含 0、1、4、8、16）一律打十进制数字。绝不把「未声明」打成 0。
     */
    public static String depthText(int depth) {
        return depth < 0 ? "-" : Integer.toString(depth);
    }

    /**
     * 39A-5 第3项：D1 cap 整行统一组装，供 MainActivity 直接调用。
     * 形如：D1 cap=0x3d dev=PicoPush-7824 depth=16 / D1 cap=0x1f dev=EEGO-XXXX depth=-
     * @param bits  能力位图；<0 打 unknown
     * @param dev   设备名；null/空打 unknown
     * @param depth 设备上报灰阶级数；-1 打 "-"
     */
    public static String capLine(long bits, String dev, int depth) {
        return "D1 cap=" + (bits < 0 ? "unknown" : "0x" + Long.toHexString(bits))
                + " dev=" + (dev == null || dev.isEmpty() ? "unknown" : dev)
                + " depth=" + depthText(depth);
    }

    /**
     * 39A-5 第2项：从 0x18 CAPS 帧解析 depth，单一口径。
     * 只有恰好 10B 且 op=0x18 才带扩展区（frame[9]=灰阶）；5B 旧帧/EEGO 无 depth → -1（未声明）。
     * MainActivity 的 D1 cap 行与 WallpaperPush.onCaps 共用本法，确保「未声明」在三处都是 -1。
     */
    public static int depthFromCaps(byte[] frame) {
        if (frame == null || frame.length < 10 || (frame[0] & 0xFF) != 0x18) return -1;
        return frame[9] & 0xFF;
    }

    /**
     * 39A-5 第1项：抖动判据单一实现——只有真 1bit 屏（depth==1）才做抖动补偿。
     * 改动前是 depth<=1，把「未声明」(-1/0) 误并入抖动；改 ==1 后，未声明与新 depth 值
     * 一律不抖动。等价令文 `push.getDevDepth() == 1`，下沉为纯函数供宿主 truth table 直测。
     */
    public static boolean dither1bit(int depth) {
        return depth == 1;
    }

    /**
     * D1：渲染入口 data 关键字段是否存在。hasTemp 指 weather 是否非空。
     * .24：补明日两字段——todos_tomorrow=N（明日待办条数）、
     * label=明日 M-D 周X（顺延标题日期标签），让「真无日程」与「顺延失效」在日志可区分。
     */
    public static String fields(boolean hasDate, boolean hasCity, boolean hasTemp, int todoCount,
                                int tomorrowCount, String tomorrowLabel) {
        return "D1 date=" + yn(hasDate) + " city=" + yn(hasCity)
                + " temp=" + yn(hasTemp) + " todos=" + todoCount
                + " todos_tomorrow=" + tomorrowCount
                + " label=" + (tomorrowLabel == null || tomorrowLabel.isEmpty()
                        ? "-" : "明日 " + tomorrowLabel);
    }

    /** 旧 4 参委托兼容（明日字段填 0 / -）。 */
    public static String fields(boolean hasDate, boolean hasCity, boolean hasTemp, int todoCount) {
        return fields(hasDate, hasCity, hasTemp, todoCount, 0, "");
    }

    /**
     * .25 诊断：READ_CALENDAR 实际授权状态。
     * 形如 "D1 perm=calendar:granted" / "D1 perm=calendar:denied"。
     */
    public static String perm(boolean granted) {
        return "D1 perm=calendar:" + (granted ? "granted" : "denied");
    }

    /**
     * .25 诊断：日历账户数与今日窗口 Provider 行数。
     * accounts<0 或 rows<0 表示查询失败/短路（打印原值，由 short 行解释）。
     */
    public static String cal(int accounts, int rows) {
        return "D1 cal=accounts=" + accounts + " events=" + rows;
    }

    /**
     * .25 诊断：今日查询窗口的绝对毫秒区间（验证跨日边界）。
     * 形如 "D1 win=1763904000000-1763990400000"。
     */
    public static String win(long beginMs, long endMs) {
        return "D1 win=" + beginMs + "-" + endMs;
    }

    /** .25 诊断：短路原因枚举（perm_denied / no_account / provider_ex / ...）。 */
    public static String shortReason(String reason) {
        return "D1 short=" + (reason == null || reason.isEmpty() ? "unknown" : reason);
    }

    /**
     * .26 诊断：权限申请结果。shown=弹窗已出；denied_forever=永久拒绝需跳系统设置。
     * 形如 "D1 permReq=shown" / "D1 permReq=denied_forever"。
     */
    public static String permReq(String state) {
        return "D1 permReq=" + (state == null || state.isEmpty() ? "unknown" : state);
    }

    /**
     * D2 请求前：URL 脱敏。剥掉 query（key/location 都在其中），只留 host+path。
     * 入参可为完整 URL；输出形如 "geoapi.qweather.com/v2/city/lookup?***"。
     */
    public static String req(String url) {
        return "D2 REQ " + maskUrl(url);
    }

    /**
     * D2 响应后：脱敏路径 + HTTP 状态码 + 响应字节数 + 解析出的字段数（-1=未解析/失败）。
     */
    public static String resp(String url, int code, int bodyLen, int fields) {
        return "D2 RESP " + maskPath(url) + " code=" + code
                + " len=" + bodyLen + " fields=" + fields;
    }

    /**
     * D2 RES：壁纸出图分辨率自报（.22 加，.28 补 depth）。
     * repW×repH=设备 0x18 上报的原始值，outW×outH=归一化后实际出图值，
     * transposed 标注上报是否为横屏（宽>高），让宽高转置在日志里一眼可见。
     * depth=设备 0x18 上报灰阶级数（P9 固定 16 灰阶直出，传 16）。
     *
     * .28 为什么必须带 depth：P9（dither=false，16 灰阶）与推送按设备 depth 决定
     * 是否抖动。depth>=4 两路径 dither 同为 false → pngSha8 必须严格相等；
     * depth=1 推送走 1-bit 抖动 → 字节不同但字形一致。没有 depth 这个数，
     * 两 sha8 对拍就没有判据，故与 report/out/transposed 同行打出。
     */
    public static String res(int repW, int repH, int outW, int outH, int depth) {
        return "D2 RES report=" + repW + "×" + repH
                + " out=" + outW + "×" + outH
                + " transposed=" + yn(repW > repH)
                + " depth=" + depth;
    }

    /** 旧 4 参委托兼容（depth 未知，填 -1）。新代码一律走 5 参版。 */
    public static String res(int repW, int repH, int outW, int outH) {
        return res(repW, repH, outW, outH, -1);
    }

    /**
     * .28 诊断：图标字段实值（天气文字|图标码），code 与 text 并排打出，
     * 图标映射错时一眼可辨（如 text=晴 却回退成云的档位错位）。
     * 形如 "D1 wx=晴|100"。
     */
    public static String wx(String text, String icon) {
        return "D1 wx=" + (text == null || text.isEmpty() ? "-" : text)
                + "|" + (icon == null || icon.isEmpty() ? "-" : icon);
    }

    /**
     * .28 诊断：逐时降水概率字段三态观测（一行分开三种「全 0」）。
     *   nonnull = pop 字段存在的点数；max = 最大值；first = 首点值。
     *   三种全 0 判读：
     *     nonnull=0                  → 字段不存在（凭据未授权/未生效）
     *     nonnull>0 且 max=0         → 字段存在但全 0（今日确实无降水）
     *     max<0（解析失败标记）       → 字段名不匹配
     * 本方法只做格式化，采样的三态口径由 WallpaperData.parseHourly 给出。
     */
    public static String pop(int nonnull, int max, int first) {
        return "D2 pop=nonnull=" + nonnull + " max=" + max + " first=" + first;
    }

    /**
     * .29 诊断：平滑前的 12 个原始温度序列（逗号分隔），判责唯一依据——
     * 若原值里有相邻同值，平台是数据事实、平滑只能缓和；若无同值而平台仍在，查插值实现。
     * 形如 "D2 hourly=14,13,12,11,10,10,11,13,15,16,16,15"。无数据时打 "-"。
     */
    public static String hourly(int[] temps) {
        String s = "D2 hourly=";
        if (temps == null || temps.length == 0) return s + "-";
        StringBuilder sb = new StringBuilder(s);
        for (int i = 0; i < temps.length; i++) {
            if (i > 0) sb.append(',');
            sb.append(temps[i]);
        }
        return sb.toString();
    }

    /**
     * .29 诊断：逐条按 JSON has("pop") 真检测字段存在性（区别于 optInt 兜底恒等 12 的陷阱）。
     *   popHas=12 且 max=0 → 晴天无降水，隐藏降水块正确；
     *   popHas=0            → 字段名不匹配或凭据未覆盖（缺陷）；
     *   0<popHas<12         → 部分缺失，记录异常。
     * 形如 "D2 popHas=12/12"。
     */
    public static String popHas(int has, int total) {
        return "D2 popHas=" + has + "/" + total;
    }

    /**
     * .30 诊断：降水量（毫米）口径，与 pop 并列。用 has("precip") 真检测，不用 optInt 兜底。
     * 晴天应 nonnull=12 max=0；降雨时与 pop 同步非零。
     * 形如 "D2 precip=nonnull=12 max=0"。
     */
    public static String precip(int nonnull, String max) {
        return "D2 precip=nonnull=" + nonnull + " max=" + max;
    }

    /**
     * .30 诊断：precip 键存在性（逐条 has("precip")），与 popHas 同口径。
     * 形如 "D2 precipHas=12/12"。
     */
    public static String precipHas(int has, int total) {
        return "D2 precipHas=" + has + "/" + total;
    }

    /**
     * D3：定位回调。hasCoord=是否有坐标；source 为 provider 或 "cache"/"none"；
     * accuracyM 为精度半径（米，<0 表示未知）；city 为反编码城市名（可空）。
     * 不打经纬度原文——红线要求坐标原文不进日志。
     */
    public static String loc(boolean hasCoord, String source, int accuracyM, String city) {
        return "D3 loc=" + yn(hasCoord)
                + " src=" + (source == null || source.isEmpty() ? "none" : source)
                + " acc=" + (accuracyM < 0 ? "?" : accuracyM + "m")
                + " city=" + (city == null || city.isEmpty() ? "-" : city);
    }

    /**
     * D4：调用顺序时间戳（相对 enter 的毫秒偏移）。单位 ms，负值钳 0。
     */
    public static String order(long tEnter, long tCollect, long tRender, long tEncoded) {
        return "D4 enter=0 collect=+" + off(tCollect, tEnter)
                + "ms render=+" + off(tRender, tEnter)
                + "ms encoded=+" + off(tEncoded, tEnter) + "ms";
    }

    /* ------------------------------ 纯工具 ------------------------------ */

    private static String yn(boolean b) { return b ? "T" : "F"; }

    private static long off(long t, long base) {
        long d = t - base;
        return d < 0 ? 0 : d;
    }

    /** 只留 host+path，query 用 *** 代替；无 scheme 时原样去 query。 */
    public static String maskUrl(String url) {
        if (url == null || url.isEmpty()) return "";
        String s = url;
        int scheme = s.indexOf("://");
        if (scheme >= 0) s = s.substring(scheme + 3);
        int q = s.indexOf('?');
        String head = q >= 0 ? s.substring(0, q) : s;
        return head + (q >= 0 ? "?***" : "");
    }

    /** 只留 path（去掉 host 与 query），用于 D2 RESP 简洁标识端点。 */
    public static String maskPath(String url) {
        if (url == null || url.isEmpty()) return "";
        String s = url;
        int scheme = s.indexOf("://");
        if (scheme >= 0) s = s.substring(scheme + 3);
        int slash = s.indexOf('/');
        String path = slash >= 0 ? s.substring(slash) : "/";
        int q = path.indexOf('?');
        return q >= 0 ? path.substring(0, q) : path;
    }
}
