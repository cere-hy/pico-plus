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
     * 按能力位分派 ACK 类型（兼容 .31 签名）。默认 pico。
     * 000-39A 起 EEGO 走 STATUS_FRAME，但需设备名，故实际分派用 ackKindForDevice；
     * 本重载保留供 .31 既有调用点，恒 PICO_0x1E 的行为不再改变既有 pico 链路。
     */
    public static AckKind ackKindForCaps(long capsBits, int capsLen) {
        return AckKind.PICO_0x1E;
    }

    /**
     * 000-39A §二.4：按设备名 + 能力位分派 ACK 等待策略（零 Android 依赖，宿主可断言）。
     *   pico  → PICO_0x1E（等 0x1E + session_id 对账，既有链路，保留不删）
     *   eego  → STATUS_FRAME（等 ST_DONE 0x12 / ST_ERR 0x13，不依赖 session_id）
     *   未知/null → 默认 PICO_0x1E（不抛错；未识别设备本就进不了壁纸路径）
     *
     * 注：能力位 bit5 是「是否允许壁纸推送」的总闸，由 DeviceKind.supportWallpaperPush
     * 在 gate 处判定；本方法只决定「允许推送之后用哪种 ACK」，两者正交。
     */
    public static AckKind ackKindForDevice(String deviceName, long capsBits, int capsLen) {
        if (DeviceKind.fromName(deviceName) == DeviceKind.Kind.EEGO) return AckKind.STATUS_FRAME;
        return AckKind.PICO_0x1E;
    }

    /**
     * STATUS_FRAME 的等待 opcode 集：DONE(0x12)/ERR(0x13)/READY/RESUME。
     * 与 WallpaperPush 的 ST_* 常量同值；此处以纯 int 数组给出便于宿主断言。
     */
    public static int[] statusFrameWanted() {
        return new int[]{0x12, 0x13, 0x10, 0x11};
    }
}
