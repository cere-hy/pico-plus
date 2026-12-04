/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：34 批续 —— 无障碍服务实例持有者（从自测面板里独立出来）。
 *
 * 为什么要搬：面板只是「订阅显示层」，不该同时充当运行态真源的宿主。面板一销毁，
 * 持有者若跟着面板走，路由层就会拿不到可执行实例——正是本批要消除的「面板即通路」
 * 结构。持有者改为独立类后，服务绑定/解绑与面板生命周期彻底无关（30d 的接线基础）。
 *
 * 000-44 口径不变：set()/clear() 同步把运行态写入 RemoteCapability 单一真源，
 * 并通知登记过的刷新回调；解绑(onUnbind)/销毁(onDestroy)必须 clear()，
 * 否则会出现「僵尸非空」。
 *
 * English: holder for the bound AccessibilityService instance, extracted from the
 * self-test panel so that routing no longer depends on the panel's lifetime.
 */
package dev.readpico.push;

import com.cere.readpico.wallpaper.RemoteCapability;

public final class RemoteGestureHolder {

    private static volatile RemoteGestureService instance;
    private static volatile Runnable onChanged;

    private RemoteGestureHolder() { }

    public static void set(RemoteGestureService s) {
        instance = s;
        RemoteCapability.setA11yReady(s != null);
        notifyChanged();
    }

    public static RemoteGestureService get() { return instance; }

    public static boolean isReady() { return instance != null; }

    /** 解绑/销毁统一入口：实例清空 + 真源归零 + 通知刷新。 */
    public static void clear() { set(null); }

    /** 面板打开时登记刷新回调；对话框消失时置 null，避免持有已销毁视图。 */
    public static void setListener(Runnable r) { onChanged = r; }

    private static void notifyChanged() {
        Runnable r = onChanged;
        if (r != null) {
            try { r.run(); } catch (Throwable ignored) { }
        }
    }
}
