/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-39A-6 壁纸推送链健壮性判据——超时 / 重试 / 错误码消费 / 连续失败按天停推。
 * 零 Android 依赖的纯策略，供宿主单测直接加载；生产 WallpaperPush / MainActivity 调用同一份判据，
 * 杜绝「测试一套、生产另一套」。文本推送 type=0 路径不调用本类，行为完全不变。
 *
 * 错误码（STATUS DONE body 1 字节，按 39B-2 回填件的 STATUS 帧约定）：
 *   0 OK / 1 图不可用(不重试、不计失败) / 2 写盘或上屏失败(重试、计失败)
 *   3 忙(退避重试、不计失败) / 其它 未知(按 2 处理) / -1 超时(无 body，重试、计失败)
 */
package com.cere.readpico.wallpaper;

public final class WallpaperRetryPolicy {

    /* ---- 参数（令文定值）---- */
    /** 从 BEGIN 发出到收到 STATUS 的单次超时：15 秒。 */
    public static final long TIMEOUT_MS = 15000L;
    /** 最多重试 2 次（首次 + 2 = 最多 3 次尝试）。 */
    public static final int MAX_RETRY = 2;
    /** 重试间隔下限：3 秒。 */
    public static final long RETRY_GAP_MS = 3000L;
    /** 会话总耗时上限：60 秒（3×15 + 2×3 = 51，留 9 秒余量）。 */
    public static final long SESSION_CAP_MS = 60000L;
    /** 连续失败天数阈值：达到即停自动推。 */
    public static final int STREAK_STOP_DAYS = 2;

    /* ---- 错误码 ---- */
    public static final int CODE_OK = 0;
    public static final int CODE_BAD_IMAGE = 1;
    public static final int CODE_WRITE_FAIL = 2;
    public static final int CODE_BUSY = 3;
    /** 超时无 body，用 -1 表示，按令文「超时」一行处置。 */
    public static final int CODE_TIMEOUT = -1;

    /** 未知 STATUS opcode（白名单 0x10/0x11/0x12/0x13 之外的进度帧等）。 */
    public static final int OP_READY = 0x10;
    public static final int OP_RESUME = 0x11;
    public static final int OP_DONE = 0x12;
    public static final int OP_ERR = 0x13;

    private WallpaperRetryPolicy() {}

    /* ==================== 一、超时 ==================== */

    /** elapsed >= 15s 判超时；14.9s 仍等。边界取 >=，与「15 秒判超时」一致。 */
    public static boolean isTimeout(long elapsedMs) {
        return elapsedMs >= TIMEOUT_MS;
    }

    /* ==================== 二、重试 ==================== */

    /**
     * 是否还允许再发起一次尝试。attempt 为已尝试次数（首次=1）。
     * attempt<=MAX_ATTEMPTS(3) 时可发起；即第 3 次失败后停止（共 3 次尝试，重试 2 次）。
     */
    public static boolean canAttempt(int attempt) {
        return attempt <= MAX_RETRY + 1;
    }

    /** 会话是否已超总上限：elapsed > 60s 即封顶（含等号外的余量判定由调用方取 <=）。 */
    public static boolean sessionExpired(long elapsedMs) {
        return elapsedMs > SESSION_CAP_MS;
    }

    /* ==================== 三、错误码分派 ==================== */

    /** 该码是否触发重试：0 成功 / 1 图不可用 → 不重试；2 / 3 / 超时 / 其它未知 → 重试。 */
    public static boolean shouldRetry(int code) {
        switch (code) {
            case CODE_OK:
            case CODE_BAD_IMAGE:
                return false;
            default:
                return true; // 2 写盘失败 / 3 忙 / -1 超时 / 其它未知按 2
        }
    }

    /** 3 忙 → 退避重试（间隔取 RETRY_GAP_MS 的整数倍，调用方乘倍数）。 */
    public static boolean isBackoff(int code) {
        return code == CODE_BUSY;
    }

    /** 重试间隔：忙用 2 倍退避，其余用 1 倍；均 >= 3 秒。 */
    public static long retryDelayMs(int code) {
        return isBackoff(code) ? RETRY_GAP_MS * 2 : RETRY_GAP_MS;
    }

    /** 该码是否计入「连续失败天数」：0 成功 / 1 图不可用 / 3 忙 → 不计；2 / 超时 / 未知 → 计。 */
    public static boolean countsAsFail(int code) {
        switch (code) {
            case CODE_OK:
            case CODE_BAD_IMAGE:
            case CODE_BUSY:
                return false;
            default:
                return true;
        }
    }

    /* ==================== 四、连续失败按天 ==================== */

    /**
     * 按天累计失败：同日多次只算一天；跨日 +1；达到 STREAK_STOP_DAYS 封顶不再涨。
     * lastFailDate 为空表示此前无失败日。纯函数：返回新的 streak，不修改入参。
     */
    public static int nextStreak(int streak, String lastFailDate, String today) {
        if (today == null) return streak;
        if (today.equals(lastFailDate)) return streak;        // 同日：不累加
        if (lastFailDate == null || lastFailDate.isEmpty()) {
            return Math.max(streak, 1);                       // 首个失败日：至少 1
        }
        return Math.min(streak + 1, STREAK_STOP_DAYS);        // 跨日：+1，封顶 2
    }

    /** streak >= 2 → 停自动推。 */
    public static boolean shouldStopAutoPush(int streak) {
        return streak >= STREAK_STOP_DAYS;
    }

    /** force 成功 / 普通成功：清零。 */
    public static int resetStreak() {
        return 0;
    }

    /* ==================== 五、未知 STATUS opcode 静默忽略 ==================== */

    /** 是否白名单内 STATUS opcode。 */
    public static boolean isKnownStatusOp(int op) {
        return op == OP_READY || op == OP_RESUME || op == OP_DONE || op == OP_ERR;
    }

    /** 未知 opcode 日志串（不含 op 时返回 null 的判定由调用方先做 isKnownStatusOp）。 */
    public static String unknownOpLog(int op) {
        return "unknown op=0x" + Integer.toHexString(op & 0xFF);
    }

    /* ==================== 六、日志区分 ==================== */

    /** 超时日志：与 ERR 日志严格区分，便于定位「链路断」还是「固件拒」。 */
    public static String timeoutLog() {
        return "TIMEOUT";
    }

    /** ERR 日志：带错误码。 */
    public static String errLog(int code) {
        return "ERR code=" + code;
    }

    /** 未知码归一：按令文「其它 → 按 2 处理」。 */
    public static int normalizeUnknown(int code) {
        return (code == CODE_OK || code == CODE_BAD_IMAGE || code == CODE_BUSY
                || code == CODE_WRITE_FAIL || code == CODE_TIMEOUT)
                ? code : CODE_WRITE_FAIL;
    }
}
