/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-43 批 `.32` 遥控件 —— 事件分派器（纯逻辑，零 Android 依赖，可注入时钟）。
 *
 * 三段解耦：接收（MainActivity 的 STATUS 分派入口）→ 解析（RemoteEventProto.decode）
 * → 分派（本类）。本类只做「事件 → 动作 + 是否投递 + 日志」的判定，不碰 MediaSession、
 * 不碰 AccessibilityService、不读系统时钟——那两层是 Android 适配壳，在宿主可注入时钟
 * 下本类完全确定，可断言。
 *
 * 能力探测（开工令 §二·2，本件最易错处）：
 *  - 媒体通道与无障碍手势通道**各自独立**探测，不得共用一个开关；
 *  - 无障碍服务未开启 → 手势目标降级为「只记日志」：不静默吞（有日志）、不弹窗阻断
 *    媒体控制；媒体通道此时照常投递；
 *  - 媒体能力未就绪同理降级记日志，不影响手势；
 *  - 连接态独立：断连时事件**不缓存、不积压**，重连后**不重放旧事件**——本类无事件
 *    队列，即来即判定即走，天然满足（缓存/重放即属回归）。
 *
 * 默认关闭：enabled 初值 false，关闭时零事件处理、零日志噪音（首启不弹授权框）。
 *
 * English: pure-logic event dispatcher for the .32 remote half-piece. Injectable clock,
 * zero Android deps. Media and accessibility channels are probed independently; the
 * a11y-off path degrades to log-only without blocking media. No event queue, so a
 * disconnect never buffers or replays.
 */
package com.cere.readpico.wallpaper;

import java.util.ArrayList;
import java.util.List;

public final class RemoteDispatcher {

    /** 分派动作：与协议事件一一对应，外加三种非投递处置。 */
    public enum Action {
        PLAY, PAUSE, PREV, NEXT, VOL_UP, VOL_DOWN,
        PAGE, BACK, HOME,
        UNKNOWN_IGNORED, DISABLED, DISCONNECTED
    }

    /** 通道：媒体 / 无障碍手势 / 无。 */
    public enum Channel { MEDIA, GESTURE, NONE }

    /** 一次分派的结果（纯值对象，可断言）。 */
    public static final class Result {
        public final Action action;
        public final Channel channel;
        public final boolean delivered;
        public final long nowMs;
        public final long seq;
        /** 35 批：帧内 param（PAGE 方向）；原样带给投递层，未改写。 */
        public final long param;
        public final String log;

        Result(Action action, Channel channel, boolean delivered, long nowMs, long seq,
               long param, String log) {
            this.action = action;
            this.channel = channel;
            this.delivered = delivered;
            this.nowMs = nowMs;
            this.seq = seq;
            this.param = param;
            this.log = log;
        }
    }

    /** 最近 N 条分派日志（面板「查看最近 N 条」用）。 */
    public static final int LOG_CAP = 8;
    private final List<String> logs = new ArrayList<String>(LOG_CAP);

    /* 能力三态 + 总开关，默认全 false。无障碍不再持快照，改查 RemoteCapability 运行态真源。 */
    private boolean enabled;
    private boolean mediaCapable;
    private boolean connected;

    /* 计数（面板能力位 + 宿主断言）。 */
    private int countTotal;
    private int countDelivered;
    private int countLogOnly;
    private int countUnknown;
    private int countDisabled;
    private int countDisconnected;

    public void setEnabled(boolean v) { enabled = v; }
    public void setMediaCapable(boolean v) { mediaCapable = v; }
    public void setConnected(boolean v) { connected = v; }

    public boolean isEnabled() { return enabled; }
    public boolean isMediaCapable() { return mediaCapable; }
    public boolean isConnected() { return connected; }

    public int getCountTotal() { return countTotal; }
    public int getCountDelivered() { return countDelivered; }
    public int getCountLogOnly() { return countLogOnly; }
    public int getCountUnknown() { return countUnknown; }
    public int getCountDisabled() { return countDisabled; }
    public int getCountDisconnected() { return countDisconnected; }

    public List<String> getLogs() { return new ArrayList<String>(logs); }
    public void clearLogs() { logs.clear(); }

    /** 重连：仅把连接态置回，并清日志/计数中的断连噪音；绝不回放任何旧事件（无队列）。 */
    public void onReconnect() {
        connected = true;
        // 旧事件不缓存自然不重放；这里只清日志让面板显示新会话。
        logs.clear();
    }

    /** 事件 → 动作映射。未知事件映射到 UNKNOWN_IGNORED。 */
    public static Action actionOf(int event) {
        switch (event) {
            case RemoteEventProto.EV_PLAY: return Action.PLAY;
            case RemoteEventProto.EV_PAUSE: return Action.PAUSE;
            case RemoteEventProto.EV_PREV: return Action.PREV;
            case RemoteEventProto.EV_NEXT: return Action.NEXT;
            case RemoteEventProto.EV_VOL_UP: return Action.VOL_UP;
            case RemoteEventProto.EV_VOL_DOWN: return Action.VOL_DOWN;
            case RemoteEventProto.EV_PAGE: return Action.PAGE;
            case RemoteEventProto.EV_BACK: return Action.BACK;
            case RemoteEventProto.EV_HOME: return Action.HOME;
            default: return Action.UNKNOWN_IGNORED;
        }
    }

