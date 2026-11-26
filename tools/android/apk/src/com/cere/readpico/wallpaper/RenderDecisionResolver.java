package com.cere.readpico.wallpaper;

/**
 * 000-39A-3：一次出图流程内"规格只解析一次"的载体（纯逻辑，零 Android 依赖，宿主可断言）。
 *
 * 设计目的（令文 §一.1 规格解析点必须唯一）：
 *   P9 与推送是两条出图路径，但必须产出同一张 PNG——这是 .30 以来所有对拍的判据。
 *   若开关在两条路径上各读一次，中途状态切换会造成「P9 读 4 值、推送读 16 级」的时间差，
 *   两图哈希不等、被误判为渲染回归。
 *
 *   做法：会话入口处解析一次并 resolve() 锁定；会话内的 P9 与推送渲染共用同一个 decision
 *   引用。开关状态在会话中途改变（理论上不会，但要防）时，两条路径仍取同一 spec。
 *   会话结束 clear()，下一次出图重新解析——满足回退判据（开关从开到关，下一次出图立即回 4 值）。
 *
 * 本类不读 SharedPreferences：唯一的 getBoolean 在 WallpaperCoordinator.decision()。
 * 这里只承担"解析结果 + 会话内单次锁定"，不额外加缓存层。
 */
public final class RenderDecisionResolver {

    private RenderDecision resolved;   // 会话内锁定的决策；null=尚未解析

    /** 会话开始：解析一次并锁定。同一会话内再次调用返回同一引用（不改）。 */
    public RenderDecision resolve(String deviceName, boolean spec16Enabled) {
        if (resolved == null) {
            resolved = RenderPolicy.resolve(deviceName, spec16Enabled);
        }
        return resolved;
    }

    /** 会话内取已锁定的决策；若尚未解析返回 null（调用方须先 resolve）。 */
    public RenderDecision peek() { return resolved; }

    /** 会话结束：清空，下次会话重新解析。 */
    public void clear() { resolved = null; }

    /** 是否已在本会话解析过（供断言/日志）。 */
    public boolean isResolved() { return resolved != null; }
}
