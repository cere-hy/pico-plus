/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：39 批 —— 网格遥控的 Android 壳（抓根 / 画框 / 点击 / 降级）。
 *
 * 纯逻辑在 RemoteNodeScan（扫什么）、RemoteGridNavigator（怎么走）、
 * RemoteGridConfirm（怎么点）。本类只做四件只有 Android 能做的事：
 *   ① 抓根：必须在主线程。点按钮那一瞬的活动窗口是本 App，扫描那一下也可能撞上
 *      IME/系统弹窗——所以「扫描」永远在**收帧时**发起，而不是在用户开面板时。
 *   ② 线程：抓根主线程、遍历 worker（200 节点 = 200+ 次 binder IPC，主线程会卡 1~3 s）。
 *      确认时也一样：worker 找节点并 performAction，需要新根时**阻塞**等主线程抓一次。
 *   ③ 悬浮框：TYPE_ACCESSIBILITY_OVERLAY + NOT_TOUCHABLE|NOT_FOCUSABLE。候选细框、
 *      焦点粗框；退出网格态（收到 param=0/1 帧）即撤。
 *   ④ 降级：null 根 / WebView 根 / 视口候选 <2 / 自身与系统窗口 → 本帧改走盲滑
 *      （与 37 批体感翻页同一条手势路径），提示只出一次。固件照发原帧，它不知道
 *      手机降级了——所以改判定永远不需要动固件。
 *
 * 日志纪律：只打数量 / bounds / className / packageName（RemoteNodeScan.toLog）。
 * 本类**不读** text / contentDescription，不读就不会落日志。
 *
 * English: the Android shell for grid remote - main-thread root capture, worker
 * traversal, non-touchable overlay, confirm via ACTION_CLICK with one retry, and
 * blind-swipe degradation. Firmware keeps sending the same frame; it never learns
 * that the phone degraded.
 */
package dev.readpico.push;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.PixelFormat;
import android.graphics.Rect;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;
import android.view.accessibility.AccessibilityEvent;
import android.view.accessibility.AccessibilityNodeInfo;
import android.widget.Toast;

import com.cere.readpico.wallpaper.RemoteDispatcher;

import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

public final class RemoteGridSession {

    private static final String TAG = "RemoteGrid";
    /** 重扫限频：窗口事件与连续按键都会触发重扫，500 ms 内不重复抓根。 */
    static final long RESCAN_MIN_MS = 500L;
    /** 阻塞抓根的超时：主线程正常响应是毫秒级，1.5 s 还没回来说明服务已经不正常。 */
    static final long ROOT_WAIT_MS = 1500L;

    private final RemoteGestureService svc;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final WindowManager wm;
    private final RemoteGridNavigator nav = new RemoteGridNavigator();
    private final Paint thin = new Paint();
    private final Paint thick = new Paint();
    private final Paint badge = new Paint();

    private View overlay;
    private boolean overlayShowing;
    /** 是否处于网格态。投递线程要读它做快速退出，故 volatile。 */
    private volatile boolean active;
    private boolean scanning;
    private int scanGeneration;
    private long lastScanMs = -1L;
    private String degradeNotified;
    private volatile boolean shutdown;

    public RemoteGridSession(RemoteGestureService svc) {
        this.svc = svc;
        this.wm = (WindowManager) svc.getSystemService(Context.WINDOW_SERVICE);
        thin.setStyle(Paint.Style.STROKE);
        thin.setStrokeWidth(2f);
        thin.setColor(Color.rgb(120, 120, 120));
        thick.setStyle(Paint.Style.STROKE);
        thick.setStrokeWidth(5f);
        thick.setColor(Color.rgb(20, 20, 20));
        badge.setStyle(Paint.Style.FILL);
        badge.setColor(Color.argb(40, 20, 20, 20));
    }

    /* ---- 入口：路由层投递过来的网格动作（BLE 回调线程，一律转主线程） ---- */

    public void handle(final RemoteDispatcher.Action action) {
        if (shutdown || action == null) return;
        main.post(new Runnable() {
            @Override public void run() { handleOnMain(action); }
        });
    }

    /** 收到 param=0/1 帧：退出网格态、撤框、清缓存（39 批令 §一·3）。 */
    public void exit(final String why) {
        // 快速路径：多数帧到达时根本不在网格态，没必要为每一帧排一个主线程任务
        // （体感 25 Hz 下这是每秒 25 个空 Runnable）。真正的清理仍在主线程做。
        if (!active && !overlayShowing) return;
        main.post(new Runnable() {
            @Override public void run() {
                if (!active && !overlayShowing) { nav.clear(); return; }
                active = false;
                scanGeneration++;
                scanning = false;
                nav.clear();
                hideOverlay();
                degradeNotified = null;
                Log.i(TAG, "GRID exit (" + why + "): cache cleared, overlay removed");
            }
        });
    }

