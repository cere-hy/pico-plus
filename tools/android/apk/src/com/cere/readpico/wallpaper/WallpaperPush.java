/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：32批「天气/待办壁纸」推送会话层。
 *
 * 职责边界（重要）：
 *   1) 本类只做「会话层」——解析 0x18 能力帧、判定今天是否该推、按既有分帧通道
 *      发 type=5 的 PNG、等 0x1E 落盘 ACK 对账、失败分类记账。
 *   2) 本类**不持有 BluetoothGatt**，不碰 BLE 细节。所有写特征/等状态/探活都通过
 *      注入的 Transport 接口完成，由 MainActivity 实现，避免改动既有老代码。
 *   3) PNG 渲染由外部（WallpaperRenderer）完成，本类拿到的是已渲染好的 byte[]。
 *
 * 失败分类（修订令 A/B/C）：
 *   A REJECTED  —— 设备回 ST_ERR(0x13) 或明确拒绝 → 永久 unsupported。
 *   B TRANSPORT —— 写 GATT 失败/断连 → 不改能力状态，同日跳过、次日再试。
 *   C NO_REPLY  —— 数据发完、连接还在，但既无 ACK 也无 ERR（超时）→ 累计存疑。
 *
 * 失败后一律 abort：清会话标记 / 由 Transport 侧清队列 / 解除 0x1E 等待，
 * **保持连接不断**，并回调 onAbort() 让 MainActivity 恢复 STATUS 监听 + 探活。
 */
package com.cere.readpico.wallpaper;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONException;
import org.json.JSONObject;

import java.util.Arrays;

import dev.readpico.push.PushProto;

public final class WallpaperPush {

    /* ---- STATUS opcode（与 PushProto / push_proto.h 一字不差，本类只登记需要等待的） ---- */
    public static final int ST_READY = 0x10;
    public static final int ST_RESUME = 0x11;
    public static final int ST_ERR = 0x13;
    public static final int ST_WALL_ACK = 0x1E;

    /** 壁纸正文类型：PNG 字节。固件 push_proto.h PUSH_TYPE_WALLPAPER=5。 */
    public static final int PUSH_TYPE_WALLPAPER = 5;

    /**
     * .31 协议分派基础结构（000-40A 二）：委托给零依赖的 WallpaperProtoPolicy，
     * 便于宿主单测直接加载（本类依赖 org.json，宿主机不可直接引用）。
     */
    public static WallpaperProtoPolicy.AckKind ackKindForCaps(long capsBits, int capsLen) {
        return WallpaperProtoPolicy.ackKindForCaps(capsBits, capsLen);
    }

    /**
     * 壁纸协议版本号：.30 起用于日志 PUSH_OUT ... proto=W1（帧版本核对读数）。
     * .31 修正：不再写进 BEGIN 帧 title 槽（EEGO 把该槽当标题显示），跨设备版本校验暂时失效，
     * 等 000-39 定出正式版本字段再补回。本常量仅日志用途。
     */
    public static final String WALLPAPER_PROTO = "W1";
    /** BEGIN 帧 title 槽起始字节偏移（83B 帧：magic2+op+ver+type+token2+total4+crc4+sid4=19）。 */
    public static final int TITLE_OFFSET = 19;

    /** 全链超时（毫秒）：从 BEGIN 到最终 ACK/ERR 的一次推送总预算。 */
    public static final long TIMEOUT_MS = 20000L;
    /** 单帧写失败重试次数（不含首次）：首次 + 最多 2 次重试 = 最多 3 次写。 */
    public static final int MAX_WRITE_RETRY = 2;

    /** SharedPreferences 文件名与键前缀。 */
    public static final String SP_NAME = "wallpaper";
    private static final String KEY_SUCCESS = "last_success_";   // 旧键（仅迁移兼容读，不再写）
    private static final String KEY_DEDUP = "last_triplet_";     // P1 三元组键（date|ver|fp）
    private static final String KEY_CAP = "cap_";

