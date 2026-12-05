/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：39 批 —— 网格遥控的焦点导航核（纯逻辑，零 Android 依赖）。
 *
 * 为什么又是「抽一个纯类」：39 批最容易错的两处——**焦点移动的几何**与**扫描失效的
 * 时间口径**——都不需要 Android 就能完整咬住。宿主给一组假框、给一个假时钟，就能逐条
 * 断言「向右落到哪一格」「边界不动」「5 s 后必须重扫」。Android 壳只剩三件事：抓根、
 * 画框、点一下。
 *
 * 三条口径：
 *   ① 缓存只存**视口内**候选（滚出屏幕的卡片留着也点不到，留着只会让焦点跑到看不见
 *      的地方）；
 *   ② 阅读顺序 = 先按 top 分带（容差 24 px），带内按 left —— 网格与瀑布流都不会把
 *      同一行的两张卡排到两行去；next/prev 走这条顺序，四向移动走几何方向锥；
 *   ③ 扫描结果 5 s 过期（38 批设计稿 §二 的判定缓存口径）。过期不等于清空：旧框还能
 *      画，但下一次动作必须先重扫——这样重扫失败时屏幕不会先闪成空白。
 *
 * English: focus navigation core for grid remote. Caches viewport candidates only,
 * orders them in reading order, moves by a 45-degree direction cone, and expires
 * the scan after 5 s so a stale tree never silently drives a click.
 */
package dev.readpico.push;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;

import com.cere.readpico.wallpaper.RemoteDispatcher;

public final class RemoteGridNavigator {

    /** 扫描结果有效期：超过即需重扫（动作前判，不等定时器）。 */
    public static final long STALE_MS = 5000L;
    /** 同一行的 top 容差：卡片高度差在这一带内仍算一行。 */
    static final int ROW_TOL = 24;

    public enum Direction { LEFT, RIGHT, UP, DOWN }

    private final List<RemoteNodeScan.Box> boxes = new ArrayList<RemoteNodeScan.Box>();
    private int focus = -1;
    private RemoteNodeScan.Degrade degrade = RemoteNodeScan.Degrade.NULL_ROOT;
    /** 扫描时刻。确认重试的 worker 会调 invalidate()，故 volatile（只此一处跨线程写）。 */
    private volatile long scannedAt = -1L;
    private int viewW;
    private int viewH;

    /** 清空（服务解绑 / 退出网格）：焦点与缓存一起归零，降级态回到「没数据」。 */
    public void clear() {
        boxes.clear();
        focus = -1;
        degrade = RemoteNodeScan.Degrade.NULL_ROOT;
        scannedAt = -1L;
    }

    /**
     * 吃一次扫描结果。降级判定在这里落定，**之后所有动作都先问 degrade**：
     * 降级态下缓存清空，绝不留着上一页的框去点新页面。
     */
    public void applyScan(RemoteNodeScan.Result r, int w, int h, long nowMs) {
        viewW = w;
        viewH = h;
        scannedAt = nowMs;
        degrade = RemoteNodeScan.decide(r, w, h);

        // 重扫（例如确认失败后重试）时若原焦点还在同一位置，保持焦点不动——
        // 否则每次重扫都把焦点弹回第一格，用户会以为「按了没反应」。
        RemoteNodeScan.Box keep = focused();
        boxes.clear();
        focus = -1;
        if (degrade != RemoteNodeScan.Degrade.NONE) return;

        for (RemoteNodeScan.Box b : r.boxes) {
            if (b.inViewport(w, h)) boxes.add(b);
        }
        if (boxes.isEmpty()) {
            degrade = RemoteNodeScan.Degrade.SPARSE;
            return;
        }
        sortReadingOrder();
        if (keep != null) {
            for (int i = 0; i < boxes.size(); i++) {
                if (boxes.get(i).sameBounds(keep.left, keep.top, keep.right, keep.bottom)) {
                    focus = i;
                    return;
                }
            }
        }
        focus = 0;
    }

    /** 缓存是否过期；从未扫过也算过期。 */
    public boolean stale(long nowMs) {
        return scannedAt < 0 || nowMs - scannedAt > STALE_MS;
    }

    /** 标脏：窗口变化 / 确认失败重试后调用，下一次动作一定重扫。框留着继续画（不清屏）。 */
    public void invalidate() {
        scannedAt = -1L;
    }

    /** 只读快照（overlay 绘制用）：复制一份，视图不持有导航器的内部列表。 */
    public List<RemoteNodeScan.Box> snapshot() {
        return new ArrayList<RemoteNodeScan.Box>(boxes);
    }

