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

    /** 分派动作：与协议事件一一对应，外加非投递处置。
     *  39/40 批的 GRID_* 保留但 41 批起**不可达**（固件二态不再产生 param=2/3）；
     *  41 批鼠标态：四向 + 轻点 + 翻页（PAGE）+ toggle（TOGGLE）。
     *  事件号仍是一个没加——param 低 2 位说 0 视频 / 1 鼠标，第 2..3 位说步长。 */
    public enum Action {
        PLAY, PAUSE, PREV, NEXT, VOL_UP, VOL_DOWN,
        PAGE, BACK, HOME,
        /** 41 批：PLAY 键在鼠标态做播放/暂停 toggle（查 MediaController 状态反转）。 */
        TOGGLE,
        GRID_CONFIRM, GRID_NEXT, GRID_PREV,
        GRID_UP, GRID_DOWN, GRID_LEFT, GRID_RIGHT,
        MOUSE_UP, MOUSE_DOWN, MOUSE_LEFT, MOUSE_RIGHT, MOUSE_TAP,
        /** 旧帧兼容：40 批的 VOL 长按媒体覆盖，41 批固件不再发，保留动作只为读旧帧。 */
        VOL_UP_HOLD, VOL_DOWN_HOLD,
        UNKNOWN_IGNORED, DISABLED, DISCONNECTED
    }

    /** 通道：媒体 / 无障碍手势 / 网格导航 / 鼠标光标 / 无。 */
    public enum Channel { MEDIA, GESTURE, GRID, MOUSE, NONE }

    /** 模式位（param 低 2 位）：41 批二态 0 视频 / 1 鼠标。2/3 保留为不可达旧值。 */
    public static final int MODE_VIDEO = 0;
    public static final int MODE_MOUSE = 1;
    /** @deprecated 41 批网格下线，仅用于读旧帧；固件不再产生。 */
    @Deprecated public static final int MODE_GRID = 2;

    /**
     * param 位域（40 批引入，41 批收敛）。为什么步长也挤在 param：push_sink/remote_evt
     * 三件在冻结锚内，帧 flags 字节不能碰；低 2 位的模式语义不变，老接收端只取低 2 位，
     * 因此这是向后兼容的扩展。
     *   bit0..1 模式 0 视频 / 1 鼠标（2/3 不可达）
     *   bit2..3 步长档 0=80 / 1=40 / 2=20 px（3 保留，按 80）
     *   bit4    40 批的 VOL 长按媒体覆盖——41 批废弃，不再产生
     */
    public static final int PARAM_MODE_MASK = 0x3;
    public static final int PARAM_STEP_SHIFT = 2;
    public static final int PARAM_STEP_MASK = 0x3;
    public static final int PARAM_MEDIA_OVERRIDE = 0x10;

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
        /** 出参：PAGE 时是滑动方向（0 上滑 / 1 下滑）；MOUSE 时是**步长档位** 0/1/2
         *  （42 批：像素由 RemoteCursor.stepPx 按屏宽换算，路由不猜屏幕尺寸）。 */
        public final long param;
        /** 倾斜/鼠标帧的模式标签（"video" / "mouse"），普通帧为 null。 */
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
        final int step = stepOf(param);

        // 41 批鼠标态（mode=1）：PAGE 原位=轻点、PAUSE 位=翻页、PLAY=toggle；
        // 体感改做上下翻页（不移动光标）；方向键/VOL 四向移光标。
        if (mode == MODE_MOUSE) {
            switch (event) {
                case RemoteEventProto.EV_PREV:
                    return new Route(Action.MOUSE_UP, Channel.MOUSE, step, "mouse");
                case RemoteEventProto.EV_NEXT:
                    return new Route(Action.MOUSE_DOWN, Channel.MOUSE, step, "mouse");
                case RemoteEventProto.EV_VOL_UP:
                    return new Route(Action.MOUSE_LEFT, Channel.MOUSE, step, "mouse");
                case RemoteEventProto.EV_VOL_DOWN:
                    return new Route(Action.MOUSE_RIGHT, Channel.MOUSE, step, "mouse");
                case RemoteEventProto.EV_PAGE:
                    return new Route(Action.MOUSE_TAP, Channel.MOUSE, 0L, "mouse");
                case RemoteEventProto.EV_PLAY:
                    return new Route(Action.TOGGLE, Channel.MEDIA, 0L, "mouse");
                case RemoteEventProto.EV_PAUSE:
                    // 腾出的 PAUSE 位：手工翻页（下一页，上滑 param=0）。
                    return new Route(Action.PAGE, Channel.GESTURE, 0L, "mouse");
                case RemoteEventProto.EV_TILT_L:
                    // 左倾=上滚（swipe down，param=1），与翻页共用 RemoteSwipeGeometry。
                    return new Route(Action.PAGE, Channel.GESTURE, 1L, "mouse");
                case RemoteEventProto.EV_TILT_R:
                    // 右倾=下滚（swipe up，param=0）。
                    return new Route(Action.PAGE, Channel.GESTURE, 0L, "mouse");
                default:
                    break; // BACK/HOME 二态语义不变，落到下方公共路径
            }
        }

        // 网格态（param=2）41 批已下线：固件不再产生。分支保留只为读旧帧不崩，
        // 不做物理删除（避免 dex 大面积改动）。运行时不可达。
        if (mode == MODE_GRID) {
            switch (event) {
                case RemoteEventProto.EV_PREV:
                    return new Route(Action.GRID_UP, Channel.GRID, step, "grid");
                case RemoteEventProto.EV_NEXT:
                    return new Route(Action.GRID_DOWN, Channel.GRID, step, "grid");
                case RemoteEventProto.EV_VOL_UP:
                    return mediaOverride(param)
                            ? new Route(Action.VOL_UP_HOLD, Channel.MEDIA, 0L, "grid")
                            : new Route(Action.GRID_LEFT, Channel.GRID, step, "grid");
                case RemoteEventProto.EV_VOL_DOWN:
                    return mediaOverride(param)
                            ? new Route(Action.VOL_DOWN_HOLD, Channel.MEDIA, 0L, "grid")
                            : new Route(Action.GRID_RIGHT, Channel.GRID, step, "grid");
                case RemoteEventProto.EV_PAGE:
                    return new Route(Action.GRID_CONFIRM, Channel.GRID, 0L, "grid");
                case RemoteEventProto.EV_TILT_L:
                    return new Route(Action.GRID_NEXT, Channel.GRID, step, "grid");
                case RemoteEventProto.EV_TILT_R:
                    return new Route(Action.GRID_PREV, Channel.GRID, step, "grid");
                default:
                    break;
            }
        }

        if (event == RemoteEventProto.EV_PAGE) {
            // 视频态翻页：上滑（param=0），与 35 批逐字节同。
            return new Route(Action.PAGE, Channel.GESTURE, 0L, null);
        }
        if (RemoteEventProto.isTiltEvent(event)) {
            // 视频态体感：左倾下一条、右倾上一条（媒体通道，35/37 批语义不变）。
            return new Route(event == RemoteEventProto.EV_TILT_L ? Action.NEXT : Action.PREV,
                    Channel.MEDIA, 0L, "video");
        }
        // ev1/2/8/9（以及视频态下的 ev3..6）：param 恒 0，不让脏位改变语义。
        return new Route(actionOf(event), channelOf(event), 0L, null);
    }

    /** param 低 2 位的模式（0 视频 / 1 鼠标；2/3 为不可达旧值）。 */
    public static int modeOf(long param) {
        // 掩码后恒在 0..3；41 批只用 0/1，2/3 作为不可达旧值原样返回（读旧帧不崩）。
        return (int) (param & PARAM_MODE_MASK);
    }

    /** 步长档 → 像素。未知档按 80，与固件 rm_step_px() 同口径。 */
    /**
     * param 第 2..3 位 → 步长档位（42 批）。返回 0/1/2（3 是保留位，按 0 处理）。
     * **不再返回像素**：自 42 批起档位含义是屏宽比例（W/12、W/24、W/48），
     * 像素必须由持有 WindowMetrics 的 RemoteMouseSession 换算。
     */
    public static int stepOf(long param) {
        final int s = (int) ((param >>> PARAM_STEP_SHIFT) & PARAM_STEP_MASK);
        return s == 3 ? 0 : s;
    }

    /** 长按 VOL 的媒体覆盖位（导航态才可能置位）。 */
    public static boolean mediaOverride(long param) {
        return (param & PARAM_MEDIA_OVERRIDE) != 0L;
    }

    /**
     * 这一动作是否**不**意味着模式切换（不得据此撤掉网格/鼠标会话）。
     * 完备性三问的机器牙：BACK 退视频、PLAY/PAUSE 控播放、长按 VOL 调音量，
     * 三件事都发生在「仍处于网格/鼠标态」的时候，撤会话就是把三问重新打破。
     */
    public static boolean keepsSessions(Action a) {
        switch (a) {
            // 41 批：鼠标态的所有操作都必须保持会话——方向键/轻点/翻页/toggle
            // 都发生在「仍在鼠标态」时，按一下就撤框等于把鼠标模式做废。
            case PLAY: case PAUSE: case TOGGLE: case PAGE: case BACK: case HOME:
            case MOUSE_UP: case MOUSE_DOWN: case MOUSE_LEFT: case MOUSE_RIGHT:
            case MOUSE_TAP:
            // 旧帧兼容：40 批 VOL 长按媒体覆盖，41 批固件不再发。
            case VOL_UP_HOLD: case VOL_DOWN_HOLD:
                return true;
            default:
                // PREV/NEXT/VOL_UP/VOL_DOWN = 视频态媒体键：收到即说明模式已切回视频。
                return false;
        }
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
