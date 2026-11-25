/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-43 批 `.32` 遥控件 —— 遥控事件帧定义与编解码（纯逻辑，零 Android 依赖）。
 *
 * 这是「接收侧半件」的协议基础：设备目前没有上行遥控事件的固件通道（前置 B 核查
 * 结论见回执），故本协议帧由注入式自测面板本地伪造，验接收→解析→分派通路；
 * 真实设备联调依赖后续固件件，本类不假定设备真会发。
 *
 * 设计约束（开工令 §二·1）：
 *  - 帧长固定、与既有 83B BEGIN 帧同风格（magic2 + op1 + ver1 + 载荷 + 校验/保留），
 *    便于固件侧将来对齐；定长 FRAME_LEN。
 *  - 不复用 W1（已撤出 title 槽）、不复用壁纸 BEGIN 帧：新 op = 0x1F（STATUS 空间
 *    0x10..0x1E 已全部登记，取下一个空位），与 PushProto 的既有 ST_* 常量零撞值。
 *  - 事件帧至少含：事件类型(1B) + 时间戳(u64 LE) + 参数槽(u32 LE)。
 *  - 未知帧型降级忽略：解码返回 null 或 UNKNOWN，绝不抛异常、绝不断开连接。
 *  - 截断帧不越界读：任何短于 FRAME_LEN 的输入一律返回 null；解码全程带边界检查。
 *  - 独立类、零依赖，宿主可断言。
 *
 * English: remote-control event frame codec for the .32 APK-side half-piece.
 * Pure logic, zero Android deps. Fixed-length frame in the style of the 83 B
 * BEGIN frame; new op 0x1F does not collide with existing STATUS opcodes.
 * Unknown types and truncated frames degrade to null - never throw, never drop link.
 */
package com.cere.readpico.wallpaper;

public final class RemoteEventProto {
    private RemoteEventProto() {}

    /** 独立 op：STATUS 空间 0x10..0x1E 已登记，取下一空位 0x1F。与 W1/BEGIN 无关。 */
    public static final int OP_REMOTE_EVT = 0x1F;
    /** 协议版本，写入帧内供将来兼容判定。 */
    public static final int REMOTE_VER = 1;

    /** 定长帧：magic(2) + op(1) + ver(1) + event(1) + flags(1) + ts(u64) + param(u32) + seq(u32) + reserved(2)。 */
    public static final int FRAME_LEN = 24;
    public static final int OFF_MAGIC0 = 0;
    public static final int OFF_MAGIC1 = 1;
    public static final int OFF_OP = 2;
    public static final int OFF_VER = 3;
    public static final int OFF_EVENT = 4;
    public static final int OFF_FLAGS = 5;
    public static final int OFF_TS = 6;       // u64 LE, 6..13
    public static final int OFF_PARAM = 14;   // u32 LE, 14..17
    public static final int OFF_SEQ = 18;     // u32 LE, 18..21
    public static final int OFF_RESERVED = 22; // 22..23 恒 0

    // magic：与壁纸 BEGIN 的 'P''C'(0x50 0x43) 区分开，遥控帧用 'P''R'(0x50 0x52)，
    // 避免同走 STATUS 特征时被既有解码器误认。
    public static final int MAGIC0 = 0x50; // 'P'
    public static final int MAGIC1 = 0x52; // 'R'

    /* ---- 事件类型（event 字段取值）----
     * 媒体 1..6；手势 7..9；0/>=10 为未知。编号一步一义，登记即冻结。 */
    public static final int EV_PLAY = 1;
    public static final int EV_PAUSE = 2;
    public static final int EV_PREV = 3;
    public static final int EV_NEXT = 4;
    public static final int EV_VOL_UP = 5;
    public static final int EV_VOL_DOWN = 6;
    public static final int EV_PAGE = 7;      // 翻页
    public static final int EV_BACK = 8;      // 返回
    public static final int EV_HOME = 9;      // 主页
    public static final int EV_UNKNOWN = 0;

    /** 解码结果。字段全部 final，纯值对象。 */
    public static final class Event {
        public final int event;
        public final long tsMs;
        public final long param;
        public final long seq;

        Event(int event, long tsMs, long param, long seq) {
            this.event = event;
            this.tsMs = tsMs;
            this.param = param;
            this.seq = seq;
        }

        public boolean isMedia() { return isMediaEvent(event); }
        public boolean isGesture() { return isGestureEvent(event); }
        public boolean isKnown() { return isKnownEvent(event); }
    }

