/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：32批 APK 修订代码令 P1/P2/P3 的纯逻辑下沉（零 android / 零 org.json 依赖）。
 *   P1 去重键由「日期」升级为三元组：date|rendererVersion|contentFingerprint，任一项变化即需重推；
 *   39A-5 起中段由 versionCode 改为 rendererVersion：只在渲染链真改时 bump，纯日志/文案版本升级不触发重推；
 *   P2 force 标志：置位时跳过全部去重判断，强制重新生成并推送；
 *   P3 诊断行：生成链三处统一格式，带 ts/bytes/versionCode/sha256前8位，
 *      用于独立证明「本次是否真的重新编码」。
 * 老功能零动：本类不碰 0x05/0x07/0x17/0x19 等任何冻结帧，只做字符串/字节级纯计算。
 */
package com.cere.readpico.wallpaper;

import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;

public final class PushDedup {

    /** 三元组去重键的分隔符。渲染版本或内容任一变化 → 键变化 → 需重推。 */
    private static final String SEP = "|";

    /**
     * 渲染链版本号（去重键中段）：**只在渲染链真正改动时 bump**，不随 APK versionCode 变化。
     * bump 理由登记：
     *   1 = 初代（date|versionCode|sha8 时代，未独立）；
     *   2 = 39A-5：从 versionCode 独立出来，16 级接入后当前渲染链。
     * 纯日志/文案改动（39A-4、39A-5 本批）不 bump → 升级不改键 → 当日同图不重推。
     */
    public static final int RENDERER_VERSION = 2;

    private PushDedup() {}

    /**
     * P1：构造三元组去重键 = 日期|rendererVersion|内容指纹。
     * 内容指纹取 PNG 字节的 sha256 前 8 位（正文一变指纹必变）。
     * 39A-5：中段由调用方传 rendererVersion（渲染链版本），改为 APK 版本时不再触发重推。
     */
    public static String buildKey(String date, int rendererVersion, String contentFp) {
        return (date == null ? "" : date) + SEP + rendererVersion + SEP + (contentFp == null ? "" : contentFp);
    }

    /**
     * P1+P2：是否需要（重新）推送。
     *   force=true → 无条件 true（P2 测试开关）；
     *   否则：lastKey 为空、或与当前三元组键不等 → true；相等 → false（当天同版本同内容不重推）。
     */
    public static boolean needPush(String lastKey, String curKey, boolean force) {
        if (force) return true;
        if (lastKey == null || lastKey.isEmpty()) return true;
        return !lastKey.equals(curKey);
    }

    /**
     * P3：生成链诊断行。formatDiag(stage, ts, bytes, versionCode, pngSha8)
     * 形如：GEN|ts=1699999999999|bytes=5917|ver=21|pngSha8=1a2b3c4d
     * stage 由调用方填 ENTER / ENCODED / PUSH_OUT 三处。
     * 附录三：字段名为 pngSha8（PNG 内容指纹），与 APK 自身指纹 apkSha8 明确分离。
     */
    public static String formatDiag(String stage, long ts, int bytes, int versionCode, String pngSha8) {
        return stage + "|ts=" + ts + "|bytes=" + bytes + "|ver=" + versionCode
                + "|pngSha8=" + (pngSha8 == null ? "" : pngSha8);
    }

    /**
     * .30：PUSH_OUT 专用格式，在 PNG 指纹后追加壁纸协议版本 proto。
     * 形如 PUSH_OUT|ts=...|bytes=...|ver=30|pngSha8=...|proto=W1。
     * ENCODED / ENTER 仍用五参 formatDiag，对拍判据字段稳定不变。
     */
    public static String formatPushOut(String stage, long ts, int bytes, int versionCode,
                                       String pngSha8, String proto) {
        return formatDiag(stage, ts, bytes, versionCode, pngSha8)
                + "|proto=" + (proto == null ? "" : proto);
    }

    /**
     * 附录三：APK 启动自报行（APK 自身指纹，与 PNG 内容指纹分离）。
     * 形如：APK ver=1.7.7|versionCode=27|apkSha8=a1b2c3d4
     */
    public static String formatApkInfo(String versionName, int versionCode, String apkSha8) {
        return "APK ver=" + (versionName == null ? "" : versionName)
                + "|versionCode=" + versionCode
                + "|apkSha8=" + (apkSha8 == null ? "" : apkSha8);
    }

    /** sha256 前 8 位十六进制（内容指纹 / 诊断 sha8 共用）。 */
    public static String sha8(byte[] data) {
        if (data == null) return "";
        try {
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            byte[] d = md.digest(data);
            StringBuilder sb = new StringBuilder(8);
            for (int i = 0; i < 4; i++) {
                sb.append(Character.forDigit((d[i] >> 4) & 0xF, 16));
                sb.append(Character.forDigit(d[i] & 0xF, 16));
            }
            return sb.toString();
        } catch (NoSuchAlgorithmException e) {
            return "";
        }
    }
}
