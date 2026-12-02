/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-44 批 —— 无障碍可用性的单一真源（纯逻辑，零 Android 依赖）。
 *
 * 背景（ver 48 的真实缺陷）：无障碍存在三处状态且互不同步——
 *   ① 面板「无障碍=已开启」每次实时读 Settings.Secure（声明态，用户是否在系统设置勾选）；
 *   ② 分发器只在构造时把声明态拷成 a11yCapable 快照，运行中从不刷新；
 *   ③ 真正能执行的是 RemoteGestureServiceHolder（运行态，服务是否已被系统绑定）。
 * 用户中途开启服务后，面板显示「已开启」而分发仍持旧快照 → 「显示已开启、按钮没反应」。
 *
 * 本类把可用性收敛为唯一真源：无障碍服务绑定与否（holder 非空）即运行态，
 * 由 RemoteGestureService 在 onServiceConnected / onUnbind / onDestroy 时写入。
 * 声明态（Settings.Secure）**只用于引导文案**，绝不参与能力显示或分派。
 *
 * 零 Android 依赖：宿主可直测；Android 壳只负责把 holder 状态同步进来。
 *
 * English: single source of truth for accessibility availability (pure logic).
 * The runtime truth is "is the AccessibilityService bound" (holder non-null);
 * the declared state (Settings.Secure) is used only for guidance text, never
 * for capability display or dispatch gating.
 */
package com.cere.readpico.wallpaper;

public final class RemoteCapability {

    /** LOGONLY 原因枚举（READY 表示可用）。日志只打这些名字，不再拼自然语言。 */
    public enum Reason { READY, DISABLED, NO_ACC_SERVICE, CAP_MISSING }

    /** 运行态唯一真源：无障碍服务是否已绑定（holder 非空）。 */
    private static volatile boolean a11yReady;

    private RemoteCapability() { }

    /** 由 Android 壳（holder/service 生命周期）写入；解绑/销毁必须置 false。 */
    public static void setA11yReady(boolean v) { a11yReady = v; }

    public static boolean isA11yReady() { return a11yReady; }

    /** 解绑/销毁归零：防「僵尸非空」——holder 清空与真源归零同一拍完成。 */
    public static void resetA11y() { a11yReady = false; }

    /**
     * 正式入口检查函数（000-44 第 5 项）：进入全屏遥控界面前调用。
     * 只有 holder 非空（运行态真就绪）才返回 true；声明态不参与。
     * 本批只提供函数与断言，**不接入任何界面**（正式界面固件侧未立项）。
     * 调用时机建议：进入全屏遥控界面前判一次，不可用则展示引导，而不是进入一个按不动的界面。
     */
    public static boolean canControlDevice() { return a11yReady; }

    /**
     * 分派/检查的原因判定：总开关优先，其次按通道各自能力。
     * 手势通道只看运行态（holder）；媒体通道看 AudioManager 能力。
     */
    public static Reason reason(boolean enabled, boolean mediaCapable, boolean gestureEvent) {
        if (!enabled) return Reason.DISABLED;
        if (gestureEvent) return a11yReady ? Reason.READY : Reason.NO_ACC_SERVICE;
        return mediaCapable ? Reason.READY : Reason.CAP_MISSING;
    }

    /**
     * 能力位显示：只由运行态（holderReady）决定，声明态 declared 不参与。
     * 保留 declared 入参是为了让 28b/28j 能显式证明「声明态变化不影响显示」。
     */
    public static String capabilityLabel(boolean declared, boolean holderReady) {
        return holderReady ? "就绪" : "未就绪";
    }

    /**
     * 引导文案：唯一使用声明态的地方，区分「没勾选」与「勾选了但被系统限制未绑上」。
     */
    public static String guide(boolean declared, boolean holderReady) {
        if (holderReady) return "就绪";
        return declared
                ? "服务被系统限制，请在应用信息→允许受限设置后重启本 App"
                : "请在系统设置→无障碍中开启本服务";
    }
}