    /**
     * 37 批：路由结果。倾斜事件的动作/通道/出参都由 param（模式）决定，所以
     * 「事件→动作」不再是单参函数能表达的事——单列一张表，四个分支一眼可数：
     *   ev10/param0 → MEDIA/NEXT    ev11/param0 → MEDIA/PREV
     *   ev10/param1 → GESTURE/PAGE(0 上滑)  ev11/param1 → GESTURE/PAGE(1 下滑)
     */
    public static final class Route {
        public final Action action;
        public final Channel channel;
        /** 出参：PAGE 时是滑动方向（0 上滑 / 1 下滑），其余为 0。 */
        public final long param;
        /** 倾斜帧的模式标签（"video" / "reading"），非倾斜帧为 null。 */
        public final String mode;

        Route(Action action, Channel channel, long param, String mode) {
            this.action = action;
            this.channel = channel;
            this.param = param;
            this.mode = mode;
        }
    }

    /**
     * 事件 + param → 路由。非倾斜事件的行为与 35 批完全一致（param 原样透传）。
     * param 只取 bit0 作模式：其余位未定义，按视频处理，不因脏位改变语义。
     */
    public static Route routeOf(int event, long param) {
        if (RemoteEventProto.isTiltEvent(event)) {
            final boolean reading = (param & 1L) != 0L;
            if (reading) {
                return new Route(Action.PAGE, Channel.GESTURE,
                        event == RemoteEventProto.EV_TILT_L ? 0L : 1L, "reading");
            }
            return new Route(event == RemoteEventProto.EV_TILT_L ? Action.NEXT : Action.PREV,
                    Channel.MEDIA, 0L, "video");
        }
        return new Route(actionOf(event), channelOf(event), param, null);
    }

    public static Channel channelOf(int event) {
        if (RemoteEventProto.isMediaEvent(event)) return Channel.MEDIA;
        if (RemoteEventProto.isGestureEvent(event)) return Channel.GESTURE;
        return Channel.NONE;
    }

    /**
     * 分派一个已解析事件。nowMs 由调用方注入（Android 壳传 System.currentTimeMillis()，
     * 宿主测试传定值），保证结果确定可断言。
     */
    public Result dispatch(RemoteEventProto.Event e, long nowMs) {
        countTotal++;
        if (e == null) {
            // 空帧：解析层已拦，这里兜底不计入业务动作，仅记一条忽略日志。
            countUnknown++;
            return record(Action.UNKNOWN_IGNORED, Channel.NONE, false, nowMs, -1, 0L,
                    "t=" + nowMs + " UNKNOWN_IGNORED null-frame");
        }
        // 37 批：动作/通道/出参统一从路由表取。倾斜帧在这里就被拆成四路，
        // 后面的能力探测与降级因此对两种模式完全同构（媒体看媒体能力、手势看无障碍）。
        final Route route = routeOf(e.event, e.param);
        final Action action = route.action;
        final Channel channel = route.channel;

        // 总开关关闭：零处理、零日志噪音（首启不弹授权框）。
        if (!enabled) {
            countDisabled++;
            return new Result(Action.DISABLED, Channel.NONE, false, nowMs, e.seq, e.param, "");
        }

        // 断连：事件不缓存、不积压、不重放——即来即丢，不进任何队列。
        if (!connected) {
            countDisconnected++;
            return record(Action.DISCONNECTED, Channel.NONE, false, nowMs, e.seq, e.param,
                    "t=" + nowMs + " DISCONNECTED seq=" + e.seq + " " + action + "（丢弃，不缓存）");
        }

        // 未知帧型：计数上报 + 降级忽略，不抛错、不断连。
        if (action == Action.UNKNOWN_IGNORED) {
            countUnknown++;
            return record(action, Channel.NONE, false, nowMs, e.seq, e.param,
                    "t=" + nowMs + " UNKNOWN_IGNORED seq=" + e.seq + " event=" + e.event + "（忽略，不抛错）");
        }

        // 000-44：两通道独立能力探测——手势只看运行态真源（holder 是否绑定），
        // 媒体只看 AudioManager 能力。不再持有 a11yCapable 构造快照：声明态变化
        // 在此处完全不可见（28j）。
        final boolean gesture = (channel == Channel.GESTURE);
        final RemoteCapability.Reason reason =
                RemoteCapability.reason(enabled, mediaCapable, gesture);
        if (reason != RemoteCapability.Reason.READY) {
            countLogOnly++;
            return record(action, channel, false, nowMs, e.seq, e.param,
                    "t=" + nowMs + " LOGONLY seq=" + e.seq + " " + action + " reason=" + reason);
        }

        countDelivered++;
        // 倾斜帧的日志多带 mode= 与倾角方向：判读时不用回头查帧内容；非倾斜帧一字不变。
        final String extra = route.mode == null ? ""
                : " mode=" + route.mode + " tilt=" + RemoteEventProto.eventName(e.event);
        return record(action, channel, true, nowMs, e.seq, route.param,
                "t=" + nowMs + " DELIVER seq=" + e.seq + " " + channel + "/" + action + extra);
    }

    private Result record(Action action, Channel channel, boolean delivered,
                          long nowMs, long seq, long param, String log) {
        logs.add(log);
        if (logs.size() > LOG_CAP) logs.remove(0);
        return new Result(action, channel, delivered, nowMs, seq, param, log);
    }
}
