/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：32批 代码令六 B 组——和风天气 Host 配置化（零 android / 零 org.json 依赖，可宿主测）。
 *
 * 根因：host 不可配置 → 用错 devapi/geoapi 域名 → geoapi 404 → 城市/温度链全空。
 * 修法：host＋key＋传参方式三项全部用户配置，缺一即 B1 壁纸功能级降级（不全局失败）。
 *   - 传参方式二选一：query（?key=）/ header（X-QW-Api-Key），混写视为非法；
 *   - host 为纯域名（形如 xxx.re.qweatherapi.com），不带 https:// 与 query；
 *   - 业务错误应返回 HTTP 200 + 业务 code；故障分档见 httpFault()（404=路径、401/403=凭据、无响应=host/网络）。
 *
 * 32批 .22 修正（真机 26374 日志定位）：
 *   - GEO 专属 host 必须走 /geo/v2/city/lookup（旧公共域名是 /v2/city/lookup，搬域名不改路径 → 404）；
 *     now/3d 路径不变（官方确认专属 host 下仍是 /v7/weather/now、/v7/weather/3d）。
 *   - B5 判据二档化：404+len0 是「请求路径错」，不是「host 错」；host 错表现为无响应/连接异常。
 * 隐私：key 可出现在 URL（query 模式）或 header（header 模式），但日志 maskUrl() 剥 query 不打印。
 */
package com.cere.readpico.wallpaper;

public final class WeatherConfig {

    public static final String MODE_QUERY = "query";
    public static final String MODE_HEADER = "header";
    public static final String HEADER_KEY = "X-QW-Api-Key";

    /** GEO 路径常量：专属 host 必须带 /geo 前缀（旧公共域名路径）。 */
    public static final String PATH_GEO = "/geo/v2/city/lookup";

    /** host 获取指引文案（B1 配置错误提示与设置页共用）。 */
    public static final String HOST_GUIDE =
            "host 在和风天气控制台 → 项目详情页复制，形如 xxx.re.qweatherapi.com（只填域名，不带 https://）";

    private WeatherConfig() {}

    /**
     * B1：校验三项配置。返回缺失/非法的项名（用于明确提示），全部合法返回 null。
     * 校验顺序固定：host → key → 传参方式，保证提示稳定可测。
     */
    public static String validate(String host, String key, String mode) {
        if (isBlank(host)) return "host";
        String h = host.trim();
        if (h.contains("://") || h.contains("?") || h.contains("#") || h.contains("/")) return "host";
        if (isBlank(key)) return "key";
        if (isBlank(mode)) return "传参方式";
        String m = mode.trim();
        if (!MODE_QUERY.equals(m) && !MODE_HEADER.equals(m)) return "传参方式";
        return null;
    }

    /**
     * 拼接地理编码 URL（query 模式带 key；header 模式 URL 不带 key，key 由请求头给）。
     * .22 修正：专属 host 专属 GeoAPI 路径为 /geo/v2/city/lookup（官方迁移公告）。
     */
    public static String geoUrl(String host, String key, String mode, double lat, double lon) {
        String base = "https://" + host.trim() + PATH_GEO + "?location=" + lon + "," + lat;
        return withKey(base, key, mode);
    }

    /** 拼接实况天气 URL。 */
    public static String nowUrl(String host, String key, String mode, String cityId) {
        String base = "https://" + host.trim() + "/v7/weather/now?location=" + safe(cityId);
        return withKey(base, key, mode);
    }

    /** 拼接 3 日天气 URL。 */
    public static String dayUrl(String host, String key, String mode, String cityId) {
        String base = "https://" + host.trim() + "/v7/weather/3d?location=" + safe(cityId);
        return withKey(base, key, mode);
    }

    /** .27 v4：拼接 24 小时逐时天气 URL（12h 曲线数据源，专属 host 下路径不变）。 */
    public static String hourlyUrl(String host, String key, String mode, String cityId) {
        String base = "https://" + host.trim() + "/v7/weather/24h?location=" + safe(cityId);
        return withKey(base, key, mode);
    }

    /** header 模式下需附加的请求头名；query 模式返回 null（key 已在 URL）。 */
    public static String headerName(String mode) {
        return MODE_HEADER.equals(mode) ? HEADER_KEY : null;
    }

    /** header 模式下需附加的请求头值；query 模式返回 null。 */
    public static String headerValue(String key, String mode) {
        return MODE_HEADER.equals(mode) ? key : null;
    }

    /**
     * B5 故障分档文案（.22 二档化修正，替换旧「404+len0=host 错」单一判据）。
     * 真机 26374 日志证明：404 说明域名与 TLS 都通，404+len0 实为「请求路径不存在」；
     * host/网络错的表现是无响应或连接异常（code<0），凭据错是 401/403。
     *
     * @param httpCode HTTP 状态码；<0 表示无响应/连接异常
     * @param bodyLen  响应体字节数（非 2xx 无 body 时传 0）
     */
    public static String httpFault(int httpCode, int bodyLen) {
        if (httpCode < 0) return "host 或网络（无响应/连接异常，检查 qweather_host 与网络）";
        if (httpCode == 404 && bodyLen == 0)
            return "请求路径错误（检查 PATH_GEO=/geo/v2/city/lookup，专属 host 须带 /geo 前缀）";
        if (httpCode == 401 || httpCode == 403)
            return "key 无效或凭据类型不对（检查 qweather_key 与传参方式 query/header）";
        return "HTTP 异常 code=" + httpCode;
    }

    /* ------------------------------ 纯工具 ------------------------------ */

    private static String withKey(String base, String key, String mode) {
        if (MODE_HEADER.equals(mode)) return base; // key 走请求头，URL 不带
        return base + "&key=" + safe(key);
    }

    private static boolean isBlank(String s) { return s == null || s.trim().isEmpty(); }

    private static String safe(String s) { return s == null ? "" : s.trim(); }
}