    /**
     * BEGIN 的 title 槽：.30 曾放 W1（偏移19），但那是缺陷——EEGO push_proto.c:85-89
     * 把该槽当文档标题读出来显示，W1 会污染标题栏。pico begin_check 不读 title 才没暴露。
     * .31 修正（000-40A）：title 槽恢复为空（帧 offset19 起全零），版本只保留在日志
     * PUSH_OUT ... proto=W1，不进帧。跨设备版本校验能力暂时失效，等 000-39 定正式字段再补。
     */
    private static final String WALLPAPER_TITLE = "";

    /**
     * BLE 传输通道：由 MainActivity 实现并注入，本类只依赖这 4 个原语。
     * 实现约定：返回帧须为已过滤的匹配状态帧，超时返回 null。
     */
    public interface Transport {
        /** 写 CTRL 特征（BEGIN / END），返回是否写入成功（ATT 层回执）。 */
        boolean writeCtrl(byte[] b);
        /** 写 DATA 特征（分片），返回是否写入成功。 */
        boolean writeData(byte[] b);
        /**
         * 等待下列 wanted 中任一 STATUS opcode；在 timeoutMs 内返回首个匹配帧
         * （含 op 首字节），超时返回 null。实现方需在本类 onAbort() 后恢复常规监听。
         */
        byte[] waitStatus(int[] wanted, long timeoutMs);
        /** 当前 GATT 是否仍连接——用于区分「传输断」B 与「无回应」C。 */
        boolean isConnected();
    }

    /** 推送结果回调。 */
    public interface Callback {
        /** 收到 0x1E 且 session_id 对账一致；成功标记与能力记忆已落盘。 */
        void onSuccess();
        /** 任一步失败；kind 为分类结果。负责 UI 提示/分类展示。 */
        void onFailed(DeviceCapMemory.Failure kind);
        /**
         * 会话已拆干净（清会话/清队列/解除 0x1E 等待，连接保持）。
         * 负责恢复 STATUS 监听 + 探活。所有失败都会在 onFailed 之后收到本回调。
         */
        void onAbort();
    }

    private final SharedPreferences sp;
    private final Object lock = new Object();

    private Transport transport;

    /* ---- 0x18 能力帧解析结果（每次 onCaps 先清空再写，防多设备读到上一台残值） ---- */
    private int devCapsLen = -1;      // 0x18 实际字节数；未收到 = -1
    private long devCapsBits = 0L;    // bit 位图 u32
    private int devWidth = 0;         // 屏宽 u16
    private int devHeight = 0;        // 屏高 u16
    private int devDepth = -1;        // 灰阶级数；-1=未收到 0x18 depth（39A-5 显式未知，0 是合法灰阶读数）
    private boolean supportWallpaperPush = false;
    private int curToken = 0;         // BEGIN token，取广播名后缀（固件 begin_check 要校验）
    private String curDeviceName = "";// 000-39A：当前设备名，供 ACK 策略按 pico/eego 分派

    /* ---- 当前推送目标上下文（由 shouldAutoPush / setTarget 落定，供 push 记账用） ---- */
    private String curMac = "";
    private String curDate = "";
    private String curApkVer = "";
    private String curFwVer = "";
    private String curDedupKey = "";   // 当前推送的三元组键（P1），成功时落盘

    /* ---- 会话状态 ---- */
    private volatile boolean sessionActive = false;

    public WallpaperPush(Context context) {
        this(context, null);
    }

    public WallpaperPush(Context context, Transport transport) {
        if (context == null) throw new IllegalArgumentException("context==null");
        this.sp = context.getApplicationContext()
                .getSharedPreferences(SP_NAME, Context.MODE_PRIVATE);
        this.transport = transport;
    }

    public void setTransport(Transport transport) { this.transport = transport; }
    public Transport getTransport() { return transport; }

    /* ==================== 一、能力帧 ==================== */

