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
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Path;
import android.view.accessibility.AccessibilityEvent;

public final class RemoteGestureService extends AccessibilityService {

    /** 组件扁平名，供 Settings.Secure 探测是否已启用（与 Manifest 声明一致）。 */
    public static final String COMPONENT =
            "dev.readpico.push/dev.readpico.push.RemoteGestureService";

    /** 38 批：节点扫描诊断（延迟抓根 / worker 遍历 / 悬浮框），只在服务存活期存在。 */
    private RemoteNodeProbe nodeProbe;
    /** 39 批：网格导航（缓存起点 / 焦点框 / 确认 / 降级），同样只在服务存活期存在。 */
    private RemoteGridSession gridSession;
    /** 40 批：鼠标态（坐标光标 / 准星 / dispatchGesture 轻点），与网格二选一。 */
    private RemoteMouseSession mouseSession;

    @Override
    protected void onServiceConnected() {
        super.onServiceConnected();
        // 48-R4：翻页跨度档位冷启动恢复（手势在服务里发生，不能只靠面板恢复）。
        SharedPreferences spanSp = getSharedPreferences(
                com.cere.readpico.wallpaper.RemoteSwipeGeometry.PREF_NAME, Context.MODE_PRIVATE);
        com.cere.readpico.wallpaper.RemoteSwipeGeometry.setSpanIndex(
                spanSp.getInt(com.cere.readpico.wallpaper.RemoteSwipeGeometry.PREF_SPAN_KEY,
                        com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_SPAN_DEFAULT));
        nodeProbe = new RemoteNodeProbe(this);
        mouseSession = new RemoteMouseSession(this);
        gridSession = new RemoteGridSession(this, mouseSession);
        RemoteGestureHolder.set(this);
    }

    /**
     * 38 批：发起一次节点扫描（诊断用，不参与遥控分派）。
     * 延迟 3 秒再抓根——点击那一瞬的活动窗口是本 App，点击即扫等于扫自己。
     */
    public void startNodeScan(RemoteNodeProbe.Listener l) {
        if (nodeProbe == null) nodeProbe = new RemoteNodeProbe(this);
        nodeProbe.start(l);
    }

    /** 39 批：网格动作入口（由投递层按 Channel.GRID 转来）。param 是步长（40 批）。 */
    public void gridAction(com.cere.readpico.wallpaper.RemoteDispatcher.Action action, long param) {
        if (gridSession == null) {
            if (mouseSession == null) mouseSession = new RemoteMouseSession(this);
            gridSession = new RemoteGridSession(this, mouseSession);
        }
        gridSession.handle(action, param);
    }

    /** 40 批：鼠标动作入口。 */
    public void mouseAction(com.cere.readpico.wallpaper.RemoteDispatcher.Action action, long step) {
        if (mouseSession == null) mouseSession = new RemoteMouseSession(this);
        mouseSession.handle(action, step);
    }

    /** 39/40 批：模式键切走 = 退出网格与鼠标会话（撤框、清缓存）。 */
    public void exitSessions(String why) {
        if (gridSession != null) gridSession.exit(why);
        if (mouseSession != null) mouseSession.exit(why);
    }

    /** 40 批：全屏媒体判定（铺满可视区 + 视频表面类节点）。只有绑定期能取窗口。 */
    public boolean isFullscreenVideo() {
        try {
            final java.util.List<android.view.accessibility.AccessibilityWindowInfo> ws = getWindows();
            if (ws == null || ws.isEmpty()) return false;
            final android.util.DisplayMetrics dm = new android.util.DisplayMetrics();
            final android.view.WindowManager wm =
                    (android.view.WindowManager) getSystemService(WINDOW_SERVICE);
            if (wm == null || wm.getDefaultDisplay() == null) return false;
            wm.getDefaultDisplay().getRealMetrics(dm);
            for (android.view.accessibility.AccessibilityWindowInfo w : ws) {
                if (w == null || !w.isFocused()) continue;
                final android.graphics.Rect r = new android.graphics.Rect();
                w.getBoundsInScreen(r);
                if (!RemoteFullscreen.maximized(
                        new int[]{r.left, r.top, r.right, r.bottom},
                        dm.widthPixels, dm.heightPixels)) {
                    return false;
                }
                // 只收集类名（≤4 层、≤48 节点），不读任何文本——与节点扫描同一条纪律。
                final java.util.List<String> classes = new java.util.ArrayList<String>();
                android.view.accessibility.AccessibilityNodeInfo root = null;
                try {
                    root = getRootInActiveWindow();
                    collectClasses(root, 0, classes, new int[]{0});
                } finally {
                    if (root != null) {
                        try { root.recycle(); } catch (Throwable ignored) { }
                    }
                }
                return RemoteFullscreen.looksFullscreenVideo(
                        new int[]{r.left, r.top, r.right, r.bottom},
                        dm.widthPixels, dm.heightPixels, classes);
            }
        } catch (Throwable ignored) {
            // 窗口/根拿不到：按非全屏处理，宁可多盖一会儿也不误撤。
        }
        return false;
    }

