package com.cere.readpico.wallpaper;

/**
 * 32批修订令：壁纸能力记忆——失败分类判定（纯逻辑，不依赖 android.jar，可宿主单测）。
 *
 * 核心原则：只有设备自己说「我不行」才算不行。网络差、蓝牙断、用户走远、
 * 设备正忙——这些证明不了设备不会，一律不写记忆、下次连接自动重试。
 *
 * 五字段（每 MAC 一条）：state / attempts / fail_kind / last_date / reset_at，
 * 另带 apkVersion / fwVersion 供版本变化自动回退（防「明明支持却被记住」）。
 */
public final class DeviceCapMemory {

    public enum State { UNKNOWN, SUPPORTED, SUSPECTED, UNSUPPORTED }
    public enum FailKind { NONE, A, B, C }

    /** 失败分类三态（由 WallpaperPush 依据设备行为判定后传入）。 */
    public enum Failure {
        /** A｜明确拒绝：设备回错误码或「不支持该类型」。 */
        REJECTED,
        /** B｜传输失败：写 GATT 失败/断连/分帧中断/ACK 超时但连接已断。 */
        TRANSPORT,
        /** C｜无回应：数据发出、连接还在，但既不回 ACK 也不回错误。 */
        NO_REPLY
    }

    public static final class Record {
        public State state = State.UNKNOWN;
        public int attempts = 0;
        public FailKind failKind = FailKind.NONE;
        public String lastDate = "";
        public long resetAt = 0L;
        public String apkVersion = "";
        public String fwVersion = "";

        public Record() {}
        public Record(State s, int a, FailKind f, String d, long r, String apk, String fw) {
            state = s; attempts = a; failKind = f; lastDate = d;
            resetAt = r; apkVersion = apk; fwVersion = fw;
        }
    }

    /** C 类累计阈值：3 次→suspected，5 次→unsupported。 */
    public static final int C_SUSPECT_AT = 3;
    public static final int C_UNSUPPORTED_AT = 5;

    private DeviceCapMemory() {}

    /** 新记录默认值。 */
    public static Record fresh() { return new Record(); }

    /**
     * 版本变化自动回退：APK 或固件版本串任一变化 → 记录回到 unknown，重新探测。
     * 返回是否发生了回退。
     */
    public static boolean applyVersions(Record r, String apkVersion, String fwVersion) {
        if (r == null) return false;
        boolean changed = !eq(r.apkVersion, apkVersion) || !eq(r.fwVersion, fwVersion);
        if (changed) {
            r.state = State.UNKNOWN;
            r.attempts = 0;
            r.failKind = FailKind.NONE;
            r.apkVersion = apkVersion == null ? "" : apkVersion;
            r.fwVersion = fwVersion == null ? "" : fwVersion;
        }
        return changed;
    }

    /**
     * 成功：置 supported，清零 C 累计，记失败类型为 NONE。
     */
    public static void onSuccess(Record r, String date) {
        if (r == null) return;
        r.state = State.SUPPORTED;
        r.attempts = 0;
        r.failKind = FailKind.NONE;
        if (date != null) r.lastDate = date;
    }

    /**
     * 一次失败后的状态迁移。返回迁移后的 state。
     *
     * @param r       记录
     * @param f       失败分类
     * @param date    本地日期（yyyy-MM-dd）；同日 B 类不重试、次日再试由调用方结合 lastDate 判定
     * @param sameDay 本次尝试是否与 lastDate 同日（B 类用于避免同日反复重试）
     */
    public static State onFailure(Record r, Failure f, String date, boolean sameDay) {
        if (r == null) return State.UNSUPPORTED;
        if (date != null) r.lastDate = date;
        switch (f) {
            case REJECTED:
                // A 类：设备明确拒绝 → 立即永久 unsupported。
                r.state = State.UNSUPPORTED;
                r.failKind = FailKind.A;
                break;
            case TRANSPORT:
                // B 类：与能力无关 → 不改状态、不计数。下次连接照常尝试；
                // 同日已试过则次日再试（由调用方用 sameDay 决定是否发起，不改记忆）。
                r.failKind = FailKind.B;
                break;
            case NO_REPLY:
                // C 类：存疑，不计入「设备不行」；累计 3 次 suspected，5 次 unsupported。
                r.failKind = FailKind.C;
                r.attempts++;
                if (r.attempts >= C_UNSUPPORTED_AT) r.state = State.UNSUPPORTED;
                else if (r.attempts >= C_SUSPECT_AT) r.state = State.SUSPECTED;
                // 未达阈值保持原状态（supported/unknown/suspected 不变）。
                break;
            default:
                break;
        }
        return r.state;
    }

    /** 是否显示壁纸推送入口：仅 UNSUPPORTED 隐藏。 */
    public static boolean showEntry(Record r) {
        if (r == null) return true; // 无记录按 unknown 处理
        return r.state != State.UNSUPPORTED;
    }

    /** suspected 提示文案开关：按钮可试但提示可能不支持。 */
    public static boolean shouldWarn(Record r) {
        return r != null && r.state == State.SUSPECTED;
    }

    /** 手动重置：一键清空回到 unknown，重新探测。 */
    public static void reset(Record r) {
        if (r == null) return;
        r.state = State.UNKNOWN;
        r.attempts = 0;
        r.failKind = FailKind.NONE;
        r.resetAt = System.currentTimeMillis();
    }

    /** B 类是否应当日跳过（避免同一天反复重试）：状态非 unsupported 且同日已试过。 */
    public static boolean skipTransportRetryToday(Record r, boolean sameDay) {
        return sameDay && r != null && r.failKind == FailKind.B && r.state != State.UNSUPPORTED;
    }

    private static boolean eq(String a, String b) {
        return a == null ? b == null : a.equals(b);
    }
}
