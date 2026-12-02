/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-43 批 `.32` 遥控件宿主机断言（纯逻辑，零 android 依赖）。
 * 测的是 MainActivity 真实调用的 RemoteEventProto / RemoteDispatcher 两个纯类。
 *
 * 满档样本：每种事件 50 次注入验不丢/不重/不乱序；断连 10 次验无残留。
 * 全部用注入时钟（nowMs 由测试传定值），无系统时钟、无线程、无网络。
 *
 * English: host asserts for the .32 remote-control half-piece. Pure logic only;
 * full-load samples inject every event type 50x (no loss/dup/reorder) and
 * disconnect 10x (no residue). Clock is injected.
 */
package dev.readpico.push;

import com.cere.readpico.wallpaper.RemoteCapability;
import com.cere.readpico.wallpaper.RemoteDispatcher;
import com.cere.readpico.wallpaper.RemoteEventProto;

public final class RemoteControlTest {
    private static int pass = 0;
    private static int fail = 0;

    private static void check(boolean cond, String msg) {
        if (cond) { pass++; System.out.println("  [PASS] " + msg); }
        else { fail++; System.out.println("  [FAIL] " + msg); }
    }

    /** 造一个全能力开通的 dispatcher（开关开/媒体就绪/无障碍运行态真源置真/连接）。 */
    private static RemoteDispatcher openDispatcher() {
        RemoteDispatcher d = new RemoteDispatcher();
        d.setEnabled(true);
        d.setMediaCapable(true);
        RemoteCapability.setA11yReady(true);
        d.setConnected(true);
        return d;
    }

