/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：40 批 —— 鼠标遥控的 Android 壳（坐标光标 + dispatchGesture 轻点 + 准星）。
 * 41 批：光标重做为「64 px 外圈 + 20 px 十字」大字高对比准星（40 批 48 px 十字
 * + 12 px 圆，真机报「看不见、找不到」）；移动只刷旧/新两块脏矩形。
 *
 * 为什么需要第四态：38/39 两批把节点路线的天花板摸清了——小红书这类「纯 touch
 * listener」的界面，节点树里没有可点候选。鼠标态与节点树无关：方向键移坐标，
 * PAGE 在坐标上轻点，全 App 可用，也不碰 HID 红线。
 *
 * 本类只做四件事：
 *   ① 光标：纯几何在 RemoteCursor，本类只按帧里的步长调它；
 *   ② 准星：TYPE_ACCESSIBILITY_OVERLAY + NOT_TOUCHABLE|NOT_FOCUSABLE，与网格同套；
 *   ③ 轻点：短 Path（1 px、40 ms）+ dispatchGesture，boolean 与 onCompleted 都入日志；
 *   ④ 挂起：全屏视频时撤准星、退出视频恢复（RemoteOverlayGovernor）。
 *
 * 轻点失败（rc=false）再落盲滑兜底——与网格降级同一条手势路径，不让用户「按了没反应」。
 *
 * English: Android shell for mouse mode. Cursor geometry is pure; this class draws
 * the crosshair, taps via dispatchGesture, and suspends across fullscreen video.
 */
package dev.readpico.push;

import android.accessibilityservice.AccessibilityService;
import android.accessibilityservice.GestureDescription;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PixelFormat;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.WindowManager;

import com.cere.readpico.wallpaper.RemoteDispatcher;

public final class RemoteMouseSession {

    private static final String TAG = "RemoteMouse";
    /** 轻点手势时长：短到不被识别成长按，长到系统能收下（<16 ms 常被判无效）。 */
    static final long TAP_MS = 40L;

    private final RemoteGestureService svc;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final WindowManager wm;
    private final RemoteOverlayGovernor governor = new RemoteOverlayGovernor();
    /** 41 批：外圈 5 px 纯黑；十字 3 px 纯黑。16 灰阶下用最黑档，不用灰。 */
    private final Paint ring = new Paint();
    private final Paint arm = new Paint();

    private RemoteCursor cursor;
    private View overlay;
    private boolean overlayShowing;
    private volatile boolean active;
    private volatile boolean auto;
    private boolean suspended;
    private volatile boolean shutdown;

    public RemoteMouseSession(RemoteGestureService svc) {
        this.svc = svc;
        this.wm = (WindowManager) svc.getSystemService(Context.WINDOW_SERVICE);
        ring.setStyle(Paint.Style.STROKE);
        ring.setStrokeWidth((float) RemoteCursor.RING_STROKE);
        ring.setColor(Color.BLACK);
        ring.setAntiAlias(false);
        arm.setStyle(Paint.Style.STROKE);
        arm.setStrokeWidth((float) RemoteCursor.CROSS_STROKE);
        arm.setColor(Color.BLACK);
        arm.setAntiAlias(false);
    }

    public boolean isActive() { return active; }
    public boolean isAuto() { return auto; }

    /** 窄带/WebView/null 根：网格读不到，自动改道光标。 */
    public void enterAuto(final String reason) {
        main.post(new Runnable() {
            @Override public void run() { enter(true, reason); }
        });
    }

    /** 用户把模式键切到鼠标态：主动进入。 */
    public void enterManual() {
        main.post(new Runnable() {
            @Override public void run() { enter(false, "mode"); }
        });
    }