    public long scannedAt() { return scannedAt; }

    public RemoteNodeScan.Degrade degrade() { return degrade; }

    /** 能走网格语义：没降级且至少有一格。 */
    public boolean usable() {
        return degrade == RemoteNodeScan.Degrade.NONE && !boxes.isEmpty();
    }

    public int count() { return boxes.size(); }

    public int focusIndex() { return focus; }

    public RemoteNodeScan.Box focused() {
        return focus >= 0 && focus < boxes.size() ? boxes.get(focus) : null;
    }

    public int viewW() { return viewW; }

    public int viewH() { return viewH; }

    /**
     * 几何最近邻四向移动。方向锥 ±45°（|横向偏移| ≤ |前向距离|），锥内取
     * 「前向距离 + 2×横向偏移」最小者：既保证一格一格走，又不会斜着跳过近邻。
     * 边界（锥内无候选）返回 false，焦点不动——不崩、不绕回。
     */
    public boolean move(Direction d) {
        if (focus < 0 || focus >= boxes.size()) return false;
        final RemoteNodeScan.Box cur = boxes.get(focus);
        int best = -1;
        long bestScore = Long.MAX_VALUE;
        for (int i = 0; i < boxes.size(); i++) {
            if (i == focus) continue;
            final RemoteNodeScan.Box c = boxes.get(i);
            final int dx = c.cx() - cur.cx();
            final int dy = c.cy() - cur.cy();
            if (!inCone(d, dx, dy)) continue;
            final long score = score(d, dx, dy);
            if (score < bestScore) {
                bestScore = score;
                best = i;
            }
        }
        if (best < 0) return false;
        focus = best;
        return true;
    }

    private static boolean inCone(Direction d, int dx, int dy) {
        switch (d) {
            case RIGHT: return dx > 0 && Math.abs(dy) <= dx;
            case LEFT:  return dx < 0 && Math.abs(dy) <= -dx;
            case DOWN:  return dy > 0 && Math.abs(dx) <= dy;
            case UP:    return dy < 0 && Math.abs(dx) <= -dy;
            default:    return false;
        }
    }

    private static long score(Direction d, int dx, int dy) {
        switch (d) {
            case RIGHT: return (long) dx + 2L * Math.abs(dy);
            case LEFT:  return (long) -dx + 2L * Math.abs(dy);
            case DOWN:  return (long) dy + 2L * Math.abs(dx);
            case UP:    return (long) -dy + 2L * Math.abs(dx);
            default:    return Long.MAX_VALUE;
        }
    }

    /** 阅读顺序下一格（ev10 = next）。已在末尾返回 false，不绕回第一格。 */
    public boolean next() {
        if (boxes.isEmpty()) return false;
        if (focus < 0) { focus = 0; return true; }
        if (focus + 1 >= boxes.size()) return false;
        focus++;
        return true;
    }

    /** 阅读顺序上一格（ev11 = prev）。已在首格返回 false。 */
    public boolean prev() {
        if (boxes.isEmpty()) return false;
        if (focus < 0) { focus = 0; return true; }
        if (focus <= 0) return false;
        focus--;
        return true;
    }

    /** 按 bounds 找框（确认重扫后按位置认出同一格）；找不到返回 -1。 */
    public int indexOf(int left, int top, int right, int bottom) {
        for (int i = 0; i < boxes.size(); i++) {
            if (boxes.get(i).sameBounds(left, top, right, bottom)) return i;
        }
        return -1;
    }

    /**
     * 降级时的替代动作：网格动作全部改走**盲滑**（38 批设计稿 §三·1）。
     * GRID_PREV → 下滑（param=1）；GRID_NEXT / GRID_CONFIRM → 上滑（param=0）——
     * 降级界面没有焦点可确认，上滑是「往下看一条」唯一不会造成误操作的动作。
     */
    public static long fallbackSwipe(RemoteDispatcher.Action a) {
        return a == RemoteDispatcher.Action.GRID_PREV ? 1L : 0L;
    }

    /** 阅读顺序：top 分带（容差 ROW_TOL），带内按 left，再按面积从大到小稳定兜底。 */
    void sortReadingOrder() {
        Collections.sort(boxes, new Comparator<RemoteNodeScan.Box>() {
            @Override public int compare(RemoteNodeScan.Box a, RemoteNodeScan.Box b) {
                final int dt = a.top - b.top;
                if (Math.abs(dt) > ROW_TOL) return dt;
                final int dl = a.left - b.left;
                if (dl != 0) return dl;
                return a.top - b.top;
            }
        });
    }
}
