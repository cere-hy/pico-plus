package com.cere.readpico.wallpaper;

/**
 * 32批：设备归属分流判据（纯逻辑，不依赖 android.jar，可宿主单测）。
 *
 * 三条红线之一：eego A4 旧固件功能 100% 不破坏。判据层级——
 * 名字挡在最前，能力位做二次确认。名字只用于分流归属与 UI 标识，
 * 禁止任何「按名字猜测能力」的代码。
 *
 * 分流表：
 *   PicoPush-XXXX → PICO（老功能全开；壁纸由 0x18 能力位二次确认）
 *   eego-XXXX     → EEGO（老功能全开；壁纸路径完全不进、一帧不发）
 *   其它/未识别    → UNKNOWN（只走老功能，绝不发壁纸帧）
 */
public final class DeviceKind {
    public enum Kind { PICO, EEGO, UNKNOWN }

    public static final String PICO_PREFIX = "PicoPush-";
    public static final String EEGO_PREFIX = "eego-";

    private DeviceKind() {}

    /** 仅按名字前缀分流，不看能力。null/空 → UNKNOWN。 */
    public static Kind fromName(String name) {
        if (name == null) return Kind.UNKNOWN;
        if (name.startsWith(PICO_PREFIX)) return Kind.PICO;
        if (name.startsWith(EEGO_PREFIX)) return Kind.EEGO;
        return Kind.UNKNOWN;
    }

    /**
     * 壁纸推送总闸：只有 PICO 名字 + 0x18 位图含 WALLPAPER 位 + 帧长==10 才放行。
     * EEGO 名字 → 直接 false，不经能力位判定（防 eego 固件被改出多余能力）。
     * UNKNOWN → false。其余一切（未收到 0x18、解析异常）调用方传 false 即可。
     *
     * @param name      广播名
     * @param capsLen   0x18 帧实际字节数；未收到传 -1
     * @param capsBits  0x18 位图 u32；未收到传 0
     * @return 是否允许进入壁纸代码路径
     */
    public static boolean supportWallpaperPush(String name, int capsLen, long capsBits) {
        if (fromName(name) != Kind.PICO) return false;
        final long WALLPAPER_BIT = 1L << 5;
        return capsLen == 10 && (capsBits & WALLPAPER_BIT) != 0;
    }

    /** 解析 PicoPush-XXXX 或 eego-XXXX 的 token（后缀 4 位十六进制）；非法返回 null。 */
    public static Integer tokenFromName(String name) {
        if (name == null) return null;
        String suffix = null;
        if (name.startsWith(PICO_PREFIX)) suffix = name.substring(PICO_PREFIX.length());
        else if (name.startsWith(EEGO_PREFIX)) suffix = name.substring(EEGO_PREFIX.length());
        if (suffix == null || suffix.length() == 0) return null;
        try {
            return (int) Long.parseLong(suffix, 16) & 0xFFFF;
        } catch (NumberFormatException e) {
            return null;
        }
    }

    /** UI 归属标识，例如「PicoPush-7824（Pico）」/「eego-5678（eego A4）」。 */
    public static String displayLabel(String name) {
        Kind k = fromName(name);
        String tail = k == Kind.PICO ? "Pico" : k == Kind.EEGO ? "eego A4" : "未知设备";
        return (name == null ? "" : name) + "（" + tail + "）";
    }
}
