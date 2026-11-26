package com.cere.readpico.wallpaper;

/**
 * 000-39A §二.3：设备 → RenderSpec 分派（纯逻辑，零 Android 依赖，宿主可断言）。
 *
 * 临时判据：按设备名前缀 eego- 分派。源码与回执均须写明——
 *   长期应由 CAPS 能力位（如 bit6 = 4 级 palette 支持）声明，避免名字约定失效。
 *
 * 分派表：
 *   eego-XXXX   → EEGO spec（PALETTE / 4级 00-55-AA-FF / ORDERED）
 *   PicoPush-   → PICO spec（GRAY8 / 16级 / NONE）—— 注意这是 39A 的新口径，
 *                 旧 render(boolean) 的 4 档直出是 .30~.31a 行为，另走兼容入口。
 *   其它/未知   → 返回 null（未识别不抛错，调用方按既有逻辑处理，绝不发壁纸帧）。
 */
public final class RenderPolicy {

    private RenderPolicy() {}

    /**
     * 按设备名选规格（000-39A-2 第2项：未识别不再返回 null，改走保守默认）。
     *   eego- → EEGO（PALETTE / 4 / ORDERED）
     *   pico- → PICO（GRAY8 / 16 / NONE）
     *   其它/空/null → DEFAULT（GRAY8 / 4 / ORDERED，日志 spec=default）
     * 理由：16 级是「设备声明了才给」的能力，不是默认待遇；给未知 4 级屏发
     * 16 档图等于让固件二次量化，破「APK 保证最终值域、固件不二次量化」契约。
     */
    public static RenderSpec forDevice(String deviceName) {
        DeviceKind.Kind k = DeviceKind.fromName(deviceName);
        if (k == DeviceKind.Kind.EEGO) return RenderSpec.EEGO;
        if (k == DeviceKind.Kind.PICO) return RenderSpec.PICO;
        return RenderSpec.DEFAULT;
    }

    /** 该设备名是否走了保守默认分支（供日志判定 spec=default）。 */
    public static boolean isDefaultDevice(String deviceName) {
        return DeviceKind.fromName(deviceName) == DeviceKind.Kind.UNKNOWN;
    }

    /** 规格日志串；默认分支打 spec=default|device=<实际设备名>，供出件留痕。 */
    public static String specLogForDevice(String deviceName) {
        RenderSpec spec = forDevice(deviceName);
        if (isDefaultDevice(deviceName)) {
            return "WALLPAPER|spec=default|device=" + (deviceName == null ? "" : deviceName)
                    + "|colorType=" + spec.colorType + "|levels=" + spec.levels.length
                    + "|dither=" + spec.dither;
        }
        return specLog(spec, false);
    }

    /**
     * palette 降级：EEGO 侧解码器拒收 palette（跨端协商失败）时 → GRAY8 + 4级均匀。
     * 注意这不是「APK 编不出来」的兜底——编码器在断言里验通，未通过是代码没写完。
     * 降级值绝不退回 00/40/80/FF。
     */
    public static RenderSpec degrade(RenderSpec spec) {
        if (spec == null) return null;
        if (spec.colorType == RenderSpec.ColorType.PALETTE) return RenderSpec.EEGO_GRAY8;
        return spec; // 非 palette 无可降级项
    }

    /** 规格日志串（含降级标记）。降级时打 specDegraded=palette→gray8。 */
    public static String specLog(RenderSpec spec, boolean degraded) {
        if (spec == null) return "WALLPAPER|spec|none";
        return spec.specLine() + (degraded ? "|specDegraded=palette→gray8" : "");
    }
}