    /**
     * 设备连接后主动上报的 0x18 能力帧入口。
     *
     * 解析顺序**钉死**：先清旧值 → 记 caps 与扩展区 → 再过 DeviceKind 总闸。
     * 「先记 caps、后 gate」是多设备安全的关键：绝不把上一台的宽高/位图留给这一台。
     *
     * @param deviceName 广播名（PicoPush-XXXX / eego-XXXX / 其它）
     * @param capsFrame  完整 STATUS 帧（[0]=0x18）
     */
    public synchronized void onCaps(String deviceName, byte[] capsFrame) {
        // 先清旧值（含上一台的 token）
        devCapsLen = -1;
        devCapsBits = 0L;
        devWidth = 0;
        devHeight = 0;
        devDepth = -1;   // 39A-5：先复位为「未知」，只有收到 10B 扩展帧才覆盖为真实读数
        supportWallpaperPush = false;
        curDeviceName = deviceName == null ? "" : deviceName;
        Integer t = DeviceKind.tokenFromName(deviceName);
        curToken = t == null ? 0 : t.intValue();

        // 先记 caps
        if (capsFrame != null) {
            devCapsLen = capsFrame.length;
            if (capsFrame.length >= 5 && (capsFrame[0] & 0xFF) == PushProto.ST_CAPS) {
                devCapsBits = readU32LE(capsFrame, 1);
                // 只有恰好 10B（且带 bit5）才读扩展区；5B 旧帧宽高保持 0、depth 保持 -1（未声明）。
                // 39A-5：depth 经 WallpaperDiag.depthFromCaps 单一口径解析，与 D1 cap 日志同源。
                if (capsFrame.length == 10) {
                    devWidth = readU16LE(capsFrame, 5);
                    devHeight = readU16LE(capsFrame, 7);
                    devDepth = WallpaperDiag.depthFromCaps(capsFrame);
                }
            }
        }

        // 后 gate：名字 + bit5 + 帧长10 三条件，缺一不可
        supportWallpaperPush = DeviceKind.supportWallpaperPush(
                deviceName,
                (capsFrame != null && capsFrame.length >= 5
                        && (capsFrame[0] & 0xFF) == PushProto.ST_CAPS) ? devCapsLen : -1,
                devCapsBits);
    }

    public synchronized boolean isSupportWallpaperPush() { return supportWallpaperPush; }
    public synchronized int getDevCapsLen() { return devCapsLen; }
    public synchronized long getDevCapsBits() { return devCapsBits; }
    /** 供 WallpaperRenderer 使用的设备上报分辨率/色深。 */
    public synchronized int getDevWidth() { return devWidth; }
    public synchronized int getDevHeight() { return devHeight; }
    public synchronized int getDevDepth() { return devDepth; }
    public synchronized int getCurToken() { return curToken; }

    /* ==================== 二、今天是否该推 ==================== */

    /**
     * 落定当前推送目标，并把 MAC/日期/版本记入内部上下文（供 push 成功失败记账）。
     * shouldAutoPush 与手动路径都走这里。
     */
    public synchronized void setTarget(String mac, String date, String apkVer, String fwVer) {
        curMac = mac == null ? "" : mac;
        curDate = date == null ? "" : date;
        curApkVer = apkVer == null ? "" : apkVer;
        curFwVer = fwVer == null ? "" : fwVer;
    }

    /**
     * 判断今天是否该自动推。规则（按优先级）：
     *   ① 成功过当天（SP 标记）→ false；
     *   ② 版本变化 → 记录自动回退 unknown 后继续判定；
     *   ③ unsupported 状态 → false；
     *   ④ B 类同日已试过 → false（次日再试）；
     *   ⑤ 其余 → true。
     */
    public synchronized boolean shouldAutoPush(String mac, String date, String apkVer, String fwVer) {
        setTarget(mac, date, apkVer, fwVer);
        if (mac == null || mac.isEmpty()) return false;

        DeviceCapMemory.Record r = loadRecord(mac);
        DeviceCapMemory.applyVersions(r, apkVer, fwVer);
        saveRecord(mac, r); // 版本落定（或回退）立即持久化

        if (r.state == DeviceCapMemory.State.UNSUPPORTED) return false;
        // P1：「当天成功过就不推」已升级为三元组判定，见 shouldRegenerate()（渲染后、拿得到 PNG 指纹时调用）。
        // 旧键 last_success_ 只在 shouldRegenerate 里兼容读一次，不在此处挡路，避免残留旧键挡住升级后的重推。

        boolean sameDay = date != null && date.equals(r.lastDate);
        return !DeviceCapMemory.skipTransportRetryToday(r, sameDay);
    }

