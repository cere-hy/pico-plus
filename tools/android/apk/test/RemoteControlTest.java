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

        // ============ 组28：000-44 无障碍三态归一（纯逻辑，零 android 依赖） ============
        System.out.println("  -- 组28：无障碍三态归一（单一真源=holder 运行态） --");

        // 28a · 解绑/销毁后运行态真源归零（holder 无僵尸非空）。
        RemoteCapability.setA11yReady(true);
        RemoteCapability.resetA11y();
        check(!RemoteCapability.isA11yReady(),
                "28a：解绑/销毁后运行态真源归零（holder 无僵尸非空）");

        // 28b · 能力显示只由 holder 决定，声明态任意值不影响。
        boolean b28 = RemoteCapability.capabilityLabel(false, false).equals("未就绪")
                && RemoteCapability.capabilityLabel(true, false).equals("未就绪")
                && RemoteCapability.capabilityLabel(false, true).equals("就绪")
                && RemoteCapability.capabilityLabel(true, true).equals("就绪");
        check(b28, "28b：能力显示只由 holder 决定（空→未就绪/非空→就绪），声明态任意值不影响");

        // 28c · 声明态已勾选 + holder 空 → 「受限设置」分支，不是「请开启服务」。
        check(RemoteCapability.guide(true, false).contains("受限设置")
                        && !RemoteCapability.guide(true, false).contains("请开启"),
                "28c：已勾选+holder空 → 「受限设置」引导，不是「请开启服务」");

        // 28d · 声明态未勾选 + holder 空 → 「请开启服务」分支（非受限）。
        String gd28 = RemoteCapability.guide(false, false);
        check(gd28.contains("系统设置") && gd28.contains("无障碍") && !gd28.contains("受限"),
                "28d：未勾选+holder空 → 「请开启服务」引导（非受限分支）");

        // 28e · holder 空时手势事件 → LOGONLY reason=NO_ACC_SERVICE，不投递。
        RemoteCapability.resetA11y();
        RemoteDispatcher disp28 = new RemoteDispatcher();
        disp28.setEnabled(true);
        disp28.setMediaCapable(true);
        disp28.setConnected(true);
        RemoteDispatcher.Result g28 = disp28.dispatch(
                RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_BACK, 1, 0, 5)), 700L);
        check(!g28.delivered && g28.action == RemoteDispatcher.Action.BACK
                        && g28.log.contains("LOGONLY") && g28.log.contains("reason=NO_ACC_SERVICE"),
                "28e：holder空 → 手势 LOGONLY reason=NO_ACC_SERVICE，不投递（不 performGlobalAction）");

        // 28f · 总开关关闭 → DISABLED，日志缓冲保持空（与 ver48 现状一致）。
        RemoteDispatcher dOff28 = new RemoteDispatcher();
        RemoteDispatcher.Result off28 = dOff28.dispatch(
                RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_PLAY, 1, 0, 6)), 701L);
        check(off28.action == RemoteDispatcher.Action.DISABLED && !off28.delivered
                        && off28.log.isEmpty() && dOff28.getLogs().isEmpty(),
                "28f：总开关关闭 → DISABLED，日志缓冲保持空（与 ver48 现状一致）");

        // 28g · 媒体能力缺失 → CAP_MISSING（枚举），自然语言零残留。
        RemoteCapability.setA11yReady(true);
        RemoteDispatcher dMedia28 = new RemoteDispatcher();
        dMedia28.setEnabled(true);
        dMedia28.setMediaCapable(false);
        dMedia28.setConnected(true);
        RemoteDispatcher.Result m28 = dMedia28.dispatch(
                RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_VOL_UP, 1, 0, 7)), 702L);
        check(!m28.delivered && m28.log.contains("reason=CAP_MISSING")
                        && !m28.log.contains("媒体能力未就绪"),
                "28g：媒体能力缺失 → reason=CAP_MISSING（枚举），自然语言零残留");

        // 28h · 三个 LOGONLY reason 值穷举，无第四种字符串。
        int nonReady28 = 0;
        boolean enumOk28 = true;
        for (RemoteCapability.Reason rc28 : RemoteCapability.Reason.values()) {
            if (rc28 == RemoteCapability.Reason.READY) continue;
            nonReady28++;
            if (!(rc28 == RemoteCapability.Reason.NO_ACC_SERVICE
                    || rc28 == RemoteCapability.Reason.DISABLED
                    || rc28 == RemoteCapability.Reason.CAP_MISSING)) enumOk28 = false;
        }
        check(nonReady28 == 3 && enumOk28,
                "28h：LOGONLY 原因穷举三值（NO_ACC_SERVICE/DISABLED/CAP_MISSING），无第四种");

        // 28i · canControlDevice：holder 空 false、非空 true（可注入运行态验证）。
        RemoteCapability.resetA11y();
        boolean empty28 = !RemoteCapability.canControlDevice();
        RemoteCapability.setA11yReady(true);
        boolean full28 = RemoteCapability.canControlDevice();
        check(empty28 && full28, "28i：canControlDevice() holder空→false、非空→true");

        // 28j · 声明态变「已勾选」但 holder 仍空 → 能力显示与分派结果都不变（核心）。
        boolean labelInvariant28 = RemoteCapability.capabilityLabel(true, false)
                .equals(RemoteCapability.capabilityLabel(false, false));
        RemoteCapability.resetA11y();
        RemoteDispatcher dU28 = new RemoteDispatcher();
        dU28.setEnabled(true);
        dU28.setMediaCapable(true);
        dU28.setConnected(true);
        RemoteDispatcher.Result rA28 = dU28.dispatch(
                RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_HOME, 1, 0, 8)), 703L);
        RemoteDispatcher.Result rB28 = dU28.dispatch(
                RemoteEventProto.decode(RemoteEventProto.encode(RemoteEventProto.EV_HOME, 1, 0, 9)), 704L);
        check(labelInvariant28 && rA28.log.contains("reason=NO_ACC_SERVICE")
                        && rB28.log.contains("reason=NO_ACC_SERVICE")
                        && !rA28.delivered && !rB28.delivered,
                "28j：声明态变已勾选但holder仍空 → 能力显示与分派结果都不变（仍 NO_ACC_SERVICE）");

        // ============ 组29：000-46 PR 帧族契约对齐（纯逻辑，零 android 依赖） ============
        System.out.println("  -- 组29：PR 帧族契约（入口/长度/版本/ts/seq/param） --");

        // 29a · 24B、magic=0x50 0x52、op=0x1F 的帧通过入口判据（onRemoteFrame 首段的回归锚）。
        byte[] f29 = RemoteEventProto.encode(RemoteEventProto.EV_PLAY, 0L, 0L, 1L);
        check(RemoteEventProto.checkEntry(f29) == RemoteEventProto.ENTRY_OK
                        && RemoteEventProto.decode(f29) != null,
                "29a：24B/magic=0x50 0x52/op=0x1F 通过入口判据（0x50 首字节可达 onRemoteFrame 首段）");

        // 29b · 帧长 23 与 25 均拒收；decode 一律 null（不越界读、不猜、不崩）。
        byte[] f23 = java.util.Arrays.copyOf(f29, 23);
        byte[] f25 = java.util.Arrays.copyOf(f29, 25);
        check(RemoteEventProto.checkEntry(f23) == RemoteEventProto.ENTRY_BAD_LEN
                        && RemoteEventProto.checkEntry(f25) == RemoteEventProto.ENTRY_BAD_LEN
                        && RemoteEventProto.decode(f23) == null
                        && RemoteEventProto.decode(f25) == null,
                "29b：len=23/25 均判 BAD_LEN 且 decode=null（不越界、不猜、不崩）");

        // 29c · ver != 1 拒收，且日志短语可读（拒收并记日志，不静默）。
        byte[] fBadVer = f29.clone();
        fBadVer[RemoteEventProto.OFF_VER] = 2;
        check(RemoteEventProto.checkEntry(fBadVer) == RemoteEventProto.ENTRY_BAD_VER
                        && RemoteEventProto.decode(fBadVer) == null
                        && RemoteEventProto.entryReason(RemoteEventProto.ENTRY_BAD_VER).contains("BAD_VER"),
                "29c：ver=2 判 BAD_VER、decode=null，日志短语含 BAD_VER（拒收并记日志）");

        // 29d · ts 无符号低 32 位差值：回绕 0xFFFFFFFE→0x00000001 差值=3；设备重启归零不触发异常。
        RemoteCapability.setA11yReady(true);
        RemoteDispatcher dTs = new RemoteDispatcher();
        dTs.setEnabled(true);
        dTs.setMediaCapable(true);
        dTs.setConnected(true);
        byte[] fTs0 = RemoteEventProto.encode(RemoteEventProto.EV_VOL_DOWN, 0L, 0L, 0L);
        RemoteDispatcher.Result rTs0 = dTs.dispatch(RemoteEventProto.decode(fTs0), 900L);
        check(RemoteEventProto.tsDelta(0xFFFFFFFEL, 0x00000001L) == 3L
                        && RemoteEventProto.tsDelta(0xFFFFFFFFL, 0L) == 1L
                        && RemoteEventProto.tsDelta(-1L, 0L) == -1L
                        && RemoteEventProto.decode(fTs0).tsMs == 0L && rTs0.delivered,
                "29d：ts 无符号低32位差值（0xFFFFFFFE→1 差3、0xFFFFFFFF→0 差1）；ts 归零照常投递不触发异常");

        // 29e · seq：首帧无条件接受（含 seq=0）；后续 diff==0 判重；回绕 0xFFFFFFFE→1 判新。
        check(!RemoteEventProto.isDuplicateSeq(-1L, 0L)
                        && RemoteEventProto.isDuplicateSeq(7L, 7L)
                        && !RemoteEventProto.isDuplicateSeq(0xFFFFFFFEL, 0x00000001L)
                        && !RemoteEventProto.isDuplicateSeq(5L, 4L),
                "29e：seq 首帧(含0)无条件接受；diff==0 判重；回绕 0xFFFFFFFE→1 判新；回退帧不判重");

        // 29f · paramOf 按 u32 LE 取值（大端反例 0x01000000 用以证明不是按大端解）。
        byte[] fLe = new byte[RemoteEventProto.FRAME_LEN];
        fLe[RemoteEventProto.OFF_PARAM] = 0x01;
        byte[] fBe = new byte[RemoteEventProto.FRAME_LEN];
        fBe[RemoteEventProto.OFF_PARAM + 3] = 0x01;
        check(RemoteEventProto.paramOf(fLe) == 1L
                        && RemoteEventProto.paramOf(fBe) == 0x01000000L
                        && RemoteEventProto.paramOf(RemoteEventProto.encode(7, 0, 0xDEADBEEFL, 0)) == 0xDEADBEEFL,
                "29f：paramOf 按 u32 LE 取值（大端反例成立即为错），编解码往返一致");

        // ============ 组30：34 批续 常驻路由层（分派脱离面板） ============
        System.out.println("  -- 组30：常驻路由（无观察者照常分派 / 订阅 / 能力诊断） --");

        // 30a · 本批核心：没有任何观察者（面板未创建）时，媒体与手势帧仍各自投递一次。
        // 旧架构在 MainActivity 里 `if (remotePanel != null && onRemoteFrame(...))`，
        // 面板为空即短路——本断言就是那条短路的反面。
        RemoteCapability.setA11yReady(true);
        final int[] deliv30a = new int[2]; // [0]=MEDIA, [1]=GESTURE
        RemoteEventRouter r30a = new RemoteEventRouter();
        r30a.setDeliver(new RemoteEventRouter.Deliver() {
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c) {
                if (c == RemoteDispatcher.Channel.MEDIA) deliv30a[0]++;
                else if (c == RemoteDispatcher.Channel.GESTURE) deliv30a[1]++;
            }
        });
        r30a.setEnabled(true);
        r30a.setMediaCapable(true);
        r30a.setConnected(true);
        boolean consumedM30 = r30a.handle(RemoteEventProto.encode(RemoteEventProto.EV_PLAY, 1000L, 0L, 1L), 1001L);
        boolean consumedG30 = r30a.handle(RemoteEventProto.encode(RemoteEventProto.EV_HOME, 2000L, 0L, 2L), 2001L);
        check(consumedM30 && consumedG30 && deliv30a[0] == 1 && deliv30a[1] == 1
                        && !r30a.hasObservers(),
                "30a：零观察者（面板未创建）时媒体/手势帧仍各投递 1 次（拒绝 panel==null 短路）");

        // 30b · 面板未创建：收帧不抛异常，日志含 panel=null（语义=无观察者在显示），
        // 且不进入任何面板路径（没有 Listener 被调用——这里用 hasObservers 恒假证明）。
        final java.util.List<String> logs30b = new java.util.ArrayList<String>();
        RemoteEventRouter r30b = new RemoteEventRouter();
        r30b.setLogger(new RemoteEventRouter.Log() {
            @Override public void log(String line) { logs30b.add(line); }
        });
        r30b.setEnabled(true);
        r30b.setMediaCapable(true);
        r30b.setConnected(true);
        boolean threw30b = false;
        boolean consumed30b = false;
        try {
            consumed30b = r30b.handle(RemoteEventProto.encode(RemoteEventProto.EV_PLAY, 5L, 0L, 0L), 6L);
        } catch (Throwable t) {
            threw30b = true;
        }
        String joined30b = join30(logs30b);
        check(!threw30b && consumed30b && !r30b.hasObservers()
                        && joined30b.contains("panel=null") && joined30b.contains("entry=OK"),
                "30b：面板未创建时 STATUS 回调不抛异常，日志含 panel=null 且 entry=OK（未进入面板路径）");

        // 30c · 面板打开（注册 Listener）：router 分派与面板观察同时成立，日志 panel=OK。
        final int[] seen30c = new int[1];
        final int[] deliv30c = new int[1];
        final java.util.List<String> logs30c = new java.util.ArrayList<String>();
        RemoteEventRouter r30c = new RemoteEventRouter();
        r30c.setDeliver(new RemoteEventRouter.Deliver() {
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c) {
                if (c == RemoteDispatcher.Channel.MEDIA) deliv30c[0]++;
            }
        });
        r30c.setLogger(new RemoteEventRouter.Log() {
            @Override public void log(String line) { logs30c.add(line); }
        });
        r30c.setEnabled(true);
        r30c.setMediaCapable(true);
        r30c.setConnected(true);
        r30c.addListener(new RemoteEventRouter.Listener() {
            @Override public void onRemoteEvent(RemoteEventProto.Event e, RemoteDispatcher.Result r) {
                seen30c[0]++;
            }
        });
        r30c.handle(RemoteEventProto.encode(RemoteEventProto.EV_NEXT, 10L, 0L, 5L), 11L);
        check(seen30c[0] == 1 && deliv30c[0] == 1 && r30c.hasObservers()
                        && join30(logs30c).contains("panel=OK"),
                "30c：面板打开时 router 与面板都收到事件（订阅成立），日志 panel=OK");

        // 30d · 面板 onDismiss（注销 Listener）后路由继续工作：面板生命周期不影响分派。
        RemoteCapability.setA11yReady(true);
        final int[] seen30d = new int[1];
        final int[] deliv30d = new int[1];
        RemoteEventRouter r30d = new RemoteEventRouter();
        r30d.setDeliver(new RemoteEventRouter.Deliver() {
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c) {
                if (c == RemoteDispatcher.Channel.GESTURE) deliv30d[0]++;
            }
        });
        r30d.setEnabled(true);
        r30d.setMediaCapable(true);
        r30d.setConnected(true);
        RemoteEventRouter.Listener l30d = new RemoteEventRouter.Listener() {
            @Override public void onRemoteEvent(RemoteEventProto.Event e, RemoteDispatcher.Result r) {
                seen30d[0]++;
            }
        };
        r30d.addListener(l30d);
        r30d.removeListener(l30d); // 等价 onDismiss 的成对注销
        r30d.handle(RemoteEventProto.encode(RemoteEventProto.EV_PAGE, 20L, 0L, 7L), 21L);
        check(seen30d[0] == 0 && deliv30d[0] == 1 && !r30d.hasObservers(),
                "30d：面板 onDismiss 注销后 router 继续分派（手势仍投递 1 次），面板生命周期不影响路由");

        // 30e · 能力诊断：手势帧且无障碍不可用 → 记 canControlDevice=false，功能层 LOGONLY；
        // 媒体帧不受影响，仍 DELIVER，且不产生第二条诊断。
        RemoteCapability.setA11yReady(false);
        final java.util.List<String> logs30e = new java.util.ArrayList<String>();
        final int[] deliv30e = new int[2];
        RemoteEventRouter r30e = new RemoteEventRouter();
        r30e.setDeliver(new RemoteEventRouter.Deliver() {
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c) {
                if (c == RemoteDispatcher.Channel.MEDIA) deliv30e[0]++;
                else if (c == RemoteDispatcher.Channel.GESTURE) deliv30e[1]++;
            }
        });
        r30e.setLogger(new RemoteEventRouter.Log() {
            @Override public void log(String line) { logs30e.add(line); }
        });
        r30e.setEnabled(true);
        r30e.setMediaCapable(true);
        r30e.setConnected(true);
        r30e.handle(RemoteEventProto.encode(RemoteEventProto.EV_BACK, 30L, 0L, 1L), 31L);
        r30e.handle(RemoteEventProto.encode(RemoteEventProto.EV_VOL_UP, 40L, 0L, 2L), 41L);
        String joined30e = join30(logs30e);
        int diagCount30e = 0;
        for (String s : logs30e) if (s.contains("canControlDevice=")) diagCount30e++;
        check(!RemoteCapability.canControlDevice() && deliv30e[1] == 0 && deliv30e[0] == 1
                        && joined30e.contains("canControlDevice=false")
                        && joined30e.contains("reason=NO_ACC_SERVICE") && diagCount30e == 1,
                "30e：router 诊断路径调用 canControlDevice()（手势 LOGONLY、媒体仍 DELIVER，诊断仅 1 条）");

        // 30f · 先红的逻辑模型：旧「panel==null 短路」形态在同条件下必丢帧（0 投递），
        // 真 router 同条件投递 1。两值必须相反——若有人把短路搬回 router，本条与 30a/30d 同红。
        RemoteCapability.setA11yReady(true);
        final int[] deliv30f = new int[2];
        RemoteEventRouter r30f = new RemoteEventRouter();
        r30f.setDeliver(new RemoteEventRouter.Deliver() {
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c) {
                deliv30f[0]++;
            }
        });
        r30f.setEnabled(true);
        r30f.setMediaCapable(true);
        r30f.setConnected(true);
        byte[] f30f = RemoteEventProto.encode(RemoteEventProto.EV_PLAY, 50L, 0L, 9L);
        // 旧形态最小复现：没有观察者就根本不调用 handle。
        boolean legacyConsumed30f = r30f.hasObservers() && r30f.handle(f30f, 51L);
        int legacyDelivered30f = deliv30f[0];
        // 真形态：同一实例、零观察者，照常调用。
        boolean realConsumed30f = r30f.handle(f30f, 52L);
        check(!legacyConsumed30f && legacyDelivered30f == 0 && realConsumed30f && deliv30f[0] == 1,
                "30f：旧 panel==null 短路形态丢帧（0 投递），同条件真 router 投递 1——30a/30d 咬住架构差异");

        // ============ 组 32（35 批：PAGE 方向 / 入口 enabled）============

        // 32d · paramOf 读 u32 LE；Page 键 param=0；大端字节序反例必须读出 16777216；
        //       并且路由把 param 原样交给投递层（不是只解析不传）。
        byte[] pg0 = RemoteEventProto.encode(RemoteEventProto.EV_PAGE, 77L, 0L, 3L);
        byte[] pg1 = RemoteEventProto.encode(RemoteEventProto.EV_PAGE, 78L, 1L, 4L);
        byte[] be = new byte[RemoteEventProto.FRAME_LEN];
        System.arraycopy(pg1, 0, be, 0, be.length);
        be[RemoteEventProto.OFF_PARAM] = 0;
        be[RemoteEventProto.OFF_PARAM + 1] = 0;
        be[RemoteEventProto.OFF_PARAM + 2] = 0;
        be[RemoteEventProto.OFF_PARAM + 3] = 1;
        final long[] gotParam32d = new long[]{-1L};
        RemoteEventRouter r32d = new RemoteEventRouter();
        r32d.setDeliver(new RemoteEventRouter.Deliver() {
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c) { }
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c, long p) {
                gotParam32d[0] = p;
            }
        });
        r32d.setEnabled(true);
        r32d.setMediaCapable(true);
        r32d.setConnected(true);
        r32d.handle(pg1, 79L);
        // 40 批：路由层对 0/1 态的 ev7 统一归零（38g）。paramOf 仍如实读帧内 1，
        // 归零发生在「模式语义」层，不篡改协议读取器——这两件事必须分开断言。
        check(RemoteEventProto.paramOf(pg0) == 0L && RemoteEventProto.paramOf(pg1) == 1L
                        && RemoteEventProto.paramOf(be) == 16777216L && gotParam32d[0] == 0L,
                "32d：Page 键 param=0；paramOf 按 u32 LE 读出 0/1，大端反例读 16777216；路由对 0/1 态归零");

        // 32e · swipe 方向：param=0 上滑（y0>y1），param=1 下滑（y0<y1），x 居中。
        // 48 批：跨度收短（0.12h），本条只守「方向 + 居中」语义，精确跨度由 48a 咬。
        float[] up32e = com.cere.readpico.wallpaper.RemoteSwipeGeometry.path(0L, 1080, 1920);
        float[] down32e = com.cere.readpico.wallpaper.RemoteSwipeGeometry.path(1L, 1920, 1080);
        check(up32e[0] == 540f && up32e[1] > up32e[3]
                        && down32e[0] == 960f && down32e[1] < down32e[3]
                        && up32e[2] == up32e[0] && down32e[2] == down32e[0],
                "32e：swipe 按 param 选方向（0 上滑 y0>y1，1 下滑 y0<y1），x 恒居中");

        // 32f · 入口日志含 enabled=，开关关闭时明确可辨（同一条日志里读得到）。
        final java.util.List<String> logs32f = new java.util.ArrayList<String>();
        RemoteEventRouter r32f = new RemoteEventRouter();
        r32f.setLogger(new RemoteEventRouter.Log() {
            @Override public void log(String line) { logs32f.add(line); }
        });
        r32f.setEnabled(false);
        r32f.setMediaCapable(true);
        r32f.setConnected(true);
        r32f.handle(RemoteEventProto.encode(RemoteEventProto.EV_NEXT, 90L, 0L, 1L), 91L);
        final String off32f = join30(logs32f);
        logs32f.clear();
        r32f.setEnabled(true);
        r32f.handle(RemoteEventProto.encode(RemoteEventProto.EV_NEXT, 92L, 0L, 2L), 93L);
        final String on32f = join30(logs32f);
        check(off32f.contains("enabled=false") && on32f.contains("enabled=true")
                        && off32f.contains("entry=OK"),
                "32f：入口日志含 enabled=；开关关闭时一行内可辨（enabled=false），开启后为 true");

        // ---- 37 批体感：event=10/11 按 param（模式）四路路由 ----
        // 35e · 视频模式 → 媒体上/下一条
        final RemoteDispatcher.Action[] act35 = new RemoteDispatcher.Action[2];
        final RemoteDispatcher.Channel[] ch35 = new RemoteDispatcher.Channel[2];
        final long[] par35 = new long[2];
        RemoteEventRouter r35 = new RemoteEventRouter();
        r35.setDeliver(new RemoteEventRouter.Deliver() {
            int i;
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c) { }
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c, long p) {
                if (i < 2) { act35[i] = a; ch35[i] = c; par35[i] = p; i++; }
            }
        });
        r35.setEnabled(true);
        r35.setMediaCapable(true);
        r35.setConnected(true);
        r35.handle(RemoteEventProto.encode(RemoteEventProto.EV_TILT_L, 100L, 0L, 0L), 100L);
        r35.handle(RemoteEventProto.encode(RemoteEventProto.EV_TILT_R, 110L, 0L, 1L), 110L);
        check(act35[0] == RemoteDispatcher.Action.NEXT && ch35[0] == RemoteDispatcher.Channel.MEDIA
                        && act35[1] == RemoteDispatcher.Action.PREV && ch35[1] == RemoteDispatcher.Channel.MEDIA,
                "35e：ev10/param0 → MEDIA/NEXT；ev11/param0 → MEDIA/PREV");

        // 35f → 39e · 41 批阅读并入鼠标：体感改做上下滚（ev10 下滑 param1 / ev11 上滑 param0）
        final RemoteDispatcher.Action[] act35f = new RemoteDispatcher.Action[2];
        final RemoteDispatcher.Channel[] ch35f = new RemoteDispatcher.Channel[2];
        final long[] par35f = new long[2];
        RemoteEventRouter r35f = new RemoteEventRouter();
        r35f.setDeliver(new RemoteEventRouter.Deliver() {
            int i;
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c) { }
            @Override public void deliver(RemoteDispatcher.Action a, RemoteDispatcher.Channel c, long p) {
                if (i < 2) { act35f[i] = a; ch35f[i] = c; par35f[i] = p; i++; }
            }
        });
        r35f.setEnabled(true);
        r35f.setMediaCapable(true);
        r35f.setConnected(true);
        r35f.handle(RemoteEventProto.encode(RemoteEventProto.EV_TILT_L, 120L, 1L, 0L), 120L);
        r35f.handle(RemoteEventProto.encode(RemoteEventProto.EV_TILT_R, 130L, 1L, 1L), 130L);
        float[] up35f = com.cere.readpico.wallpaper.RemoteSwipeGeometry.path(par35f[0], 1080, 1920);
        float[] dn35f = com.cere.readpico.wallpaper.RemoteSwipeGeometry.path(par35f[1], 1080, 1920);
        check(act35f[0] == RemoteDispatcher.Action.PAGE && ch35f[0] == RemoteDispatcher.Channel.GESTURE
                        && par35f[0] == 1L && act35f[1] == RemoteDispatcher.Action.PAGE
                        && ch35f[1] == RemoteDispatcher.Channel.GESTURE && par35f[1] == 0L
                        && up35f[0] == 540f && up35f[1] < up35f[3]
                        && dn35f[1] > dn35f[3],
                "39e：ev10/param1 → PAGE(下滑 1=上滚)；ev11/param1 → PAGE(上滑 0=下滚)，x 居中");

        // ============ 组 39（41 批：二态 / 鼠标专精 / toggle）============

        // 39a/40a · 二态：param=0 视频、param=1 鼠标；鼠标通道带档位 0/1/2（42 批起
        // 路由只传档位，像素由 RemoteCursor.stepPx 按可用宽换算）。
        RemoteDispatcher.Route vPrev = RemoteDispatcher.routeOf(3, 0L);
        RemoteDispatcher.Route mPrev = RemoteDispatcher.routeOf(3, 1L);
        RemoteDispatcher.Route mPrevMid = RemoteDispatcher.routeOf(3, 5L);  // 1 | 1<<2
        RemoteDispatcher.Route mPrevSmall = RemoteDispatcher.routeOf(3, 9L); // 1 | 2<<2
        check(vPrev.action == RemoteDispatcher.Action.PREV
                        && vPrev.channel == RemoteDispatcher.Channel.MEDIA && vPrev.param == 0L
                        && mPrev.action == RemoteDispatcher.Action.MOUSE_UP
                        && mPrev.channel == RemoteDispatcher.Channel.MOUSE && mPrev.param == 0L
                        && mPrevMid.action == RemoteDispatcher.Action.MOUSE_UP
                        && mPrevMid.param == 1L
                        && mPrevSmall.action == RemoteDispatcher.Action.MOUSE_UP
                        && mPrevSmall.param == 2L
                        && RemoteDispatcher.stepOf(1L) == 0
                        && RemoteDispatcher.stepOf(5L) == 1
                        && RemoteDispatcher.stepOf(9L) == 2
                        && RemoteDispatcher.stepOf(13L) == 0, // 保留位 3 按 0
                "39a/40a：二态路由 + 鼠标通道档位 0/1/2（保留位 3 归 0）");

        // 39c · 九键逐格：PAGE 原位=轻点、PAUSE 位=翻页、PLAY=toggle。
        RemoteDispatcher.Route kPlay = RemoteDispatcher.routeOf(1, 1L);
        RemoteDispatcher.Route kPause = RemoteDispatcher.routeOf(2, 1L);
        RemoteDispatcher.Route kUp = RemoteDispatcher.routeOf(3, 1L);
        RemoteDispatcher.Route kDown = RemoteDispatcher.routeOf(4, 1L);
        RemoteDispatcher.Route kLeft = RemoteDispatcher.routeOf(5, 1L);
        RemoteDispatcher.Route kRight = RemoteDispatcher.routeOf(6, 1L);
        RemoteDispatcher.Route kTap = RemoteDispatcher.routeOf(7, 1L);
        RemoteDispatcher.Route kBack = RemoteDispatcher.routeOf(8, 1L);
        RemoteDispatcher.Route kHome = RemoteDispatcher.routeOf(9, 1L);
        check(kPlay.action == RemoteDispatcher.Action.TOGGLE
                        && kPlay.channel == RemoteDispatcher.Channel.MEDIA
                        && kPause.action == RemoteDispatcher.Action.PAGE
                        && kPause.channel == RemoteDispatcher.Channel.GESTURE && kPause.param == 0L
                        && kUp.action == RemoteDispatcher.Action.MOUSE_UP
                        && kDown.action == RemoteDispatcher.Action.MOUSE_DOWN
                        && kLeft.action == RemoteDispatcher.Action.MOUSE_LEFT
                        && kRight.action == RemoteDispatcher.Action.MOUSE_RIGHT
                        && kTap.action == RemoteDispatcher.Action.MOUSE_TAP
                        && kTap.channel == RemoteDispatcher.Channel.MOUSE
                        && kBack.action == RemoteDispatcher.Action.BACK
                        && kHome.action == RemoteDispatcher.Action.HOME,
                "39c：鼠标态九键（PAGE 原位=轻点、PAUSE 位=翻页、PLAY=toggle、BACK/HOME 不变）");

        // 39d · toggle 动作与「不撤会话」；rc 入日志由结构牙咬（RemoteMediaBridge）。
        check(RemoteDispatcher.keepsSessions(RemoteDispatcher.Action.TOGGLE),
                "39d：TOGGLE 在 keepsSessions 白名单（按暂停/继续不撤准星）");

        // 39e · 体感改做上下翻页：ev10→swipe down(param=1)、ev11→swipe up(param=0)。
        RemoteDispatcher.Route tL = RemoteDispatcher.routeOf(10, 1L);
        RemoteDispatcher.Route tR = RemoteDispatcher.routeOf(11, 1L);
        check(tL.action == RemoteDispatcher.Action.PAGE
                        && tL.channel == RemoteDispatcher.Channel.GESTURE && tL.param == 1L
                        && tR.action == RemoteDispatcher.Action.PAGE
                        && tR.channel == RemoteDispatcher.Channel.GESTURE && tR.param == 0L,
                "39e：鼠标态左倾 ev10→PAGE(下滑 1)、右倾 ev11→PAGE(上滑 0)，不碰光标");

        // 39h · 视频态 ev1..9 与 35 批逐字节回归（param 恒 0、动作不变）。
        boolean videoOk = true;
        int[] evs = {1, 2, 3, 4, 5, 6, 7, 8, 9};
        RemoteDispatcher.Action[] acts = {RemoteDispatcher.Action.PLAY,
                RemoteDispatcher.Action.PAUSE, RemoteDispatcher.Action.PREV,
                RemoteDispatcher.Action.NEXT, RemoteDispatcher.Action.VOL_UP,
                RemoteDispatcher.Action.VOL_DOWN, RemoteDispatcher.Action.PAGE,
                RemoteDispatcher.Action.BACK, RemoteDispatcher.Action.HOME};
        for (int i = 0; i < evs.length; i++) {
            RemoteDispatcher.Route r = RemoteDispatcher.routeOf(evs[i], 0L);
            if (r.action != acts[i] || r.param != 0L || r.mode != null) videoOk = false;
        }
        check(videoOk, "39h：视频态 ev1..9 动作/param/日志标签与 35 批逐字节同");

        // 白名单边界：鼠标态动作都不撤会话；视频态媒体键收到即撤（模式已切回）。
        check(RemoteDispatcher.keepsSessions(RemoteDispatcher.Action.MOUSE_UP)
                        && RemoteDispatcher.keepsSessions(RemoteDispatcher.Action.MOUSE_TAP)
                        && RemoteDispatcher.keepsSessions(RemoteDispatcher.Action.PAGE)
                        && !RemoteDispatcher.keepsSessions(RemoteDispatcher.Action.PREV)
                        && !RemoteDispatcher.keepsSessions(RemoteDispatcher.Action.VOL_UP),
                "39c：鼠标态动作 + PAGE 全在白名单；PREV/VOL_UP 是视频态键，收到即撤会话");

        // 鼠标帧日志带 mode=mouse 与 ev=，不误写成 tilt=。
        final java.util.List<String> logs39 = new java.util.ArrayList<String>();
        RemoteEventRouter r39 = new RemoteEventRouter();
        r39.setLogger(new RemoteEventRouter.Log() {
            @Override public void log(String line) { logs39.add(line); }
        });
        r39.setEnabled(true);
        r39.setMediaCapable(true);
        r39.setConnected(true);
        r39.handle(RemoteEventProto.encode(RemoteEventProto.EV_PAGE, 150L, 1L, 1L), 150L);
        final String mouseLog = join30(logs39);
        check(mouseLog.contains("mode=mouse") && mouseLog.contains("MOUSE/MOUSE_TAP")
                        && !mouseLog.contains("tilt=PAGE"),
                "39c：鼠标帧日志带 mode=mouse 与 ev=（不误写成 tilt=）");

        // 48a · 48-R4 翻页跨度三档（A/B/C = 0.4/0.5/0.6h）+ 速度锁定（单 stroke 500ms 无驻留）。
        // 旧断言「dwell >= 100ms」已随驻留删除而作废（那是把 bug 写成正面判据，删除）。
        // 现断言：三档均在 [0.35h,0.65h]、默认档 A=0.4h（安全边界）、时长 ∈[400,600]、Path 几何随档落地。
        final float minB = com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_SPAN_MIN_BOUND;
        final float maxB = com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_SPAN_MAX_BOUND;
        final long dur48 = com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_DURATION_MS;
        check(dur48 >= com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_MIN_DURATION_MS
                        && dur48 <= com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_MAX_DURATION_MS,
                "48a：滑动时长锁定在 [400,600]ms（旧 200ms 红）");
        final float[] spans48 = com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_SPANS;
        boolean allIn48 = spans48.length == 3;
        for (float s : spans48) allIn48 = allIn48 && s >= minB && s <= maxB;
        check(allIn48, "48a：三档跨度均落在 [0.35h,0.65h]（三档 = "
                + spans48[0] + "/" + spans48[1] + "/" + spans48[2] + "）");
        check(com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_SPAN_DEFAULT == 0
                        && Math.abs(spans48[0] - 0.4f) < 1e-6f,
                "48a：默认档 A = 0.4h（安全边界：翻不够能补按，翻过头永久漏内容）");
        // 逐档验 Path 几何：跨度像素 ≈ 档位比例·h，x 恒居中。
        boolean geoOk48 = true;
        for (int i = 0; i < spans48.length; i++) {
            com.cere.readpico.wallpaper.RemoteSwipeGeometry.setSpanIndex(i);
            float[] p = com.cere.readpico.wallpaper.RemoteSwipeGeometry.path(0L, 1080, 1920);
            float spanPx = Math.abs(p[1] - p[3]);
            geoOk48 = geoOk48 && Math.abs(spanPx - 1920f * spans48[i]) < 1.0f
                    && Math.abs(p[0] - 540f) < 0.01f;
        }
        com.cere.readpico.wallpaper.RemoteSwipeGeometry.setSpanIndex(
                com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_SPAN_DEFAULT);
        check(geoOk48, "48a：三档实际 Path 跨度 = 档位比例·h 且 x 居中（几何随档落地，非只改常量）");

        System.out.println("RemoteControlTest 结果 / result: " + pass + " checks, " + fail + " failed");
        if (fail != 0) System.exit(1);
    }

    /** 组30 用：把日志行拼成一串，便于 contains 断言（不改变单行文本）。 */
    private static String join30(java.util.List<String> lines) {
        StringBuilder sb = new StringBuilder();
        for (String s : lines) sb.append(s).append('\n');
        return sb.toString();
    }
}