    /** 服务解绑/销毁：之后所有回调丢弃。 */
    public void shutdown() {
        shutdown = true;
        main.post(new Runnable() {
            @Override public void run() {
                scanGeneration++;
                hideOverlay();
                nav.clear();
            }
        });
    }

    /* ---- 主线程：状态机 ---- */

    private void handleOnMain(RemoteDispatcher.Action a) {
        if (shutdown) return;
        active = true;
        final long now = System.currentTimeMillis();

        if (!nav.stale(now)) {
            if (nav.degrade() != RemoteNodeScan.Degrade.NONE) {
                degradeRoute(a, nav.degrade());
                return;
            }
            if (nav.usable()) {
                apply(a);
                return;
            }
        }
        requestScan(a);
    }

    /** 缓存新鲜：直接走导航/确认（<50 ms，纯几何）。 */
    private void apply(RemoteDispatcher.Action a) {
        switch (a) {
            case GRID_NEXT:
                if (nav.next()) redrawOverlay();
                else toast("已到最后一格");
                break;
            case GRID_PREV:
                if (nav.prev()) redrawOverlay();
                else toast("已到第一格");
                break;
            case GRID_CONFIRM:
                confirm();
                break;
            default:
                break;
        }
    }

    /**
     * 重扫。扫描期间方向键**忽略**（不排队、不重放）：一次扫描 100~300 ms，排队会让
     * 用户连按三下之后焦点连跳三格，比不动更难解释。
     */
    private void requestScan(final RemoteDispatcher.Action a) {
        final long now = System.currentTimeMillis();
        if (scanning) {
            toast("正在扫描当前界面…");
            return;
        }
        if (lastScanMs >= 0 && now - lastScanMs < RESCAN_MIN_MS) {
            toast("重扫过快，请稍候");
            return;
        }
        final int gen = ++scanGeneration;
        scanning = true;
        lastScanMs = now;
        toast("正在扫描当前界面…");

        final AccessibilityNodeInfo root;
        try {
            root = svc.getRootInActiveWindow();
        } catch (Throwable t) {
            scanning = false;
            toast("扫描失败：抓根异常");
            return;
        }
        final int w = svc.getResources().getDisplayMetrics().widthPixels;
        final int h = svc.getResources().getDisplayMetrics().heightPixels;

        if (root == null) {
            // null 根 = 安全窗口 / 输入法覆盖：直接降级，不必再起线程。
            scanning = false;
            nav.applyScan(null, w, h, now);
            Log.w(TAG, "GRID scan root=null degrade=" + nav.degrade());
            degradeRoute(a, nav.degrade());
            return;
        }

        new Thread(new Runnable() {
            @Override public void run() {
                RemoteNodeScan.Result r = null;
                try {
                    r = RemoteNodeScan.scan(new A11ySource(root), w, h);
                } catch (Throwable t) {
                    Log.w(TAG, "GRID scan failed " + t.getClass().getSimpleName());
                } finally {
                    try { root.recycle(); } catch (Throwable ignored) { }
                }
                final RemoteNodeScan.Result fr = r;
                main.post(new Runnable() {
                    @Override public void run() {
                        if (shutdown || gen != scanGeneration) return;
                        scanning = false;
                        nav.applyScan(fr, w, h, System.currentTimeMillis());
                        if (fr != null) {
                            Log.i(TAG, "GRID " + fr.summary());
                            for (RemoteNodeScan.Box b : fr.boxes) Log.i(TAG, b.toLog());
                        }
                        Log.i(TAG, "GRID scan done degrade=" + nav.degrade()
                                + " boxes=" + nav.count() + " focus=" + nav.focusIndex());
                        if (nav.degrade() != RemoteNodeScan.Degrade.NONE) {
                            degradeRoute(a, nav.degrade());
                            return;
                        }
                        degradeNotified = null;
                        showOverlay();
                    }
                });
            }
        }, "rm-grid-scan").start();
    }

