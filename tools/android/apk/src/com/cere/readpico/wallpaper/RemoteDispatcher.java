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

    /** 分派动作：与协议事件一一对应，外加三种非投递处置。
     *  39 批追加 GRID_* 三项：网格语义不是新事件号，是**同一事件在 param=2 下的另一种
     *  去向**（ev7 翻页 → 确认；ev10/11 倾斜 → 焦点 next/prev）。 */
    public enum Action {
        PLAY, PAUSE, PREV, NEXT, VOL_UP, VOL_DOWN,
        PAGE, BACK, HOME,
        GRID_CONFIRM, GRID_NEXT, GRID_PREV,
        UNKNOWN_IGNORED, DISABLED, DISCONNECTED
    }

    /** 通道：媒体 / 无障碍手势 / 网格导航 / 无。 */
    public enum Channel { MEDIA, GESTURE, GRID, NONE }

    /** 模式位（param 低 2 位）：0 视频 / 1 阅读 / 2 网格。其余值按视频，不改语义。 */
    public static final int MODE_VIDEO = 0;
    public static final int MODE_READING = 1;
    public static final int MODE_GRID = 2;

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
     * 「事件→动作」不再是单参函数能表达的事——单列一张表，五个分支一眼可数：
     *   ev10/param0 → MEDIA/NEXT    ev11/param0 → MEDIA/PREV
     *   ev10/param1 → GESTURE/PAGE(0 上滑)  ev11/param1 → GESTURE/PAGE(1 下滑)
     *   ev7 /param2 → GRID/CONFIRM  ev10/param2 → GRID/NEXT  ev11/param2 → GRID/PREV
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
     * 事件 + param → 路由。非倾斜、非翻页事件的行为与 35 批完全一致（param 原样透传）。
     *
     * 39 批把「模式」从「0/1 一位」扩成「0/1/2 三种」：翻页键也随帧带模式，网格态下
     * 它是**确认**。param=0/1 时翻页与倾斜的每一个字段都与 35/37 批逐字节相同——判据
     * 37h 咬的就是这条「旧路径零变化」，而不是「旧路径还在」。
     */
    public static Route routeOf(int event, long param) {
        final int mode = modeOf(param);
        if (event == RemoteEventProto.EV_PAGE) {
            if (mode == MODE_GRID) {
                return new Route(Action.GRID_CONFIRM, Channel.GRID, 0L, "grid");
            }
            // 视频 / 阅读：翻页键仍是 35 批的手势翻页，param 原样交给滑动几何。
            return new Route(Action.PAGE, Channel.GESTURE, param, null);
        }
        if (RemoteEventProto.isTiltEvent(event)) {
            if (mode == MODE_GRID) {
                return new Route(event == RemoteEventProto.EV_TILT_L
                        ? Action.GRID_NEXT : Action.GRID_PREV, Channel.GRID, 0L, "grid");
            }
            if (mode == MODE_READING) {
                return new Route(Action.PAGE, Channel.GESTURE,
                        event == RemoteEventProto.EV_TILT_L ? 0L : 1L, "reading");
            }
            return new Route(event == RemoteEventProto.EV_TILT_L ? Action.NEXT : Action.PREV,
                    Channel.MEDIA, 0L, "video");
        }
        return new Route(actionOf(event), channelOf(event), param, null);
    }

    /** param 低 2 位的模式；未定义值（3）按视频处理，不因脏位改变语义。 */
    public static int modeOf(long param) {
        final int m = (int) (param & 0x3L);
        return m <= MODE_GRID ? m : MODE_VIDEO;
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
        // 在此处完全不可见（28j）。39 批：网格通道与手势同源（都要无障碍运行态），
        // 它只是「用不用节点树」的区别，能力判据不该分家。
        final boolean gesture = (channel == Channel.GESTURE || channel == Channel.GRID);
        final RemoteCapability.Reason reason =
                RemoteCapability.reason(enabled, mediaCapable, gesture);
        if (reason != RemoteCapability.Reason.READY) {
            countLogOnly++;
            return record(action, channel, false, nowMs, e.seq, e.param,
                    "t=" + nowMs + " LOGONLY seq=" + e.seq + " " + action + " reason=" + reason);
        }

        countDelivered++;
        // 倾斜帧的日志多带 mode= 与倾角方向：判读时不用回头查帧内容；非倾斜帧一字不变。
        // 39 批：网格态的翻页帧（ev7/param2）同样带 mode=grid，事件名用 ev= 而不是
        // tilt=（它不是倾斜帧，写 tilt 会让现场判读把确认当成了一次倾斜）。
        String extra = "";
        if (route.mode != null) {
            extra = RemoteEventProto.isTiltEvent(e.event)
                    ? " mode=" + route.mode + " tilt=" + RemoteEventProto.eventName(e.event)
                    : " mode=" + route.mode + " ev=" + RemoteEventProto.eventName(e.event);
        }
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
