/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：34 批续 —— 常驻遥控路由层（纯逻辑，零 Android 依赖）。
 *
 * 病根：34 批阶段 2/3 把「解析 + 分派」挂在自测面板的 onRemoteFrame 上，
 * 而 MainActivity 的入口是 `if (remotePanel != null && remotePanel.onRemoteFrame(frame))`。
 * 面板默认不打开 → 遥控帧到达后被静默丢弃 → 真机联调只有「开面板才动」的假链路。
 *
 * 本类把数据通路与显示层拆开：
 *
 *   STATUS 回调 → RemoteEventRouter.handle(frame)
 *                    ├─ 入口判据 / 解析（RemoteEventProto）
 *                    ├─ 分派（RemoteDispatcher，能力降级仍在其中）
 *                    ├─ 投递（Deliver，注入的 Android 适配壳：媒体 / 手势）
 *                    └─ 通知订阅者（面板若打开；没有订阅者照常分派）
 *
 * 关键结构约束（30a/30d 咬的就是它）：
 *   - handle() 的**任何**分支都不得以「有没有订阅者」为前置条件；
 *     hasObservers() 只用于日志里的 `panel=OK|null` 与显示刷新。
 *   - 面板通过 addListener/removeListener 订阅；面板销毁不影响分派。
 *
 * 能力诊断（第 2 项）：手势类帧（EV 7..9）在分派后调一次 canControlDevice()，
 * 不可用时记一行 `canControlDevice=false` 诊断。功能层的 LOGONLY 仍由
 * RemoteCapability.reason() 决定，这里**不硬拦**、不弹窗。
 *
 * English: resident routing layer, pure logic. Dispatch no longer lives inside the
 * self-test panel; the panel is only a subscriber. handle() must never be gated on
 * the presence of observers. Gesture frames call canControlDevice() once for a
 * capability diagnostic line, without blocking delivery.
 */
package dev.readpico.push;

import java.util.ArrayList;
import java.util.List;

import com.cere.readpico.wallpaper.RemoteCapability;
import com.cere.readpico.wallpaper.RemoteDispatcher;
import com.cere.readpico.wallpaper.RemoteEventProto;

public final class RemoteEventRouter {

    /** 投递接口：由 Android 壳实现（媒体键 / 无障碍手势），宿主测试注入探针。 */
    public interface Deliver {
        /**
         * 旧签名（34 批）：保持可用，等价于 param=0。
         * 35 批新增三参重载承载帧内 param（PAGE 方向）；只实现旧签名的探针
         * 仍能编译，但拿不到方向——需要方向的实现必须覆盖三参版本。
         */
        void deliver(RemoteDispatcher.Action action, RemoteDispatcher.Channel channel);

        /** 35 批：带 param 的投递；默认退回旧签名，保证既有实现零改动可编译。 */
        default void deliver(RemoteDispatcher.Action action, RemoteDispatcher.Channel channel,
                             long param) {
            deliver(action, channel);
        }
    }

    /** 日志接口：Android 壳接到 uiLog，宿主测试收集成列表。 */
    public interface Log {
        void log(String line);
    }

    /** 订阅接口：面板打开时注册，只用于显示，不参与任何分派判定。 */
    public interface Listener {
        void onRemoteEvent(RemoteEventProto.Event event, RemoteDispatcher.Result result);
    }

    private final RemoteDispatcher dispatcher = new RemoteDispatcher();
    private final List<Listener> listeners = new ArrayList<Listener>();

    private Deliver deliver;
    private Log logger;

    /** 会话 seq 基线：-1 = 未知（首帧/断连后），首帧无条件接受。 */
    private long lastSeq = -1L;
    /** 锚日志的 ts 基线（开机毫秒，无符号低 32 位差值口径）。 */
    private long lastTs = -1L;
    /** 面板自测注入用的独立 seq，与真实链路基线互不相干。 */
    private long injectSeq = 1L;

    /* ---- 装配 ---- */

    public void setDeliver(Deliver d) { this.deliver = d; }
    public void setLogger(Log l) { this.logger = l; }

    public void setEnabled(boolean v) { dispatcher.setEnabled(v); }
    public boolean isEnabled() { return dispatcher.isEnabled(); }

    public void setMediaCapable(boolean v) { dispatcher.setMediaCapable(v); }
    public boolean isMediaCapable() { return dispatcher.isMediaCapable(); }

    public boolean isConnected() { return dispatcher.isConnected(); }

    /**
     * 连接态。断连即丢 seq/ts 基线：重连后设备若已重启（seq 从 0 起），
     * diff>0 会把它当回退帧；基线置 -1 让会话首帧恒为新帧。不缓存、不重放。
     */
    public void setConnected(boolean v) {
        dispatcher.setConnected(v);
        if (!v) {
            lastSeq = -1L;
            lastTs = -1L;
        }
    }

    /* ---- 订阅（只影响显示，不影响分派） ---- */

    public void addListener(Listener l) {
        if (l == null) return;
        synchronized (listeners) {
            if (!listeners.contains(l)) listeners.add(l);
        }
    }

    public void removeListener(Listener l) {
        synchronized (listeners) {
            listeners.remove(l);
        }
    }

    /** 是否有观察者在显示。仅供 `panel=` 日志与面板刷新判断，**不参与分派**。 */
    public boolean hasObservers() {
        synchronized (listeners) {
            return !listeners.isEmpty();
        }
    }