    /**
     * 降级：本帧改走盲滑（与体感阅读模式同一条 dispatchGesture 路径）。
     * 提示只出一次/每种原因一次——每 25 Hz 抖一次就把屏幕刷成弹幕了。
     */
    private void degradeRoute(RemoteDispatcher.Action a, RemoteNodeScan.Degrade d) {
        final long param = RemoteGridNavigator.fallbackSwipe(a);
        Log.i(TAG, "GRID degrade=" + d + " action=" + a + " -> blind swipe param=" + param);
        svc.perform(RemoteDispatcher.Action.PAGE, param);
        hideOverlay();
        final String key = String.valueOf(d);
        if (!key.equals(degradeNotified)) {
            degradeNotified = key;
            toast("此界面不支持网格（" + d + "），已临时滑动");
        }
    }

    /** 确认：worker 上点，主线程只收结果。 */
    private void confirm() {
        final RemoteNodeScan.Box box = nav.focused();
        if (box == null) {
            toast("没有焦点：先倾斜一次");
            return;
        }
        new Thread(new Runnable() {
            @Override public void run() {
                final RemoteGridConfirm.Outcome out = RemoteGridConfirm.run(box,
                        new RemoteGridConfirm.Click() {
                            @Override public Boolean click(RemoteNodeScan.Box b) { return clickBox(b); }
                        },
                        new RemoteGridConfirm.Rescan() {
                            @Override public void rescan() {
                                // 第二次 click 会重新抓根，等价于一次重扫；这里把缓存标脏，
                                // 让下一次方向键也走重扫，别拿旧树继续导航。
                                nav.invalidate();
                            }
                        });
                main.post(new Runnable() {
                    @Override public void run() {
                        Log.i(TAG, out.log);
                        if (!out.ok) toast(out.hint());
                    }
                });
            }
        }, "rm-grid-click").start();
    }

    /**
     * 在当前树里按 bounds 找到焦点框，点它。
     * 返回 ACTION_CLICK 的布尔返回值；找不到节点返回 null（→ 触发一次重扫重试）。
     */
    private Boolean clickBox(RemoteNodeScan.Box box) {
        final AccessibilityNodeInfo root = captureRootBlocking();
        if (root == null) return null;
        try {
            AccessibilityNodeInfo hit = findNode(root, box, 0, new int[]{0});
            if (hit == null) return null;
            try {
                return hit.performAction(AccessibilityNodeInfo.ACTION_CLICK);
            } finally {
                if (hit != root) {
                    try { hit.recycle(); } catch (Throwable ignored) { }
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "GRID click threw " + t.getClass().getSimpleName());
            return null;
        } finally {
            try { root.recycle(); } catch (Throwable ignored) { }
        }
    }

    private AccessibilityNodeInfo findNode(AccessibilityNodeInfo n, RemoteNodeScan.Box box,
                                          int depth, int[] visited) {
        if (n == null || depth > RemoteNodeScan.MAX_DEPTH) return null;
        if (++visited[0] > RemoteNodeScan.MAX_NODES) return null;
        final Rect r = new Rect();
        try { n.getBoundsInScreen(r); } catch (Throwable t) { return null; }
        if (r.left == box.left && r.top == box.top && r.right == box.right && r.bottom == box.bottom
                && n.isEnabled() && (n.isClickable() || hasClickAction(n))) {
            return n;
        }
        final int cc;
        try { cc = n.getChildCount(); } catch (Throwable t) { return null; }
        for (int i = 0; i < cc; i++) {
            AccessibilityNodeInfo c = null;
            try { c = n.getChild(i); } catch (Throwable ignored) { }
            if (c == null) continue;
            AccessibilityNodeInfo hit = findNode(c, box, depth + 1, visited);
            if (hit != null) return hit;
            try { c.recycle(); } catch (Throwable ignored) { }
        }
        return null;
    }

    /** 抓根：主线程直接抓；worker 上则阻塞等主线程抓一次（主线程此刻空闲）。 */
    private AccessibilityNodeInfo captureRootBlocking() {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            try { return svc.getRootInActiveWindow(); } catch (Throwable t) { return null; }
        }
        final AccessibilityNodeInfo[] out = new AccessibilityNodeInfo[1];
        final CountDownLatch latch = new CountDownLatch(1);
        main.post(new Runnable() {
            @Override public void run() {
                try { out[0] = svc.getRootInActiveWindow(); } catch (Throwable ignored) { }
                latch.countDown();
            }
        });
        try {
            latch.await(ROOT_WAIT_MS, TimeUnit.MILLISECONDS);
        } catch (InterruptedException ie) {
            Thread.currentThread().interrupt();
        }
        return out[0];
    }

    /* ---- 无障碍事件：窗口变化即作废旧缓存（自愈的触发器） ---- */