    private void enter(boolean isAuto, String reason) {
        if (shutdown) return;
        if (active && auto != isAuto) {
            // 手动↔自动不叠两个会话：先撤再按新身份进。
            hideOverlay();
            active = false;
        }
        if (!active) {
            final RemoteScreenMetrics.Bounds b =
                    RemoteScreenMetrics.usable(wm, svc.getResources());
            cursor = new RemoteCursor(b.left, b.top, b.right, b.bottom);
            active = true;
            auto = isAuto;
            suspended = false;
            governor.reset();
            showOverlay();
        }
        Log.i(TAG, "MOUSE enter auto=" + (auto ? 1 : 0) + " reason=" + reason
                + " at " + cursor.x() + "," + cursor.y());
    }

    /**
     * 帧驱动的动作。tier 是步长档位 0/1/2（42 批：帧里只带档位，像素按屏宽算），
     * 手机不记步长状态——换机换屏自动适配，设备与手机不会出现两个真相。
     */
    public void handle(final RemoteDispatcher.Action action, final long tier) {
        main.post(new Runnable() {
            @Override public void run() { handleOnMain(action, (int) tier); }
        });
    }

    private void handleOnMain(RemoteDispatcher.Action a, int tier) {
        if (shutdown || a == null) return;
        if (!active) {
            enter(false, "frame");
        } else if (suspended) {
            // 挂起期间来了方向键：用户想继续操作，先把准星恢复出来。
            suspended = false;
            governor.reset();
            showOverlay();
            Log.i(TAG, "MOUSE resumed by key");
        }
        switch (a) {
            case MOUSE_UP:
                move(RemoteGridNavigator.Direction.UP, tier);
                break;
            case MOUSE_DOWN:
                move(RemoteGridNavigator.Direction.DOWN, tier);
                break;
            case MOUSE_LEFT:
                move(RemoteGridNavigator.Direction.LEFT, tier);
                break;
            case MOUSE_RIGHT:
                move(RemoteGridNavigator.Direction.RIGHT, tier);
                break;
            case MOUSE_TAP:
                tap();
                break;
            default:
                break;
        }
    }

    private void move(RemoteGridNavigator.Direction d, int tier) {
        if (cursor == null) return;
        final int step = RemoteCursor.stepPx(cursor.width(), tier);
        final int oldX = cursor.x(), oldY = cursor.y();
        final boolean moved = cursor.move(d, step);
        if (overlay != null) {
            if (moved) {
                // 39g：只刷旧位置 + 新位置两块脏矩形，各外扩 36 px 盖住 64 px 外圈。
                overlay.invalidate(oldX - 36, oldY - 36, oldX + 36, oldY + 36);
                overlay.invalidate(cursor.x() - 36, cursor.y() - 36,
                        cursor.x() + 36, cursor.y() + 36);
            } else {
                overlay.invalidate(); // 贴边没动：整页一次，把边缘压暗的残影抹掉
            }
        }
        Log.i(TAG, "MOUSE move " + d + " step=" + step + " tier=" + tier
                + " w=" + cursor.width()
                + " x=" + cursor.x() + " y=" + cursor.y() + (moved ? "" : " (edge)"));
    }

    /**
     * 坐标轻点。Path 必须有非零长度：只 moveTo 的空路径会被系统判无效，所以
     * 走 1 px 竖线、40 ms。返回值与完成回调都入日志——「发了」不等于「点了」。
     */
    private void tap() {
        if (cursor == null) return;
        final int x = cursor.x(), y = cursor.y();
        Path p = new Path();
        p.moveTo(x, y);
        p.lineTo(x, y + 1);
        boolean rc = false;
        try {
            GestureDescription.StrokeDescription stroke =
                    new GestureDescription.StrokeDescription(p, 0, TAP_MS);
            rc = svc.dispatchGesture(new GestureDescription.Builder().addStroke(stroke).build(),
                    new AccessibilityService.GestureResultCallback() {
                        @Override public void onCompleted(GestureDescription g) {
                            Log.i(TAG, "MOUSE tap done at " + x + "," + y);
                        }
                        @Override public void onCancelled(GestureDescription g) {
                            Log.i(TAG, "MOUSE tap cancelled at " + x + "," + y);
                        }
                    }, null);
        } catch (Throwable t) {
            Log.w(TAG, "MOUSE tap threw " + t.getClass().getSimpleName());
        }
        Log.i(TAG, "MOUSE tap rc=" + rc + " at " + x + "," + y);
        if (!rc) {
            // 轻点都没发出去：退回 37 批的盲滑，不静默吞。
            Log.i(TAG, "MOUSE tap fail -> blind swipe");
            svc.perform(RemoteDispatcher.Action.PAGE, 0L);
        }
    }

