/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：.31 协议分派基础结构（000-40A 二）。
 * 按设备能力位选择「END 后 ACK 等待策略」。零 Android 依赖的纯策略，
 * 便于宿主单测直接加载（WallpaperPush 本身依赖 org.json，宿主机不可直接引）。
 *
 * 本件只落结构与判据：STATUS_FRAME 分支为声明式占位、未实装；
 * 所有能力位输入当前都分派到 PICO_0x1E，行为与 .30 完全一致。
 * EEGO 分支随 000-39 落地。
 */
package com.cere.readpico.wallpaper;

public final class WallpaperProtoPolicy {

    private WallpaperProtoPolicy() {}

    /** 发送侧 ACK 等待策略。 */
    public enum AckKind {
        /** pico 型：END 后等 STATUS 0x1E + session_id 对账（现行，已实装）。 */
        PICO_0x1E,
        /** STATUS 型：END 后等通用 STATUS 帧（EEGO）。声明式占位，000-39 实装。 */
        STATUS_FRAME
    }

    /**
     * 按能力位分派 ACK 类型。默认 pico；STATUS_FRAME 预留给 000-39。
     * 本件不实装 STATUS 分支，故恒返回 PICO_0x1E（EEGO 尚未接入、零壁纸帧）。
     */
    public static AckKind ackKindForCaps(long capsBits, int capsLen) {
        // TODO(000-39): 能力位声明 STATUS 型时返回 STATUS_FRAME 并实装等待/对账逻辑。
        return AckKind.PICO_0x1E;
    }
}