    public void onAccessibilityEvent(AccessibilityEvent e) {
        if (e == null || e.getEventType() != AccessibilityEvent.TYPE_WINDOW_STATE_CHANGED) return;
        main.post(new Runnable() {
            @Override public void run() {
                nav.invalidate();
                hideOverlay();
                degradeNotified = null;
                Log.i(TAG, "GRID window changed: cache invalid, next key rescans");
            }
        });
    }

    /* ---- 悬浮框 ---- */

    private void showOverlay() {
        if (wm == null || shutdown || nav.degrade() != RemoteNodeScan.Degrade.NONE) return;
        hideOverlay();
        final GridView v = new GridView(svc, nav);
        WindowManager.LayoutParams lp = new WindowManager.LayoutParams(
                WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.MATCH_PARENT,
                WindowManager.LayoutParams.TYPE_ACCESSIBILITY_OVERLAY,
                WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                        | WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                        | WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
                PixelFormat.TRANSLUCENT);
        lp.gravity = Gravity.TOP | Gravity.START;
        try {
            wm.addView(v, lp);
            overlay = v;
            overlayShowing = true;
        } catch (Throwable t) {
            Log.w(TAG, "GRID overlay add failed: " + t.getClass().getSimpleName());
            overlay = null;
            overlayShowing = false;
        }
    }

    private void redrawOverlay() {
        if (overlay != null) overlay.invalidate();
    }

    private void hideOverlay() {
        if (!overlayShowing) return;
        overlayShowing = false;
        try {
            if (overlay != null) wm.removeView(overlay);
        } catch (Throwable ignored) {
            // 窗口已被系统收回时 removeView 会抛：此时没有残留可清。
        }
        overlay = null;
    }

    /** 候选细框 + 焦点粗框；不响应触摸（FLAG_NOT_TOUCHABLE 在窗口层已设）。 */
    private final class GridView extends View {
        private final RemoteGridNavigator src;

        GridView(Context c, RemoteGridNavigator src) {
            super(c);
            this.src = src;
        }

        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            final List<RemoteNodeScan.Box> list = src.snapshot();
            for (RemoteNodeScan.Box b : list) {
                canvas.drawRect(b.left, b.top, b.right, b.bottom, badge);
                canvas.drawRect(b.left, b.top, b.right, b.bottom, thin);
            }
            final RemoteNodeScan.Box f = src.focused();
            if (f != null) {
                canvas.drawRect(f.left, f.top, f.right, f.bottom, thick);
                canvas.drawRect(f.left - 6, f.top - 6, f.right + 6, f.bottom + 6, thick);
            }
        }
    }

    private void toast(final String s) {
        try { Toast.makeText(svc, s, Toast.LENGTH_SHORT).show(); } catch (Throwable ignored) { }
    }

    /* ---- AccessibilityNodeInfo → Source ---- */

    private static boolean hasClickAction(AccessibilityNodeInfo n) {
        try {
            List<AccessibilityNodeInfo.AccessibilityAction> acts = n.getActionList();
            if (acts == null) return false;
            for (AccessibilityNodeInfo.AccessibilityAction a : acts) {
                if (a != null && a.getId() == AccessibilityNodeInfo.ACTION_CLICK) return true;
            }
        } catch (Throwable ignored) { }
        return false;
    }

    private static final class A11ySource implements RemoteNodeScan.Source {
        private final AccessibilityNodeInfo n;

        A11ySource(AccessibilityNodeInfo n) { this.n = n; }

        @Override public int childCount() {
            try { return n.getChildCount(); } catch (Throwable t) { return 0; }
        }

        @Override public RemoteNodeScan.Source child(int i) {
            try {
                AccessibilityNodeInfo c = n.getChild(i);
                return c == null ? null : new A11ySource(c);
            } catch (Throwable t) {
                return null;
            }
        }

        @Override public boolean clickable() {
            try { return n.isClickable(); } catch (Throwable t) { return false; }
        }

        @Override public boolean hasClickAction() { return RemoteGridSession.hasClickAction(n); }

        @Override public boolean enabled() {
            try { return n.isEnabled(); } catch (Throwable t) { return false; }
        }

        @Override public int[] bounds() {
            try {
                Rect r = new Rect();
                n.getBoundsInScreen(r);
                return new int[] {r.left, r.top, r.right, r.bottom};
            } catch (Throwable t) {
                return null;
            }
        }

        @Override public String className() {
            try {
                CharSequence s = n.getClassName();
                return s == null ? null : s.toString();
            } catch (Throwable t) {
                return null;
            }
        }

        @Override public String packageName() {
            try {
                CharSequence s = n.getPackageName();
                return s == null ? null : s.toString();
            } catch (Throwable t) {
                return null;
            }
        }
    }
}