    /**
     * P1+P2：渲染完成后判定是否（重新）推送。
     * 三元组键 = date|rendererVersion|sha8(png)；任一项变化即需重推。
     * 39A-5：中段由 versionCode 改为 rendererVersion 常量——只在渲染链真改时 bump，
     *        纯日志/文案升级（versionCode 变、渲染不变）不再触发次日重推。
     *        诊断行 ver= 仍用真实 versionCode，两者语义分离，互不影响。
     * force=true（P2 测试/手动入口）跳过全部去重，强制重生成。
     * 兼容迁移：若旧键 last_success_{mac}_{date} 在位且新键为空，按「当天已推」处理一次，
     * 但 succeed() 会把旧键删除、写入新键，确保旧键不残留挡路。
     */
    public synchronized boolean shouldRegenerate(String mac, String date, int versionCode,
                                                  String contentFp, boolean force) {
        if (mac == null || mac.isEmpty()) return false;
        final int rendererVersion = PushDedup.RENDERER_VERSION;
        if (force) {
            curDedupKey = PushDedup.buildKey(date, rendererVersion, contentFp);
            return true;
        }
        String lastKey = sp.getString(KEY_DEDUP + mac, "");
        // 旧键兼容：仅当新键从未写过、且旧键显示当天成功过时，用合成键挡一次（版本/内容按当前值）。
        if (lastKey.isEmpty() && sp.getBoolean(KEY_SUCCESS + mac + "_" + date, false)) {
            return false;
        }
        boolean need = PushDedup.needPush(lastKey,
                PushDedup.buildKey(date, rendererVersion, contentFp), false);
        if (need) curDedupKey = PushDedup.buildKey(date, rendererVersion, contentFp);
        return need;
    }

    /** P3：诊断行入口（由 Coordinator 在生成链三处调用）。 */
    public static String diag(String stage, long ts, int bytes, int versionCode, String pngSha8) {
        return PushDedup.formatDiag(stage, ts, bytes, versionCode, pngSha8);
    }

    /** .30：PUSH_OUT 专用诊断，追加 proto=W1 供帧版本核对。 */
    public static String diagPushOut(long ts, int bytes, int versionCode, String pngSha8) {
        return PushDedup.formatPushOut("PUSH_OUT", ts, bytes, versionCode, pngSha8, WALLPAPER_PROTO);
    }

    /** 手动重置某 MAC 的能力记忆（回到 unknown，下次连接重新探测）。 */
    public synchronized void resetCapability(String mac) {
        if (mac == null || mac.isEmpty()) return;
        DeviceCapMemory.Record r = loadRecord(mac);
        DeviceCapMemory.reset(r);
        saveRecord(mac, r);
    }

    /** 读取某 MAC 的能力记录副本（UI 展示用；修改后请调用 saveCapability）。 */
    public synchronized DeviceCapMemory.Record getCapability(String mac) {
        return mac == null || mac.isEmpty() ? DeviceCapMemory.fresh() : loadRecord(mac);
    }

    /** 把外部修改过的记录写回 SP（配合 getCapability 使用）。 */
    public synchronized void saveCapability(String mac, DeviceCapMemory.Record r) {
        saveRecord(mac, r);
    }

    /* ==================== 三、推送会话 ==================== */