    /** 窗口变化：全屏视频撤准星，退出恢复。成对由 governor 保证。 */
    public void onWindowChange(final boolean fullscreen) {
        main.post(new Runnable() {
            @Override public void run() {
                if (!active) return;
                final RemoteOverlayGovernor.Op op =
                        governor.onWindow(true, overlayShowing, fullscreen);
                if (op == RemoteOverlayGovernor.Op.HIDE) {
                    suspended = true;
                    hideOverlay();
                    Log.i(TAG, "MOUSE overlay hidden: fullscreen");
                } else if (op == RemoteOverlayGovernor.Op.SHOW) {
                    suspended = false;
                    showOverlay();
                    Log.i(TAG, "MOUSE overlay restored: fullscreen exit");
                }
            }
        });
    }

    public void exit(String why) {
        main.post(new Runnable() {
            @Override public void run() { exitOnMain(why); }
        });
    }

    /** 只退自动改道的会话；手动鼠标态不受网格退出帧影响。 */
    public void exitAuto(String why) {
        main.post(new Runnable() {
            @Override public void run() {
                if (auto) exitOnMain(why);
            }
        });
    }

    private void exitOnMain(String why) {
        if (!active) return;
        active = false;
        auto = false;
        suspended = false;
        governor.reset();
        cursor = null;
        hideOverlay();
        Log.i(TAG, "MOUSE exit (" + why + "): crosshair removed");
    }

    public void shutdown() {
        shutdown = true;
        main.post(new Runnable() {
            @Override public void run() {
                active = false;
                auto = false;
                cursor = null;
                hideOverlay();
            }
        });
    }

    /* ---- 准星 ---- */

    private void showOverlay() {
        if (wm == null || shutdown || cursor == null) return;
        hideOverlay();
        final CrossView v = new CrossView(svc, this);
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
            Log.w(TAG, "MOUSE overlay add failed: " + t.getClass().getSimpleName());
            overlay = null;
            overlayShowing = false;
        }
    }

    private void hideOverlay() {
        if (!overlayShowing) return;
        overlayShowing = false;
        try {
            if (overlay != null) wm.removeView(overlay);
        } catch (Throwable ignored) {
            // 系统已收回窗口时 removeView 会抛：没有残留可清。
        }
        overlay = null;
    }

    /** 41 批大字准星：64 px 外圈（5 px 纯黑）+ 20 px 十字（3 px 纯黑）。
     *  尺寸取自 RemoteCursor 常量，宿主断言与绘制共用同一组数，不各写一份。 */
    private final class CrossView extends View {
        private final RemoteMouseSession src;

        CrossView(Context c, RemoteMouseSession src) {
            super(c);
            this.src = src;
        }

        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            final RemoteCursor cur = src.cursor;
            if (cur == null) return;
            final int x = cur.x(), y = cur.y();
            final float radius = RemoteCursor.RING_DIAMETER / 2f
                    - RemoteCursor.RING_STROKE / 2f;
            canvas.drawCircle(x, y, radius, ring);
            canvas.drawLine(x - RemoteCursor.CROSS_ARM, y,
                    x + RemoteCursor.CROSS_ARM, y, arm);
            canvas.drawLine(x, y - RemoteCursor.CROSS_ARM,
                    x, y + RemoteCursor.CROSS_ARM, arm);
        }
    }
}
