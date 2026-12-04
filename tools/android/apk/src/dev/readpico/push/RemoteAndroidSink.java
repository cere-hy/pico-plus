/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：34 批续 —— 路由层的 Android 投递壳（媒体键 / 无障碍手势）。
 *
 * RemoteEventRouter 是零 Android 依赖的纯逻辑：它只决定「投不投递、投到哪条通道」，
 * 真正碰系统 API 的翻译放在本类。装配点只有 MainActivity 一处，面板不再持有桥。
 *
 * 两条通道独立：媒体走 AudioManager（无需权限），手势走已绑定的
 * RemoteGestureService（holder 独立于面板，面板销毁不影响）。
 *
 * English: Android-side delivery shell for the router. Media keys via AudioManager,
 * gestures via the bound AccessibilityService. The panel no longer owns either.
 */
package dev.readpico.push;

import android.content.Context;

import com.cere.readpico.wallpaper.RemoteDispatcher;

public final class RemoteAndroidSink implements RemoteEventRouter.Deliver {

    private final RemoteMediaBridge media;

    public RemoteAndroidSink(Context ctx) {
        this.media = new RemoteMediaBridge(ctx);
    }

    /** 媒体通道能力：AudioManager 可取即可用（与无障碍授权无关）。 */
    public boolean isMediaCapable() { return media.isCapable(); }

    @Override
    public void deliver(RemoteDispatcher.Action action, RemoteDispatcher.Channel channel) {
        deliver(action, channel, 0L);
    }

    /**
     * 35 批：把帧内 param 带到手势层（PAGE 方向）。媒体通道无方向概念，param 忽略。
     */
    @Override
    public void deliver(RemoteDispatcher.Action action, RemoteDispatcher.Channel channel,
                        long param) {
        if (channel == RemoteDispatcher.Channel.MEDIA) {
            media.perform(action);
        } else if (channel == RemoteDispatcher.Channel.GESTURE) {
            RemoteGestureService svc = RemoteGestureHolder.get();
            if (svc != null) svc.perform(action, param);
        }
    }
}
