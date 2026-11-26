package com.cere.readpico.wallpaper;

/**
 * 32批：设备归属分流判据（纯逻辑，不依赖 android.jar，可宿主单测）。
 *
 * 三条红线之一：eego A4 旧固件功能 100% 不破坏。判据层级——
 * 名字挡在最前，能力位做二次确认。名字只用于分流归属与 UI 标识，
 * 禁止任何「按名字猜测能力」的代码。
 *
 * 分流表：
 *   PicoPush-XXXX → PICO（老功能全开；壁纸由 0x18 能力位二次确认，帧长10）
 *   eego-XXXX     → EEGO（老功能全开；000-39A 起壁纸路径开，须 bit5 + 帧长>=5，
 *                          只读前5字节忽略其余；走 PALETTE/4级 spec + STATUS ACK；未报能力前一帧不发）
 *   其它/未识别    → UNKNOWN（只走老功能，绝不发壁纸帧）
 *
 * 000-39A 注：按名字前缀分派 RenderSpec 是临时判据；长期应由 CAPS 能力位
 * （如 bit6 = 4 级 palette 支持）声明，避免名字约定失效。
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
     * 壁纸推送总闸（000-39A 修订）：
     *   PICO 名字 + bit5 + 0x18 帧长==10 → 放行（既有口径，零改动）；
     *   EEGO 名字 + bit5 + 0x18 帧长>=5 → 放行（39A-2 起：只读前5字节，其余忽略）；
     *   UNKNOWN → false；帧长不符（pico 非10 / eego<5）或 bit5 未报 → false。
     *
     * 关键：0x18 CAPS 口径 pico=10B、EEGO=5B 起（op + u32 LE）。判据只拒「太短」不拒
     * 「太长」——eego length>=5，与 capsBits 的 length<5 才拒一致；pico 仍严格 ==10，
     * 不得写成统一 length>=10——那会把 EEGO 的 5B 帧误拒。
     *
     * @param name      广播名
     * @param capsLen   0x18 帧实际字节数；未收到传 -1
     * @param capsBits  0x18 位图 u32；未收到传 0
     * @return 是否允许进入壁纸代码路径
     */
    public static boolean supportWallpaperPush(String name, int capsLen, long capsBits) {
        final long WALLPAPER_BIT = 1L << 5;
        if ((capsBits & WALLPAPER_BIT) == 0) return false;
        Kind k = fromName(name);
        if (k == Kind.PICO) return capsLen == 10;
        // 000-39A-2 第3项：判据只拒「太短」，不拒「太长」——统一 length>=5，
        // 只读前 5 字节（op+u32 LE），其余忽略。EEGO 扩到 6B/10B 不再被误判为不支持。
        // 与 PushProto.capsBits 的 length<5 才拒口径一致；pico 的 length==10 分支不动。
        if (k == Kind.EEGO) return capsLen >= 5;
        return false;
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