    public static boolean isMediaEvent(int e) {
        return e >= EV_PLAY && e <= EV_VOL_DOWN;
    }

    public static boolean isGestureEvent(int e) {
        return e >= EV_PAGE && e <= EV_HOME;
    }

    public static boolean isKnownEvent(int e) {
        return isMediaEvent(e) || isGestureEvent(e);
    }

    public static String eventName(int e) {
        switch (e) {
            case EV_PLAY: return "PLAY";
            case EV_PAUSE: return "PAUSE";
            case EV_PREV: return "PREV";
            case EV_NEXT: return "NEXT";
            case EV_VOL_UP: return "VOL_UP";
            case EV_VOL_DOWN: return "VOL_DOWN";
            case EV_PAGE: return "PAGE";
            case EV_BACK: return "BACK";
            case EV_HOME: return "HOME";
            default: return "UNKNOWN(" + e + ")";
        }
    }

    /** 编码定长事件帧。event 允许任意值（含未知，用于自测注假帧验忽略路径）。 */
    public static byte[] encode(int event, long tsMs, long param, long seq) {
        byte[] out = new byte[FRAME_LEN];
        out[OFF_MAGIC0] = (byte) MAGIC0;
        out[OFF_MAGIC1] = (byte) MAGIC1;
        out[OFF_OP] = (byte) OP_REMOTE_EVT;
        out[OFF_VER] = (byte) REMOTE_VER;
        out[OFF_EVENT] = (byte) event;
        out[OFF_FLAGS] = 0;
        putU64(out, OFF_TS, tsMs);
        putU32(out, OFF_PARAM, param);
        putU32(out, OFF_SEQ, seq);
        // reserved 22..23 保持 0
        return out;
    }

    /**
     * 解码。未知/非本协议/截断一律降级返回 null，绝不抛异常。
     * 注意：即使 event 是未知值，只要帧头合法仍返回 Event（由分派器计未知并忽略），
     * 这样「未知帧型忽略」发生在分派层，解析层不替业务做决定。
     */
    public static Event decode(byte[] frame) {
        if (frame == null || frame.length < FRAME_LEN) return null; // 截断：不越界读
        if ((frame[OFF_MAGIC0] & 0xFF) != MAGIC0) return null;
        if ((frame[OFF_MAGIC1] & 0xFF) != MAGIC1) return null;
        if ((frame[OFF_OP] & 0xFF) != OP_REMOTE_EVT) return null;    // 非遥控帧 → 忽略
        if ((frame[OFF_VER] & 0xFF) != REMOTE_VER) return null;      // 未来版本 → 忽略
        int event = frame[OFF_EVENT] & 0xFF;
        long ts = getU64(frame, OFF_TS);
        long param = getU32(frame, OFF_PARAM);
        long seq = getU32(frame, OFF_SEQ);
        return new Event(event, ts, param, seq);
    }

    /** 首字节快速判别：是否可能是本遥控帧（供 STATUS 分派入口零成本过滤，不分配对象）。 */
    public static boolean looksLike(byte[] frame) {
        return frame != null && frame.length >= 2
                && (frame[OFF_MAGIC0] & 0xFF) == MAGIC0
                && (frame[OFF_MAGIC1] & 0xFF) == MAGIC1;
    }

    /* ---- 小端读写（自包含，无依赖）---- */
    private static void putU32(byte[] b, int off, long v) {
        b[off]     = (byte) (v & 0xFF);
        b[off + 1] = (byte) ((v >>> 8) & 0xFF);
        b[off + 2] = (byte) ((v >>> 16) & 0xFF);
        b[off + 3] = (byte) ((v >>> 24) & 0xFF);
    }

    private static void putU64(byte[] b, int off, long v) {
        for (int i = 0; i < 8; i++) b[off + i] = (byte) ((v >>> (8 * i)) & 0xFF);
    }

    private static long getU32(byte[] b, int off) {
        return ((long) (b[off] & 0xFF))
                | ((long) (b[off + 1] & 0xFF) << 8)
                | ((long) (b[off + 2] & 0xFF) << 16)
                | ((long) (b[off + 3] & 0xFF) << 24);
    }

    private static long getU64(byte[] b, int off) {
        long v = 0;
        for (int i = 0; i < 8; i++) v |= ((long) (b[off + i] & 0xFF)) << (8 * i);
        return v;
    }
}