    /**
     * 走既有分帧通道发一帧 type=5 的 PNG。
     * BEGIN → 等 READY/RESUME → DATA 分片 → END → 等 0x1E ACK/0x13 ERR。
     *
     * @param png          已渲染好的 PNG 字节
     * @param sessionId4LE 会话号 u32 LE（4 字节），与 ACK body 对账用
     * @param cb           结果回调
     */
    public void push(byte[] png, byte[] sessionId4LE, Callback cb) {
        if (cb == null) return;

        // 本地入参非法：无法发给设备，按 A 类记一次并走同一套 abort 收尾
        if (transport == null || png == null || png.length == 0
                || sessionId4LE == null || sessionId4LE.length < 4
                || png.length > PushProto.TOTAL_MAX) {
            fail(DeviceCapMemory.Failure.REJECTED, cb);
            return;
        }
        synchronized (lock) {
            if (sessionActive) {
                // 已有会话在跑：不重复发帧，直接让对端恢复监听
                safeAbort(cb);
                return;
            }
            sessionActive = true;
        }

        try {
            doSession(png, sessionId4LE, cb);
        } finally {
            synchronized (lock) {
                sessionActive = false; // 无论成功失败，会话标记必清
            }
        }
    }

    /** 带明确目标上下文的便捷重载（等价于先 setTarget 再 push）。 */
    public void push(byte[] png, byte[] sessionId4LE, String mac, String date,
                     String apkVer, String fwVer, Callback cb) {
        setTarget(mac, date, apkVer, fwVer);
        push(png, sessionId4LE, cb);
    }

    private void doSession(byte[] png, byte[] sid, Callback cb) {
        final long deadline = System.currentTimeMillis() + TIMEOUT_MS;
        final long sessionId = readU32LE(sid, 0);
        final long crcU = PushProto.crc32(png) & 0xFFFFFFFFL; // Java int 转无符号 u32
        final int total = png.length;

        // 1) BEGIN（83B，复用 PushProto 编码，不自写帧）
        byte[] begin = PushProto.encodeBegin(total, crcU, sessionId, curToken,
                PUSH_TYPE_WALLPAPER, WALLPAPER_TITLE);
        if (!writeWithRetry(begin, true)) {
            fail(DeviceCapMemory.Failure.TRANSPORT, cb);
            return;
        }

        // 2) 等设备 READY / RESUME（同时挂 ERR / ACK，避免漏收）
        byte[] st = waitFor(new int[]{ST_READY, ST_RESUME, ST_ERR, ST_WALL_ACK}, deadline, cb);
        if (st == null) return; // waitFor 内部已完成 fail + 回调

        int op = PushProto.statusOp(st);
        if (op == ST_ERR) { fail(DeviceCapMemory.Failure.REJECTED, cb); return; }
        if (op == ST_WALL_ACK) {
            if (ackMatches(st, sessionId)) succeed(cb);
            else fail(DeviceCapMemory.Failure.NO_REPLY, cb); // 早到但对账不一致
            return;
        }

        // RESUME：从设备 .part 已落盘偏移继续，seq 一并对齐
        int startOffset = 0;
        int seq = 0;
        if (op == ST_RESUME) {
            long off = PushProto.resumeOffset(st);
            startOffset = off < 0 ? 0 : (off > total ? total : (int) off);
            long ns = PushProto.resumeNextSeq(st);
            seq = ns >= 0 ? (int) ns : startOffset / PushProto.DATA_PAYLOAD_MAX;
        }

        // 3) DATA 分片（每片头 seq u16 + len u8，载荷上限见 PushProto）
        int pos = startOffset;
        while (pos < total) {
            if (System.currentTimeMillis() >= deadline) {
                failTimeout(cb); // 全链超时：连接还在=C，已断=B
                return;
            }
            int len = Math.min(PushProto.DATA_PAYLOAD_MAX, total - pos);
            byte[] payload = Arrays.copyOfRange(png, pos, pos + len);
            byte[] data = PushProto.encodeData(seq, payload);
            if (!writeWithRetry(data, false)) {
                fail(DeviceCapMemory.Failure.TRANSPORT, cb); // 写失败属传输类 B
                return;
            }
            pos += len;
            seq++;
        }

        // 4) END（CTRL 4B 裸帧，复用 PushProto）
        byte[] end = PushProto.encodeCtrl(PushProto.OP_END);
        if (!writeWithRetry(end, true)) {
            fail(DeviceCapMemory.Failure.TRANSPORT, cb);
            return;
        }

        // 5) 等最终 ACK / ERR——000-39A：按设备分派 ACK 等待策略。
        // pico → 等 0x1E + session_id 对账（既有链路，保留不删）；
        // eego → 等 ST_DONE(0x12)/ST_ERR(0x13)，不依赖 session_id、不占 0x1E。
        // 严格串行由本类 sessionActive 保证：单张在途，收到 STATUS 或超时才发下一张。
        WallpaperProtoPolicy.AckKind ackKind = WallpaperProtoPolicy.ackKindForDevice(
                curDeviceName, devCapsBits, devCapsLen);
        final int ST_DONE = 0x12;
        int[] finalWanted = ackKind == WallpaperProtoPolicy.AckKind.PICO_0x1E
                ? new int[]{ST_WALL_ACK, ST_ERR, ST_READY, ST_RESUME}
                : new int[]{ST_DONE, ST_ERR, ST_READY, ST_RESUME}; // STATUS_FRAME：DONE/ERR，不含 0x1E
        st = waitFor(finalWanted, deadline, cb);
        if (st == null) return;
        op = PushProto.statusOp(st);
        if (op == ST_ERR) { fail(DeviceCapMemory.Failure.REJECTED, cb); return; }
        if (op == ST_DONE) {
            // STATUS 型 DONE：按 opcode 命中即成功，不读 body、不校验 session_id。
            // 固件 DONE body 的 1B 结果码当前不被 APK 消费（跨端已确认可补字节）。
            succeed(cb);
            return;
        }
        if (op == ST_WALL_ACK) {
            if (ackMatches(st, sessionId)) succeed(cb);
            else fail(DeviceCapMemory.Failure.NO_REPLY, cb);
            return;
        }
        // 数据发完后又来 READY/RESUME：协议异常，按 C（连接还在但没给结论）
        fail(DeviceCapMemory.Failure.NO_REPLY, cb);
    }

