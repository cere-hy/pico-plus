/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：38 批 —— 节点扫描诊断（Android 壳：抓根 / 线程 / 悬浮框）。
 *
 * 三件只能在这里做的事：
 *   ① 抓根：getRootInActiveWindow() 必须在服务线程（主线程）调用，且**延迟 3 秒**——
 *      点按钮那一瞬间的活动窗口是 PicoPush 自己，点击即扫只会扫到本面板，
 *      三个 App 的读数全部作废（38 批令 §二·2 的第一条约束）。
 *   ② 线程：抓根主线程、遍历 worker。200 个节点 = 200+ 次 binder IPC，主线程
 *      遍历会卡 1~3 秒；遍历只产出纯数据（RemoteNodeScan.Box），节点对象不跨线程。
 *   ③ 悬浮框：TYPE_ACCESSIBILITY_OVERLAY，不需要悬浮窗权限；必须
 *      NOT_TOUCHABLE | NOT_FOCUSABLE，否则框会把目标 App 的触摸全挡死。
 *      扫描才显示、10 s 自动撤、服务断开即撤。
 *
 * 日志纪律：只打数量 / bounds / className / packageName（RemoteNodeScan.toLog）。
 * 本类**不读** text / contentDescription，不读就不会落日志。
 *
 * English: the Android shell around RemoteNodeScan - delayed root capture on the
 * main thread, traversal on a worker, non-touchable accessibility overlay that
 * auto-dismisses after 10 s.
 */
package dev.readpico.push;

import android.accessibilityservice.AccessibilityService;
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
import android.view.accessibility.AccessibilityNodeInfo;

import java.util.List;

public final class RemoteNodeProbe {

    private static final String TAG = "RemoteScan";
    /** 延迟：给用户留出「切到目标 App」的时间。 */
    static final long DELAY_MS = 3000L;
    /** 悬浮框存活时间。 */
    static final long OVERLAY_MS = 10000L;

    public interface Listener {
        /** 主线程回调。status 是给面板看的一行字；r 为 null 表示未出结果（如服务已断）。 */
        void onScan(String status, RemoteNodeScan.Result r);
    }

    private final AccessibilityService svc;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final WindowManager wm;
    private final Paint stroke = new Paint();
    private final Paint badge = new Paint();

    private View overlay;
    private boolean overlayShowing;
    private volatile boolean shutdown;
    private int scanGeneration;

    private final Runnable dismissOverlay = new Runnable() {
        @Override public void run() { hideOverlay(); }
    };

    public RemoteNodeProbe(AccessibilityService svc) {
        this.svc = svc;
        this.wm = (WindowManager) svc.getSystemService(Context.WINDOW_SERVICE);
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setStrokeWidth(3f);
        stroke.setColor(Color.rgb(200, 30, 30));
        badge.setStyle(Paint.Style.FILL);
        badge.setColor(Color.argb(70, 200, 30, 30));
    }