    private List<Listener> snapshotListeners() {
        synchronized (listeners) {
            return new ArrayList<Listener>(listeners);
        }
    }

    /* ---- 主通路 ---- */

    /** 真实 STATUS notify 收帧入口。返回是否消费（true=遥控帧族，调用方应 return）。 */
    public boolean handle(byte[] frame) {
        return handle(frame, System.currentTimeMillis());
    }

    /** 可注入时钟的版本（宿主断言用定值，保证可重现）。 */
    public boolean handle(byte[] frame, long nowMs) {
        if (frame == null) return false;
        final int entry = RemoteEventProto.checkEntry(frame);
        if (entry == RemoteEventProto.ENTRY_NOT_REMOTE) return false;

        // 入口锚日志：判据在「有没有观察者」之前，面板关着也能看到到达痕迹。
        // panel= 的语义是「是否有观察者在显示」，不是「事件是否被处理」。
        String opHex = frame.length > RemoteEventProto.OFF_OP
                ? "0x" + Integer.toHexString(frame[RemoteEventProto.OFF_OP] & 0xFF)
                : "-";
        String detail = "";
        if (entry == RemoteEventProto.ENTRY_OK) {
            RemoteEventProto.Event anchor = RemoteEventProto.decode(frame);
            if (anchor != null) {
                long dt = RemoteEventProto.tsDelta(lastTs, anchor.tsMs);
                lastTs = anchor.tsMs;
                detail = " seq=" + anchor.seq + " event=" + anchor.event + " dt=" + dt;
            }
        }
        emit("remote: magic=PR len=" + frame.length + " op=" + opHex + detail
                + " entry=" + RemoteEventProto.entryReason(entry)
                + " panel=" + (hasObservers() ? "OK" : "null")
                + " enabled=" + dispatcher.isEnabled());

        if (entry != RemoteEventProto.ENTRY_OK) {
            // 本帧族但违约：吞掉 + 一行日志，不抛、不断连、不影响其它 opcode。
            emit("remote: REJECT " + RemoteEventProto.entryReason(entry) + " len=" + frame.length);
            return true;
        }
        if (!dispatcher.isEnabled()) return true; // 开关关闭：静默吞掉，零日志噪音

        RemoteEventProto.Event parsed = RemoteEventProto.decode(frame);
        if (parsed == null) return true;

        // seq 判重：首帧无条件接受（含 seq=0）；后续仅 diff==0 判重，乱序/回退帧照收。
        if (RemoteEventProto.isDuplicateSeq(lastSeq, parsed.seq)) {
            emit("remote: DROP seq=" + parsed.seq + "（diff==0 重复帧）");
            return true;
        }
        lastSeq = parsed.seq;
        dispatcher.setConnected(true); // notify 到达即处于连接态（不重置 ts 基线）

        final RemoteDispatcher.Result r = dispatcher.dispatch(parsed, nowMs);

        // 第 2 项：能力诊断（只记日志，不硬拦）。
        // 手势通道的运行态判据与功能层同源（RemoteCapability），这里显式调用一次，
        // 让「无障碍不可用」在链路日志里有独立证据；媒体通道不触发。
        // 39 批：网格通道同属无障碍运行态，一并诊断——否则网格按不动时日志里没有一行。
        if (r.channel == RemoteDispatcher.Channel.GESTURE
                || r.channel == RemoteDispatcher.Channel.GRID
                || r.channel == RemoteDispatcher.Channel.MOUSE) {
            final boolean can = RemoteCapability.canControlDevice();
            emit("remote: capability canControlDevice=" + can + " action=" + r.action
                    + (can ? "" : "（手势仅记日志，媒体通道不受影响）"));
        }

        if (r.delivered && deliver != null) {
            deliver.deliver(r.action, r.channel, r.param);
        }
        if (!r.log.isEmpty()) emit(r.log);

        for (Listener l : snapshotListeners()) {
            try { l.onRemoteEvent(parsed, r); } catch (Throwable ignored) { }
        }
        return true;
    }

    /**
     * 面板本地注入（自测用）：伪造帧 → 分派 → 投递，临时把连接态视为「本地注入」。
     * 与真实链路共用同一条分派/投递代码，但不碰 lastSeq/lastTs 基线。
     */
    public String inject(int event, long nowMs) {
        byte[] frame = RemoteEventProto.encode(event, nowMs, 0L, injectSeq++);
        RemoteEventProto.Event parsed = RemoteEventProto.decode(frame);
        boolean prevConn = dispatcher.isConnected();
        dispatcher.setConnected(true);
        RemoteDispatcher.Result r = dispatcher.dispatch(parsed, nowMs);
        dispatcher.setConnected(prevConn);
        if (r.delivered && deliver != null) deliver.deliver(r.action, r.channel, r.param);
        return r.log.isEmpty() ? "（开关关闭，零处理）" : r.log;
    }

    /* ---- 供面板显示的只读视图 ---- */

    public int getCountTotal() { return dispatcher.getCountTotal(); }
    public int getCountDelivered() { return dispatcher.getCountDelivered(); }
    public int getCountLogOnly() { return dispatcher.getCountLogOnly(); }
    public int getCountUnknown() { return dispatcher.getCountUnknown(); }

    public List<String> getLogs() { return dispatcher.getLogs(); }
    public void clearLogs() { dispatcher.clearLogs(); }

    private void emit(String line) {
        Log l = logger;
        if (l != null) l.log(line);
    }
}
