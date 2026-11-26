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
     * 000-39A-3 §一.1：唯一规格解析点——返回一次出图流程的 RenderDecision。
     *
     * 只在此处把「设备名 + 16级开关」折算成决策；P9 与推送在会话内共用同一 decision 引用
     * （经 RenderDecisionResolver 锁定），杜绝两路各自读开关造成的时间差。
     *
     *   pico + 开关开 → LEVELS16（PICO spec / render(spec)）
     *   pico + 开关关 → LEGACY（render(boolean,false)，4 值，与 ver35 逐字节相同）
     *   eego          → 仍返回 EEGO 规格，但 use16=false：本批不消费、走旧路（零壁纸帧）
     *   未知/null/空  → DEFAULT 规格，use16=false，日志 source=default（仅测试可见，生产走旧路）
     *
     * 开关缺省 false：SharedPreferences.getBoolean(KEY, false) 由调用方读，本方法不碰存储。
     */
    public static RenderDecision resolve(String deviceName, boolean spec16Enabled) {
        DeviceKind.Kind k = DeviceKind.fromName(deviceName);
        if (k == DeviceKind.Kind.PICO) {
            return spec16Enabled
                    ? new RenderDecision(RenderSpec.PICO, RenderDecision.Source.LEVELS16, true, deviceName)
                    : new RenderDecision(null, RenderDecision.Source.LEGACY, false, deviceName);
        }
        if (k == DeviceKind.Kind.EEGO) {
            // 令文 §二.2：resolve 对 eego 仍返回 EEGO 规格，但生产链本批不消费。
            return new RenderDecision(RenderSpec.EEGO, RenderDecision.Source.LEGACY, false, deviceName);
        }
        return new RenderDecision(RenderSpec.DEFAULT, RenderDecision.Source.DEFAULT, false, deviceName);
    }

    /**
     * 000-39A-3 §九 回改第1项：出图设备名选择（纯逻辑，零 Android 依赖，宿主可断言）。
     *
     * 有活跃会话（activeName 非空）→ 用实时设备名；会话尚未建立（如 P9 离线预览）→ 用持久化的
     * last_device，让预览代表"上次那台设备"的规格（方案 B）。这样 P9 不再落 DEFAULT 规格，
     * 与推送出图同值表/同抖动，§六第4步对拍才成立。
     *
     * 关键约束：本函数只供规格解析（RenderPolicy.resolve）使用。持久化的 last_device
     * 绝不参与 supportWallpaperPush 的 gate 判断——gate 只用实时 onCaps 参数 + bridge.ready()。
     */
    public static String chooseDeviceName(String activeName, String lastDevice) {
        if (activeName != null && !activeName.isEmpty()) return activeName;
        return lastDevice == null ? "" : lastDevice;
    }

    /** 该决策是否走 16 级 render(spec) 入口（供出图分支与断言单一判据）。 */
    public static boolean useSpecPath(RenderDecision d) {
        return d != null && d.use16 && d.spec != null;
    }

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
