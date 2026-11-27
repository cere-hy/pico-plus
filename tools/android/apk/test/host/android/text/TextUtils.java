/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 000-39B-2b：android.text.TextUtils 的宿主替身（test/host）。
 * 只实现渲染器实际用到的 isEmpty。
 */
package android.text;

public class TextUtils {
    public static boolean isEmpty(CharSequence s) {
        return s == null || s.length() == 0;
    }
}