    /** 单帧写：首次 + 最多 MAX_WRITE_RETRY 次重试。 */
    private boolean writeWithRetry(byte[] b, boolean ctrl) {
        for (int i = 0; i <= MAX_WRITE_RETRY; i++) {
            boolean ok = ctrl ? transport.writeCtrl(b) : transport.writeData(b);
            if (ok) return true;
        }
        return false;
    }

    /** 等状态：返回 null 时已按「连接断=B / 仍在=C」完成分类与回调。 */
    private byte[] waitFor(int[] wanted, long deadline, Callback cb) {
        long remain = deadline - System.currentTimeMillis();
        if (remain <= 0) {
            failTimeout(cb);
            return null;
        }
        byte[] st;
        try {
            st = transport.waitStatus(wanted, remain);
        } catch (Throwable ignored) {
            st = null;
        }
        if (st == null) failTimeout(cb); // 等空：连接还在=C，已断=B
        return st;
    }

    /** 超时分类：连接仍在但无结论 → C；连接已断 → B。 */
    private void failTimeout(Callback cb) {
        fail(transport != null && transport.isConnected()
                ? DeviceCapMemory.Failure.NO_REPLY
                : DeviceCapMemory.Failure.TRANSPORT, cb);
    }

    /** ACK body 前 4B 是 session_id u32 LE，必须与 BEGIN 一致才算落盘成功。 */
    private static boolean ackMatches(byte[] frame, long sessionId) {
        byte[] body = PushProto.statusBody(frame);
        if (body.length < 4) return false;
        return readU32LE(body, 0) == (sessionId & 0xFFFFFFFFL);
    }

    /* ==================== 四、失败 / 成功收尾 ==================== */

    /** 统一失败收尾：记账 → 拆会话 → onFailed(kind) → onAbort()。 */
    private void fail(DeviceCapMemory.Failure kind, Callback cb) {
        synchronized (lock) {
            sessionActive = false;
        }
        String mac = curMac;
        String date = curDate;
        if (mac != null && !mac.isEmpty()) {
            DeviceCapMemory.Record r = loadRecord(mac);
            boolean sameDay = date != null && !date.isEmpty() && date.equals(r.lastDate);
            DeviceCapMemory.onFailure(r, kind, date, sameDay);
            saveRecord(mac, r);
        }
        // 注意：保持 GATT 连接不断；队列与 0x1E 等待由 Transport 侧在 onAbort 里清
        safeFailed(cb, kind);
        safeAbort(cb);
    }

