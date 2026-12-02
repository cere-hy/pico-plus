/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：000-43 批 `.32` 遥控件 —— 无障碍手势服务（Android 适配壳，显式启用）。
 *
 * 经 AccessibilityService 派发三种手势：翻页（右滑）、返回、主页。
 * 关键纪律（开工令 §二·2 / §二·4）：
 *  - 这是系统级敏感权限，默认关闭。服务声明在此但**不主动申请授权、不弹授权框**；
 *    须用户在系统设置里手动开启，App 仅探测是否已开启。
 *  - 未开启时本服务不在运行，能力探测返回 false，手势由分派器降级为「只记日志」，
 *    不影响媒体控制、不弹窗阻断。
 *  - 系统未开启服务时禁用的动作不得静默吞：由 RemoteDispatcher 留 LOGONLY 日志。
 *
 * English: opt-in accessibility service that dispatches page/back/home gestures.
 * Never requests the permission itself; the user enables it in system settings.
 */
package dev.readpico.push;

import android.accessibilityservice.AccessibilityService;
import android.accessibilityservice.GestureDescription;
import android.content.Intent;
import android.graphics.Path;
import android.view.accessibility.AccessibilityEvent;

public final class RemoteGestureService extends AccessibilityService {

    /** 组件扁平名，供 Settings.Secure 探测是否已启用（与 Manifest 声明一致）。 */
    public static final String COMPONENT =
            "dev.readpico.push/dev.readpico.push.RemoteGestureService";

    @Override
    protected void onServiceConnected() {
        super.onServiceConnected();
        RemoteControlPanel.RemoteGestureServiceHolder.set(this);
    }

    @Override
    public void onAccessibilityEvent(AccessibilityEvent event) {
        // 本件不用事件流，只提供 performGlobalAction/dispatchGesture 通道。
    }

    @Override
    public void onInterrupt() { }

    /**
     * 系统解绑（用户在设置里关闭、或系统回收）时清零 holder。
     * 000-44 前置 1：只写 onDestroy 不够——解绑不一定走到 onDestroy，会留「僵尸非空」，
     * 让面板/分派误以为服务仍在。clear() 同时把 RemoteCapability 真源归零。
     */
    @Override
    public boolean onUnbind(Intent intent) {
        RemoteControlPanel.RemoteGestureServiceHolder.clear();
        return super.onUnbind(intent);
    }

    @Override
    public void onDestroy() {
        RemoteControlPanel.RemoteGestureServiceHolder.clear();
        super.onDestroy();
    }

    /**
     * 派发手势动作。返回是否成功发出；服务未连接返回 false（由分派器判降级）。
     * 只用系统 API，不做任何业务判定。
     */
    public boolean perform(com.cere.readpico.wallpaper.RemoteDispatcher.Action action) {
        if (action == null) return false;
        switch (action) {
            case PAGE:
                return swipe();
            case BACK:
                return performGlobalAction(GLOBAL_ACTION_BACK);
            case HOME:
                return performGlobalAction(GLOBAL_ACTION_HOME);
            default:
                return false;
        }
    }

    /** 右滑一屏（读翻页）。API 24+ 支持 dispatchGesture，minSdk 26 满足。 */
    private boolean swipe() {
        int w = getResources().getDisplayMetrics().widthPixels;
        int h = getResources().getDisplayMetrics().heightPixels;
        Path p = new Path();
        p.moveTo(w * 0.8f, h * 0.5f);
        p.lineTo(w * 0.2f, h * 0.5f);
        GestureDescription.StrokeDescription stroke =
                new GestureDescription.StrokeDescription(p, 0, 180L);
        return dispatchGesture(new GestureDescription.Builder().addStroke(stroke).build(), null, null);
    }
}