    private void collectClasses(android.view.accessibility.AccessibilityNodeInfo n, int depth,
                                java.util.List<String> out, int[] visited) {
        if (n == null || depth > 4 || visited[0] >= 48) return;
        visited[0]++;
        try {
            CharSequence c = n.getClassName();
            if (c != null) out.add(c.toString());
        } catch (Throwable ignored) { }
        int cc;
        try { cc = n.getChildCount(); } catch (Throwable t) { return; }
        for (int i = 0; i < cc && visited[0] < 48; i++) {
            android.view.accessibility.AccessibilityNodeInfo ch = null;
            try { ch = n.getChild(i); } catch (Throwable ignored) { }
            if (ch == null) continue;
            collectClasses(ch, depth + 1, out, visited);
            try { ch.recycle(); } catch (Throwable ignored) { }
        }
    }

    @Override
    public void onAccessibilityEvent(AccessibilityEvent event) {
        // 本件不做事件驱动业务，只把「窗口变了」转给网格会话作废缓存（自愈触发器）。
        if (gridSession != null) gridSession.onAccessibilityEvent(event);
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
        releaseProbe();
        RemoteGestureHolder.clear();
        return super.onUnbind(intent);
    }

    @Override
    public void onDestroy() {
        releaseProbe();
        RemoteGestureHolder.clear();
        super.onDestroy();
    }

    /** 解绑/销毁：撤框 + 取消待执行扫描（不退订事件流，事件配置本批不动）。 */
    private void releaseProbe() {
        if (nodeProbe != null) {
            nodeProbe.shutdown();
            nodeProbe = null;
        }
        if (gridSession != null) {
            gridSession.shutdown();
            gridSession = null;
        }
        if (mouseSession != null) {
            mouseSession.shutdown();
            mouseSession = null;
        }
    }

    /**
     * 派发手势动作。返回是否成功发出；服务未连接返回 false（由分派器判降级）。
     * 只用系统 API，不做任何业务判定。
     */
    public boolean perform(com.cere.readpico.wallpaper.RemoteDispatcher.Action action) {
        return perform(action, 0L);
    }

    /**
     * 35 批：带方向的派发。param 只对 PAGE 有意义：
     *   0 → 上滑（短视频下一条 / 阅读下一页），1 → 下滑；其余位本批未定义，
     *   按 0 处理（与固件「Page 键固定 param=0」一致）。
     */
    public boolean perform(com.cere.readpico.wallpaper.RemoteDispatcher.Action action, long param) {
        if (action == null) return false;
        switch (action) {
            case PAGE:
                return swipe(param);
            case BACK:
                return performGlobalAction(GLOBAL_ACTION_BACK);
            case HOME:
                return performGlobalAction(GLOBAL_ACTION_HOME);
            default:
                return false;
        }
    }

    /**
     * 竖直滑一屏。35 批把旧的横向右滑改为方向化：param=0 上滑（下一条/下一页），
     * param=1 下滑。API 24+ 支持 dispatchGesture，minSdk 26 满足。
     *
     * 48-R3：单段 stroke、500ms、无驻留。零位移驻留 stroke 已确认是系统重启元凶，
     * 永久删除，任何形式都不得加回（判据咬死 addStroke 只有一段）。跨度由
     * RemoteSwipeGeometry 的当前档（A/B/C）决定，本方法不持有距离常量。
     */
    private boolean swipe(long param) {
        int w = getResources().getDisplayMetrics().widthPixels;
        int h = getResources().getDisplayMetrics().heightPixels;
        final float[] seg = com.cere.readpico.wallpaper.RemoteSwipeGeometry.path(param, w, h);
        Path p = new Path();
        p.moveTo(seg[0], seg[1]);
        p.lineTo(seg[2], seg[3]);
        GestureDescription.StrokeDescription move =
                new GestureDescription.StrokeDescription(
                        p, 0, com.cere.readpico.wallpaper.RemoteSwipeGeometry.SWIPE_DURATION_MS);
        return dispatchGesture(new GestureDescription.Builder()
                .addStroke(move).build(), null, null);
    }
}