    /** 统一成功收尾：能力记忆 → P1 三元组成功键（同轮删旧键）→ onSuccess()。 */
    private void succeed(Callback cb) {
        synchronized (lock) {
            sessionActive = false;
        }
        String mac = curMac;
        String date = curDate;
        if (mac != null && !mac.isEmpty()) {
            DeviceCapMemory.Record r = loadRecord(mac);
            DeviceCapMemory.onSuccess(r, date);
            saveRecord(mac, r);
            // P1：写新三元组键 + 删旧日期键，同一 edit().apply() 完成，避免旧键残留继续挡路。
            String key = curDedupKey.isEmpty()
                    ? PushDedup.buildKey(date, PushDedup.RENDERER_VERSION, "") : curDedupKey;
            sp.edit()
                    .putString(KEY_DEDUP + mac, key)
                    .remove(KEY_SUCCESS + mac + "_" + date)
                    .apply();
        }
        try { cb.onSuccess(); } catch (Throwable ignored) {}
    }

    private static void safeFailed(Callback cb, DeviceCapMemory.Failure kind) {
        try { cb.onFailed(kind); } catch (Throwable ignored) {}
    }
    private static void safeAbort(Callback cb) {
        try { cb.onAbort(); } catch (Throwable ignored) {}
    }

    /* ==================== 五、SP 持久化（cap_ 记录用 org.json 简单序列化） ==================== */

    private DeviceCapMemory.Record loadRecord(String mac) {
        String json = sp.getString(KEY_CAP + mac, null);
        if (json == null) return DeviceCapMemory.fresh();
        try {
            JSONObject o = new JSONObject(json);
            DeviceCapMemory.Record r = new DeviceCapMemory.Record();
            r.state = parseEnum(DeviceCapMemory.State.class,
                    o.optString("state", "UNKNOWN"), DeviceCapMemory.State.UNKNOWN);
            r.attempts = o.optInt("attempts", 0);
            r.failKind = parseEnum(DeviceCapMemory.FailKind.class,
                    o.optString("failKind", "NONE"), DeviceCapMemory.FailKind.NONE);
            r.lastDate = o.optString("lastDate", "");
            r.resetAt = o.optLong("resetAt", 0L);
            r.apkVersion = o.optString("apkVersion", "");
            r.fwVersion = o.optString("fwVersion", "");
            return r;
        } catch (JSONException | RuntimeException e) {
            return DeviceCapMemory.fresh();
        }
    }

    private void saveRecord(String mac, DeviceCapMemory.Record r) {
        if (mac == null || mac.isEmpty() || r == null) return;
        try {
            JSONObject o = new JSONObject();
            o.put("state", r.state.name());
            o.put("attempts", r.attempts);
            o.put("failKind", r.failKind.name());
            o.put("lastDate", r.lastDate == null ? "" : r.lastDate);
            o.put("resetAt", r.resetAt);
            o.put("apkVersion", r.apkVersion == null ? "" : r.apkVersion);
            o.put("fwVersion", r.fwVersion == null ? "" : r.fwVersion);
            sp.edit().putString(KEY_CAP + mac, o.toString()).apply();
        } catch (JSONException ignored) {
            // 序列化失败不阻断推送
        }
    }

    private static <E extends Enum<E>> E parseEnum(Class<E> type, String name, E fallback) {
        try { return Enum.valueOf(type, name); } catch (RuntimeException e) { return fallback; }
    }

    /* ==================== 六、小工具：小端解析（PushProto 的 getU16/getU32 是 private） ==================== */

    private static int readU16LE(byte[] b, int off) {
        return (b[off] & 0xFF) | ((b[off + 1] & 0xFF) << 8);
    }

    private static long readU32LE(byte[] b, int off) {
        return ((long) (b[off] & 0xFF))
                | ((long) (b[off + 1] & 0xFF) << 8)
                | ((long) (b[off + 2] & 0xFF) << 16)
                | ((long) (b[off + 3] & 0xFF) << 24);
    }
}