    /**
     * 发起一次扫描：立即回「3 秒后扫描」，3 秒后抓根，worker 遍历，主线程回结果 + 画框。
     * 重复点击只保留最后一次（generation 守卫），避免两条线程同时画框。
     */
    public void start(final Listener l) {
        if (shutdown) return;
        final int gen = ++scanGeneration;
        if (l != null) l.onScan("3 秒后扫描，请切到目标 App", null);

        main.postDelayed(new Runnable() {
            @Override public void run() {
                if (shutdown || gen != scanGeneration) return;
                final AccessibilityNodeInfo root;
                try {
                    root = svc.getRootInActiveWindow();
                } catch (Throwable t) {
                    finish(l, gen, null, "扫描失败：getRootInActiveWindow 抛异常（" + t.getClass().getSimpleName() + "）");
                    return;
                }
                if (root == null) {
                    finish(l, gen, null, "扫描失败：root=null（目标 App 可能在安全窗口/输入法覆盖下）");
                    return;
                }

                final int w = svc.getResources().getDisplayMetrics().widthPixels;
                final int h = svc.getResources().getDisplayMetrics().heightPixels;
                new Thread(new Runnable() {
                    @Override public void run() {
                        RemoteNodeScan.Result r = null;
                        try {
                            r = RemoteNodeScan.scan(new A11ySource(root), w, h);
                        } catch (Throwable t) {
                            Log.w(TAG, "SCAN fail " + t.getClass().getSimpleName());
                        } finally {
                            try { root.recycle(); } catch (Throwable ignored) { }
                        }
                        final RemoteNodeScan.Result fr = r;
                        main.post(new Runnable() {
                            @Override public void run() {
                                if (shutdown || gen != scanGeneration) return;
                                if (fr == null) {
                                    finish(l, gen, null, "扫描失败：遍历异常");
                                    return;
                                }
                                Log.i(TAG, fr.summary());
                                for (RemoteNodeScan.Box b : fr.boxes) Log.i(TAG, b.toLog());
                                showOverlay(fr.boxes, w, h);
                                if (l != null) {
                                    l.onScan("节点=" + fr.visited + " 框=" + fr.matched
                                            + " 视口内=" + fr.inViewport
                                            + (fr.truncated == 1 ? "（已截断）" : ""), fr);
                                }
                            }
                        });
                    }
                }, "rm-node-scan").start();
            }
        }, DELAY_MS);
    }

    /** 服务解绑/销毁：撤框、取消待执行的扫描，之后的回调一律丢弃。 */
    public void shutdown() {
        shutdown = true;
        scanGeneration++;
        main.removeCallbacksAndMessages(null);
        hideOverlay();
    }

    private void finish(Listener l, int gen, RemoteNodeScan.Result r, String status) {
        if (shutdown || gen != scanGeneration) return;
        Log.w(TAG, status);
        if (l != null) l.onScan(status, r);
    }

    // ── 悬浮框 ───────────────────────────────────────────────────────────────

    private void showOverlay(List<RemoteNodeScan.Box> boxes, int w, int h) {
        if (wm == null || shutdown) return;
        hideOverlay();
        BoxView v = new BoxView(svc, boxes);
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
            main.postDelayed(dismissOverlay, OVERLAY_MS);
        } catch (Throwable t) {
            Log.w(TAG, "overlay add failed: " + t.getClass().getSimpleName());
            overlay = null;
            overlayShowing = false;
        }
    }

    private void hideOverlay() {
        main.removeCallbacks(dismissOverlay);
        if (!overlayShowing) return;
        overlayShowing = false;
        try {
            if (overlay != null) wm.removeView(overlay);
        } catch (Throwable ignored) {
            // 窗口已被系统收回时 removeView 会抛：此时没有残留可清。
        }
        overlay = null;
    }

    /** 只画框：不响应触摸、不做焦点导航（39 批才做）。 */
    private final class BoxView extends View {
        private final List<RemoteNodeScan.Box> boxes;

        BoxView(Context c, List<RemoteNodeScan.Box> boxes) {
            super(c);
            this.boxes = boxes;
        }

        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            for (RemoteNodeScan.Box b : boxes) {
                canvas.drawRect(b.left, b.top, b.right, b.bottom, badge);
                canvas.drawRect(b.left, b.top, b.right, b.bottom, stroke);
            }
        }
    }

    // ── AccessibilityNodeInfo → Source ───────────────────────────────────────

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

        /**
         * 39 批：诊断扫描与网格共用同一套判据。probe 只画框不导航，但「画出来的框」
         * 必须与「网格真正会落的格」一致——两套判据会让现场对照失去意义。
         */
        @Override public boolean hasClickAction() {
            try {
                java.util.List<AccessibilityNodeInfo.AccessibilityAction> acts = n.getActionList();
                if (acts == null) return false;
                for (AccessibilityNodeInfo.AccessibilityAction a : acts) {
                    if (a != null && a.getId() == AccessibilityNodeInfo.ACTION_CLICK) return true;
                }
            } catch (Throwable ignored) { }
            return false;
        }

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
