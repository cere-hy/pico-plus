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

    /* ---- 000-39B-2：规格分派接入尺寸维度（纯函数，零 Android 依赖，宿主可断言）----
     * 令 §二.5 分派表（沿用 39A-3「单点解析、渲染点不各自猜」原则）：
     *   eego-   → 768×552 横版（规格 EEGO: PALETTE / 4 级 00-55-AA-FF / ORDERED）
     *   pico-   → 684×1216 竖版（规格 GRAY8 / legacy 16 级不启用）
     *   未知     → 684×1216 竖版（规格 DEFAULT）
     *
     * 关键：本函数只解析「设备→尺寸」，与既有 resolve()/forDevice() 完全正交——
     * 不改任何既有分派规则（红线）；生产链 EEGO 本批仍零壁纸帧、不消费，
     * 尺寸解析供出图预览/宿主断言使用，绝不改 supportWallpaperPush 的 gate。
     */
    public static int[] resolveExtent(String deviceName) {
        DeviceKind.Kind k = DeviceKind.fromName(deviceName);
        if (k == DeviceKind.Kind.EEGO) {
            return new int[]{V3LayoutSpec.LAND_W, V3LayoutSpec.LAND_H};
        }
        // pico 与未知都走竖版 684×1216（pico=legacy 16级不启用，未知=DEFAULT，规格由 resolve 决定）。
        return new int[]{684, 1216};
    }

    /**
     * 设备 + 尺寸联合解析：返回 {w,h,landscape}，供「三设备各走对应尺寸」一次断言。
     * 设备名决定尺寸，尺寸再经 V3LayoutSpec.forSize 得横/竖标志；两处同一口径，杜绝各自猜。
     */
    public static int[] resolveWithExtent(String deviceName) {
        int[] ext = resolveExtent(deviceName);
        return V3LayoutSpec.forSize(ext[0], ext[1]);
    }

    /* ==================== 000-39A-7：P9 离线预览 + 推送共用尺寸分派 ====================
     * 三层口径（纯函数，零 Android 依赖，宿主可断言；eego- 判据只此一处，绘制层不判设备名）：
     *   1) 设备上报 (repW,repH) 均 >0        → portraitExtent 竖屏归一化（pico 有上报，行为零变化）；
     *   2) 上报缺失(0,0)且设备名 eego- 前缀  → resolveExtent = 768×552 横版；
     *   3) 其余（无上报 / pico / 未知）      → 684×1216 回退（与 ver47 逐字节相同）。
     * 背景：EEGO 的 5B CAPS 无宽高字段（devWidth/devHeight=0），旧代码 portraitExtent(0,0)=684×1216，
     * 故 EEGO 推图一直是竖版；39B 的横版版面从未在推送链生效。本函数让 EEGO 走横版，pico 路径不变。
     */
    public static int[] resolveExtentFor(String deviceName, int repW, int repH) {
        if (repW > 0 && repH > 0) return V3LayoutSpec.portraitExtent(repW, repH);
        if (DeviceKind.fromName(deviceName) == DeviceKind.Kind.EEGO) return resolveExtent(deviceName);
        return new int[]{684, 1216};
    }

    /**
     * 000-39A-7：横版出图规格。仅当尺寸命中 768×552（isLandscapeSize）走 PALETTE EEGO，
     * 其余返回 null 表示"走既有 decision() 旧路"——这是 27a/27d 逐字节不变的关键：
     * 绝不把回退分支改成 render(spec=DEFAULT)（那会是 00/55/AA/FF，破坏 ver47 的 4 档直出）。
     */
    public static RenderSpec renderSpecFor(int width, int height) {
        return V3LayoutSpec.isLandscapeSize(width, height) ? RenderSpec.EEGO : null;
    }

    /**
     * 000-39A-7：P9 出图设备名（当前连接优先，无连接用持久化 last_device）。
     * 纯函数封装 chooseDeviceName，供 MainActivity 与宿主断言同一口径。
     */
    public static String activeDeviceName(String connected, String persisted) {
        return chooseDeviceName(connected, persisted);
    }
}