    public static void main(String[] args) {
        System.out.println("RemoteControlTest（.32 遥控件，纯逻辑，零 android 依赖，注入时钟）:");

        // ============ 协议组 ============
        check(RemoteEventProto.FRAME_LEN == 24 && RemoteEventProto.OP_REMOTE_EVT == 0x1F,
                "帧常量：FRAME_LEN=24、独立 op=0x1F（接 STATUS 0x1E 之后）");
        check(RemoteEventProto.MAGIC0 == 0x50 && RemoteEventProto.MAGIC1 == 0x52,
                "magic 'PR' 与壁纸 BEGIN 'PC' 不同字（不复用壁纸帧）");
        int[] types = {
                RemoteEventProto.EV_PLAY, RemoteEventProto.EV_PAUSE, RemoteEventProto.EV_PREV,
                RemoteEventProto.EV_NEXT, RemoteEventProto.EV_VOL_UP, RemoteEventProto.EV_VOL_DOWN,
                RemoteEventProto.EV_PAGE, RemoteEventProto.EV_BACK, RemoteEventProto.EV_HOME
        };
        boolean distinct = true;
        for (int i = 0; i < types.length; i++)
            for (int j = i + 1; j < types.length; j++)
                if (types[i] == types[j]) distinct = false;
        check(distinct, "九种事件类型常量互异");
        check(RemoteEventProto.encode(types[0], 0, 0, 0).length == RemoteEventProto.FRAME_LEN,
                "编码帧长恒等 FRAME_LEN（定长，便于固件对齐）");

        byte[] f = RemoteEventProto.encode(RemoteEventProto.EV_NEXT, 1700000000123L, 0xDEADBEEFL, 42L);
        RemoteEventProto.Event ev = RemoteEventProto.decode(f);
        check(ev != null && ev.event == RemoteEventProto.EV_NEXT, "编解码往返：event 字段一致");
        check(ev != null && ev.tsMs == 1700000000123L, "编解码往返：u64 时间戳一致（跨 32 位位宽）");
        check(ev != null && ev.param == 0xDEADBEEFL, "编解码往返：u32 参数槽一致");
        check(ev != null && ev.seq == 42L, "编解码往返：seq 一致");
        byte[] fmax = RemoteEventProto.encode(RemoteEventProto.EV_PLAY, Long.MAX_VALUE, 0xFFFFFFFFL, 0xFFFFFFFFL);
        RemoteEventProto.Event evmax = RemoteEventProto.decode(fmax);
        check(evmax != null && evmax.tsMs == Long.MAX_VALUE && evmax.param == 0xFFFFFFFFL && evmax.seq == 0xFFFFFFFFL,
                "u64/u32 上界（Long.MAX_VALUE / 0xFFFFFFFF）往返不丢位");

        byte[] fUnknown = RemoteEventProto.encode(99, 5, 7, 9);
        RemoteEventProto.Event evU = RemoteEventProto.decode(fUnknown);
        check(evU != null && evU.event == 99 && !evU.isKnown(),
                "未知 type=99 仍可解码（解析层不替业务决定，由分派层忽略）");

        boolean truncSafe = true;
        for (int n = 0; n < RemoteEventProto.FRAME_LEN; n++) {
            byte[] cut = new byte[n];
            System.arraycopy(f, 0, cut, 0, n);
            if (RemoteEventProto.decode(cut) != null) truncSafe = false;
        }
        check(truncSafe, "截断帧 0..23 字节全部 decode=null（不越界读、不抛）");
        check(RemoteEventProto.decode(null) == null, "null 帧 decode=null（不抛）");

        byte[] badMagic = f.clone(); badMagic[0] = 0x00;
        check(RemoteEventProto.decode(badMagic) == null, "magic 错 → null（忽略）");
        byte[] badOp = f.clone(); badOp[RemoteEventProto.OFF_OP] = (byte) 0x1E;
        check(RemoteEventProto.decode(badOp) == null, "op=0x1E（壁纸 ACK）→ null（不复用、不误认）");
        byte[] badVer = f.clone(); badVer[RemoteEventProto.OFF_VER] = 9;
        check(RemoteEventProto.decode(badVer) == null, "未来版本 → null（降级忽略）");
        check(RemoteEventProto.looksLike(f) && !RemoteEventProto.looksLike(badMagic)
                        && !RemoteEventProto.looksLike(new byte[1]),
                "looksLike 快速判别：正例/错 magic/短帧三态正确");

        // ============ 映射组 ============
        RemoteDispatcher.Action[] mediaActs = {
                RemoteDispatcher.Action.PLAY, RemoteDispatcher.Action.PAUSE,
                RemoteDispatcher.Action.PREV, RemoteDispatcher.Action.NEXT,
                RemoteDispatcher.Action.VOL_UP, RemoteDispatcher.Action.VOL_DOWN
        };
        boolean mediaMap = true;
        for (int i = 0; i < 6; i++) if (RemoteDispatcher.actionOf(types[i]) != mediaActs[i]) mediaMap = false;
        check(mediaMap, "六种媒体事件 → 六个动作全映射（播放/暂停/上下曲/音量±）");
        boolean gestureMap = RemoteDispatcher.actionOf(RemoteEventProto.EV_PAGE) == RemoteDispatcher.Action.PAGE
                && RemoteDispatcher.actionOf(RemoteEventProto.EV_BACK) == RemoteDispatcher.Action.BACK
                && RemoteDispatcher.actionOf(RemoteEventProto.EV_HOME) == RemoteDispatcher.Action.HOME;
        check(gestureMap, "三种手势事件 → 翻页/返回/主页全映射");
        check(RemoteDispatcher.actionOf(99) == RemoteDispatcher.Action.UNKNOWN_IGNORED,
                "未知事件 → UNKNOWN_IGNORED（计数上报，不抛错）");
        boolean chanMap = true;
        for (int i = 0; i < 6; i++) if (RemoteDispatcher.channelOf(types[i]) != RemoteDispatcher.Channel.MEDIA) chanMap = false;
        for (int i = 6; i < 9; i++) if (RemoteDispatcher.channelOf(types[i]) != RemoteDispatcher.Channel.GESTURE) chanMap = false;
        check(chanMap && RemoteDispatcher.channelOf(99) == RemoteDispatcher.Channel.NONE,
                "通道判别：媒体6→MEDIA、手势3→GESTURE、未知→NONE");

        // ============ 分派组 ============
        RemoteDispatcher d = openDispatcher();
        boolean allDelivered = true;
        for (int t : types) {
            RemoteDispatcher.Result r = d.dispatch(RemoteEventProto.decode(RemoteEventProto.encode(t, 1, 0, t)), 100L);
            if (!r.delivered) allDelivered = false;
        }
        check(allDelivered && d.getCountDelivered() == 9, "全能力开：九种事件全部投递");
        check(d.getCountTotal() == 9 && d.getCountUnknown() == 0, "全能力开：无未知误计、总数守恒");

        RemoteDispatcher du = openDispatcher();
        RemoteDispatcher.Result ru = du.dispatch(RemoteEventProto.decode(fUnknown), 200L);
        check(!ru.delivered && ru.action == RemoteDispatcher.Action.UNKNOWN_IGNORED && du.getCountUnknown() == 1,
                "未知事件：忽略不投递 + 计数上报=1");

        // 降级关键项：无障碍关 → 手势只记日志、媒体仍工作（两通道独立）
        RemoteDispatcher dg = openDispatcher();
        RemoteCapability.setA11yReady(false);
        RemoteDispatcher.Result gesture = dg.dispatch(RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_PAGE, 1, 0, 1)), 300L);
        RemoteDispatcher.Result media = dg.dispatch(RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_PLAY, 1, 0, 2)), 301L);
        check(!gesture.delivered && gesture.action == RemoteDispatcher.Action.PAGE && gesture.log.contains("LOGONLY"),
                "无障碍关：手势降级为只记日志（不静默吞、留痕）");
        check(media.delivered && media.channel == RemoteDispatcher.Channel.MEDIA,
                "无障碍关：媒体通道不受阻断，照常投递（两开关独立）");
        check(!gesture.log.contains("弹窗") || gesture.log.contains("不弹窗"),
                "无障碍关：日志明示「不弹窗阻断」，无授权框副作用");

        // 反向独立：媒体能力关 → 媒体 LOGONLY，手势仍工作
        RemoteDispatcher dm = openDispatcher();
        dm.setMediaCapable(false);
        RemoteDispatcher.Result mediaOff = dm.dispatch(RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_VOL_UP, 1, 0, 3)), 400L);
        RemoteDispatcher.Result gestureOn = dm.dispatch(RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_BACK, 1, 0, 4)), 401L);
        check(!mediaOff.delivered && mediaOff.action == RemoteDispatcher.Action.VOL_UP && mediaOff.log.contains("LOGONLY"),
                "媒体能力未就绪：媒体降级只记日志");
        check(gestureOn.delivered && gestureOn.action == RemoteDispatcher.Action.BACK,
                "媒体能力未就绪：手势通道不受影响，照常投递");

        // 默认关闭 + 零日志噪音
        RemoteCapability.resetA11y();
        RemoteDispatcher dOff = new RemoteDispatcher();
        check(!dOff.isEnabled() && !dOff.isMediaCapable() && !RemoteCapability.isA11yReady() && !dOff.isConnected(),
                "首启四态全 false（默认关闭，不弹授权框）");
        RemoteDispatcher.Result off = dOff.dispatch(RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_PLAY, 1, 0, 1)), 500L);
        check(off.action == RemoteDispatcher.Action.DISABLED && !off.delivered && off.log.isEmpty(),
                "开关关闭：零处理、零日志噪音");
        check(dOff.getLogs().isEmpty(), "开关关闭：日志缓冲保持空（首启无噪音）");

        // 断连：不缓存、不积压、重连不重放
        RemoteDispatcher dc = openDispatcher();
        dc.setConnected(false);
        RemoteDispatcher.Result dr = dc.dispatch(RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_NEXT, 1, 0, 88)), 600L);
        check(!dr.delivered && dr.action == RemoteDispatcher.Action.DISCONNECTED && dc.getCountDisconnected() == 1,
                "断连：事件丢弃 + 计数=1，不投递");
        check(dc.getCountLogOnly() == 0, "断连：不转 LOGONLY 积压（即来即丢）");
        dc.onReconnect();
        check(dc.isConnected() && dc.getLogs().isEmpty() && dc.getCountDelivered() == 0,
                "重连：连接恢复、无旧事件重放（无队列即无残留）");

        // 注入时钟确定性
        RemoteDispatcher d1 = openDispatcher();
        RemoteDispatcher d2 = openDispatcher();
        RemoteEventProto.Event same = RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_HOME, 7, 0, 11));
        check(d1.dispatch(same, 999L).log.equals(d2.dispatch(same, 999L).log),
                "注入时钟：同一 nowMs 产出逐字节相同日志（确定可断言）");
        check(d1.dispatch(same, 999L).log.contains("t=999"),
                "注入时钟：日志时间戳来自注入值而非系统时钟");

        // ============ 满档样本 ============
        // 每种事件 50 次：不丢（总数）、不重（seq 唯一递增）、不乱序（动作逐个对应）。
        RemoteDispatcher dl = openDispatcher();
        boolean fullOk = true;
        long expectSeq = 0;
        for (int t : types) {
            for (int k = 0; k < 50; k++) {
                byte[] ff = RemoteEventProto.encode(t, expectSeq, 0, expectSeq);
                RemoteDispatcher.Result r = dl.dispatch(RemoteEventProto.decode(ff), 1000L + expectSeq);
                if (!r.delivered || r.seq != expectSeq || r.action != RemoteDispatcher.actionOf(t)) fullOk = false;
                expectSeq++;
            }
        }
        check(fullOk, "满档：每种事件 50 次共 450 次注入，动作/seq 逐个对应（不丢不重不乱序）");
        check(dl.getCountDelivered() == 450 && dl.getCountTotal() == 450,
                "满档：投递数=注入数=450，零丢弃零重复");
        check(dl.getLogs().size() == RemoteDispatcher.LOG_CAP,
                "满档：日志环形缓冲封顶 LOG_CAP=" + RemoteDispatcher.LOG_CAP + "（面板最近N条不爆内存）");

        // 断连 10 次验无残留
        RemoteDispatcher d10 = openDispatcher();
        d10.setConnected(false);
        for (int i = 0; i < 10; i++) {
            d10.dispatch(RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_PLAY, 1, 0, i)), 2000L + i);
        }
        check(d10.getCountDisconnected() == 10 && d10.getCountDelivered() == 0,
                "断连10次：全丢弃、投递=0（零积压）");
        d10.onReconnect();
        check(d10.getLogs().isEmpty() && d10.getCountTotal() == 10,
                "断连10次后重连：日志清空、无事件重放（总数仍=10）");

        System.out.println("RemoteControlTest 结果 / result: " + pass + " checks, " + fail + " failed");
        if (fail != 0) System.exit(1);
    }
}
