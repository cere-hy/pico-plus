package com.cere.readpico.wallpaper;

/**
 * 000-39A-3：一次出图的规格决策（纯逻辑值类，零 Android 依赖，宿主可断言）。
 *
 * 本批只做一件事——把已实现但生产未启用的 16 级能力接进来并加开关。决策三态：
 *   LEVELS16 (source=16lvl)  pico + 开关开 → 走 render(in,w,h,RenderSpec.PICO)，16 级 GRAY8/NONE；
 *   LEGACY   (source=legacy) pico + 开关关 → 走 render(in,w,h,false) 旧路，4 值 00/40/80/FF，与 ver35 逐字节相同；
 *   DEFAULT  (source=default) 未知/null/空/xxx- → DEFAULT 规格仅测试可见，生产走旧路（本批不消费）。
 *
 * EEGO 本批不接：resolve() 对 eego- 仍返回 EEGO 规格（供 39B 联调断言），但 use16=false，
 * 生产链不消费、保持现状（零壁纸帧改动）。
 *
 * 关键约束（令文 §一.1）：规格在一次出图流程内解析一次，作为参数贯穿 P9 与推送两条路径；
 * 禁止两处各自 getBoolean。读开关只在 WallpaperCoordinator.decision() 一处，本类不碰 SharedPreferences。
 */
public final class RenderDecision {

    /** 日志 source 三态：16lvl / legacy / default。 */
    public enum Source { LEVELS16, LEGACY, DEFAULT }

    /** 走 render(spec) 入口时的规格；非 16 级决策为 null（走 render(boolean) 旧路）。 */
    public final RenderSpec spec;
    /** 日志 source 三态。 */
    public final Source source;
    /** true=走 render(in,w,h,spec) 16 级入口；false=走 render(in,w,h,legacyDither) 旧路。 */
    public final boolean use16;
    /** 解析时的设备名（留痕用）。 */
    public final String deviceName;

    public RenderDecision(RenderSpec spec, Source source, boolean use16, String deviceName) {
        this.spec = spec;
        this.source = source;
        this.use16 = use16;
        this.deviceName = deviceName == null ? "" : deviceName;
    }

    /**
     * 出图日志行（令文 §二.3 固定格式）：
     * WALLPAPER|spec|levels=<16|4>|dither=<NONE|ORDERED>|colorType=<GRAY8|PALETTE>|source=<16lvl|legacy|default>|bytes=<N>
     * bytes 传最终 PNG 长度，便于真机直接比对体积。
     */
    public String logLine(int bytes) {
        String levels, dither, colorType, code;
        switch (source) {
            case LEVELS16:
                levels = "16"; dither = "NONE"; colorType = "GRAY8"; code = "16lvl";
                break;
            case LEGACY:
                levels = "4"; dither = "NONE"; colorType = "GRAY8"; code = "legacy";
                break;
            case DEFAULT:
            default:
                // DEFAULT 规格定义是 GRAY8/4/ORDERED；本批生产不消费，日志样例用于 source=default 断言。
                levels = "4"; dither = "ORDERED"; colorType = "GRAY8"; code = "default";
                break;
        }
        return "WALLPAPER|spec|levels=" + levels
                + "|dither=" + dither
                + "|colorType=" + colorType
                + "|source=" + code
                + "|bytes=" + bytes;
    }
}
