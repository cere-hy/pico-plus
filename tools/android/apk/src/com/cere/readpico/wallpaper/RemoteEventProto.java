/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-43 批 `.32` 遥控件 —— 遥控事件帧定义与编解码（纯逻辑，零 Android 依赖）。
 *       34 批（2026-12-03 令）按定稿契约对齐：入口判据、帧长严格 24、ver 拒收、
 *       ts 开机毫秒无符号低 32 位差值、seq 首帧无条件接受 + diff==0 判重、param 读取器。
 *
 * 帧族归属（000-45 契约更正，以 EEGO 设备侧代码为准）：
 *   STATUS 通道（...f13）上 0x50 首字节此前从未出现；点词 0x1A、壁纸 DONE/ERR
 *   0x12/0x13 都是单字节 opcode。`0x50 0x43`(PC) 是 **CTRL 帧**（另一特征 ...f12）
 *   的 magic 且方向为手机→设备，与本帧族无关——遥控帧 `0x50 0x52`(PR) 是 STATUS
 *   通道上的**全新帧族**，首字节层即与既有解析分离。
 *
 * 这是「接收侧半件」的协议基础：设备侧固件遥控件已由 CPS 立项（000-45 §一 排期），
 * 本类先按定稿契约把接收端判据立好；真实联调依赖固件件出帧。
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
    public static final int OFF_RESERVED = 22; // 22..23 恒 0（接收侧忽略不校验，留扩展）

    /* ---- 入口判据码（34 批第 1/2 项）----
     * 这是 onRemoteFrame 首段的唯一判据，宿主可直接断言（面板是 Android View，不可实例化）。
     *  OK          本帧族且契约合规 → 进解析
     *  NOT_REMOTE  首字节不是 'PR' → 静默放过，交回 STATUS 其余 opcode 分派（零日志）
     *  BAD_LEN     本帧族但帧长 != 24 → 吞掉 + 记一行（违约帧，不抛、不断连）
     *  BAD_VER     ver != 1 → 吞掉 + 记一行（未来版本，同上）
     */
    public static final int ENTRY_OK = 0;
    public static final int ENTRY_NOT_REMOTE = 1;
    public static final int ENTRY_BAD_LEN = 2;
    public static final int ENTRY_BAD_VER = 3;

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
    /** 37 批体感：左倾 / 右倾。事件号不编码模式——param 带模式（0 视频 / 1 阅读），
     *  接收端按 param 路由：视频 → 上/下一条，阅读 → 上/下滑一屏。 */
    public static final int EV_TILT_L = 10;
    public static final int EV_TILT_R = 11;
    public static final int EV_UNKNOWN = 0;

    /** 解码结果。字段全部 final，纯值对象。 */
    public static final class Event {
        public final int event;
        /**
         * 设备**开机毫秒（相对 tick）**，不是 Unix 时间戳（000-45 契约 §一 已定稿）。
         * APK 侧只用它做同会话内的按键间隔判定，**不跨会话比较**；去重与丢帧检测
         * 一律用 {@link #seq}。设备重启后归零不影响任何判据。
         */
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

    /** 37 批：倾斜事件。它既走媒体也走手势，通道由 param 决定，故单列一类。 */
    public static boolean isTiltEvent(int e) {
        return e == EV_TILT_L || e == EV_TILT_R;
    }

    public static boolean isGestureEvent(int e) {
        return e >= EV_PAGE && e <= EV_HOME;
    }

    public static boolean isKnownEvent(int e) {
        return isMediaEvent(e) || isGestureEvent(e) || isTiltEvent(e);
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
            case EV_TILT_L: return "TILT_L";
            case EV_TILT_R: return "TILT_R";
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
     * 入口判据（34 批）：只做「是不是本帧族 + 契约是否合规」，不解析载荷、不分配对象。
     * 顺序与契约一致：magic → 帧长（严格 24）→ ver。长度先于 ver，短帧不读 OFF_VER 之外的字节。
     */
    public static int checkEntry(byte[] frame) {
        if (frame == null || frame.length < 2) return ENTRY_NOT_REMOTE;
        if ((frame[OFF_MAGIC0] & 0xFF) != MAGIC0) return ENTRY_NOT_REMOTE;
        if ((frame[OFF_MAGIC1] & 0xFF) != MAGIC1) return ENTRY_NOT_REMOTE;
        if (frame.length != FRAME_LEN) return ENTRY_BAD_LEN;
        if ((frame[OFF_VER] & 0xFF) != REMOTE_VER) return ENTRY_BAD_VER;
        return ENTRY_OK;
    }

    /** 判据码 → 日志短语（入口锚日志与拒收日志共用一份措辞，避免两处漂移）。 */
    public static String entryReason(int code) {
        switch (code) {
            case ENTRY_OK: return "OK";
            case ENTRY_BAD_LEN: return "BAD_LEN(expected " + FRAME_LEN + ")";
            case ENTRY_BAD_VER: return "BAD_VER(expected " + REMOTE_VER + ")";
            default: return "NOT_REMOTE";
        }
    }

    /**
     * 读 param（u32 LE）：契约规定承载 PAGE 方向 / VOL 档位，编码值待 EEGO 面板定稿。
     * 本批只登记读取器，**不接 swipe()**——方向编码未定，先接就是猜。
     * 帧短于该字段返回 -1（u32 值域 0..0xFFFFFFFF 不含 -1，无歧义）。
     */
    public static long paramOf(byte[] frame) {
        if (frame == null || frame.length < OFF_PARAM + 4) return -1L;
        return getU32(frame, OFF_PARAM);
    }

    /**
     * seq 判重（34 批令口径，取代 000-45 契约文的「diff&gt;0 判新」）：
     *  - 首帧**无条件接受**（{@code lastSeq < 0}，含设备上电 seq=0 的第一帧）；
     *  - 后续仅 {@code (int)(seq - last) == 0} 判重 —— 只丢重复帧，不丢乱序/回退帧
     *    （乱序不重排、丢帧不追，属分派层的既定降级策略）；
     *  - 32 位自然回绕下 0xFFFFFFFE → 0x00000001 差值非 0，自然判新帧。
     */
    public static boolean isDuplicateSeq(long lastSeq, long seq) {
        if (lastSeq < 0) return false;
        return (int) (seq - lastSeq) == 0;
    }

    /**
     * ts 差值（34 批令）：设备开机毫秒，取**无符号低 32 位差值**，只用于同会话内的
     * 按键间隔判定，不跨会话比较。设备重启归零时差值会很大，但本函数不做阈值判断、
     * 不抛异常——阈值由调用方按需定，协议层只提供无符号差值。
     * {@code prevTs < 0}（会话首帧）返回 -1 表示无基线。
     */
    public static long tsDelta(long prevTs, long ts) {
        if (prevTs < 0) return -1L;
        return (ts - prevTs) & 0xFFFFFFFFL;
    }

    /**
     * 解码。未知/非本协议/截断一律降级返回 null，绝不抛异常。
     * 34 批起帧长**严格等于** FRAME_LEN：长 1 字节的尾巴不再被静默接受（契约定长 24）。
     * 注意：即使 event 是未知值，只要帧头合法仍返回 Event（由分派器计未知并忽略），
     * 这样「未知帧型忽略」发生在分派层，解析层不替业务做决定。
     */
    public static Event decode(byte[] frame) {
        if (frame == null || frame.length != FRAME_LEN) return null; // 截断/超长：不越界读、不猜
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
