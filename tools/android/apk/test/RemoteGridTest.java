/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：39 批 · 组 37d / 37e / 37f —— 网格导航与确认的宿主用例（零 Android）。
 *
 * 37d 确认：ACTION_CLICK 的 boolean 必须入日志；节点失效 → 重扫一次 → 重试一次 →
 *     仍失败才提示。删掉「把返回值写进日志」这一句，本节立刻红——判据咬的是那句
 *     记录本身，不是「点过了」。
 * 37e 焦点：四向最近邻（方向锥 ±45°）、单步一格、边界不动、阅读顺序 next/prev。
 * 37f 降级：四类触发判定 + 缓存 5 s 过期 + 窗口变化后重扫即自愈；降级动作全部
 *     改走盲滑（GRID_PREV→下滑，其余→上滑）。
 *
 * 「固件零感」不在本文件：那是一条结构事实（固件照发原帧、不感知手机降级），
 * 由 tools/check_39_gridremote.py 在源码层咬。
 */
package dev.readpico.push;

import java.util.ArrayList;
import java.util.List;

import com.cere.readpico.wallpaper.RemoteDispatcher;

public final class RemoteGridTest {

    private static int pass;
    private static int fail;

    private static void check(boolean ok, String msg) {
        if (ok) { pass++; System.out.println("[PASS] " + msg); }
        else { fail++; System.out.println("[FAIL] " + msg); }
    }

    private static RemoteNodeScan.Box box(int l, int t, int r, int b) {
        return new RemoteNodeScan.Box(new int[] {l, t, r, b}, "android.view.View", "com.example");
    }

    /** 造一次扫描结果。degrade 由 decide 判，不在造数据时指定。 */
    private static RemoteNodeScan.Result result(String rootClass, String rootPkg,
                                                List<RemoteNodeScan.Box> boxes, int inViewport) {
        RemoteNodeScan.Result r = new RemoteNodeScan.Result();
        r.rootClass = rootClass;
        r.rootPkg = rootPkg;
        r.boxes = boxes;
        r.matched = boxes.size();
        r.inViewport = inViewport;
        return r;
    }

    /** 3×3 网格：每格 300×300，间距 40（视口 1080×1920）。 */
    private static List<RemoteNodeScan.Box> grid9() {
        List<RemoteNodeScan.Box> l = new ArrayList<RemoteNodeScan.Box>();
        for (int row = 0; row < 3; row++) {
            for (int col = 0; col < 3; col++) {
                int x = col * 340;
                int y = row * 340;
                l.add(box(x, y, x + 300, y + 300));
            }
        }
        return l;
    }

    public static void main(String[] args) {
        // ── 37d：确认返回值与失效重试 ────────────────────────────────────────
        final RemoteNodeScan.Box target = box(40, 200, 500, 600);

        final int[] rescans = {0};
        RemoteGridConfirm.Outcome o1 = RemoteGridConfirm.run(target,
                new RemoteGridConfirm.Click() {
                    int n;
                    @Override public Boolean click(RemoteNodeScan.Box b) {
                        return ++n == 1 ? null : Boolean.TRUE;
                    }
                },
                new RemoteGridConfirm.Rescan() {
                    @Override public void rescan() { rescans[0]++; }
                });
        check(o1.ok && o1.attempts == 2 && rescans[0] == 1
                        && "GRID click rc=true retry=1".equals(o1.log),
                "37d 节点失效 → 重扫 1 次、重试 1 次后成功；日志逐字 \"GRID click rc=true retry=1\"");

        RemoteGridConfirm.Outcome o2 = RemoteGridConfirm.run(target,
                new RemoteGridConfirm.Click() {
                    @Override public Boolean click(RemoteNodeScan.Box b) { return Boolean.FALSE; }
                },
                new RemoteGridConfirm.Rescan() {
                    @Override public void rescan() { }
                });
        check(!o2.ok && o2.attempts == 1 && "GRID click rc=false".equals(o2.log)
                        && o2.hint().contains("拒绝"),
                "37d 系统拒绝（rc=false）→ 不重试、日志带 rc=false、提示区分「系统拒绝」");

        final int[] rescans3 = {0};
        RemoteGridConfirm.Outcome o3 = RemoteGridConfirm.run(target,
                new RemoteGridConfirm.Click() {
                    @Override public Boolean click(RemoteNodeScan.Box b) { return null; }
                },
                new RemoteGridConfirm.Rescan() {
                    @Override public void rescan() { rescans3[0]++; }
                });
        check(!o3.ok && o3.attempts == 2 && rescans3[0] == 1
                        && "GRID click rc=none retry=1".equals(o3.log)
                        && o3.hint().contains("失效"),
                "37d 两次都点不到节点 → 日志 rc=none retry=1、提示「目标已失效」（不无限重试）");

        RemoteGridConfirm.Outcome o4 = RemoteGridConfirm.run(target,
                new RemoteGridConfirm.Click() {
                    @Override public Boolean click(RemoteNodeScan.Box b) { return Boolean.TRUE; }
                },
                new RemoteGridConfirm.Rescan() {
                    @Override public void rescan() { }
                });
        check(o4.ok && o4.attempts == 1 && "GRID click rc=true".equals(o4.log)
                        && !o4.log.contains("retry"),
                "37d 一次点中 → 日志 \"GRID click rc=true\"（无 retry 尾巴）");

        // ── 37e：四向最近邻 / 单步一格 / 边界 ────────────────────────────────
        RemoteGridNavigator nav = new RemoteGridNavigator();
        nav.applyScan(result("android.widget.FrameLayout", "com.example", grid9(), 9),
                1080, 1920, 1000L);
        check(nav.usable() && nav.count() == 9 && nav.focusIndex() == 0,
                "37e 3×3 网格 → 9 格、初始焦点在第一格");

        final boolean right1 = nav.move(RemoteGridNavigator.Direction.RIGHT);
        check(right1 && nav.focusIndex() == 1, "37e 向右：0 → 1（单步一格，不跳到 2）");
        final boolean down1 = nav.move(RemoteGridNavigator.Direction.DOWN);
        check(down1 && nav.focusIndex() == 4, "37e 向下：1 → 4（同一列下一行）");
        final boolean down2 = nav.move(RemoteGridNavigator.Direction.DOWN);
        check(down2 && nav.focusIndex() == 7, "37e 向下：4 → 7");
        final boolean down3 = nav.move(RemoteGridNavigator.Direction.DOWN);
        check(!down3 && nav.focusIndex() == 7, "37e 底行再向下：不动、不崩（边界）");
        final boolean left3 = nav.move(RemoteGridNavigator.Direction.LEFT);
        check(left3 && nav.focusIndex() == 6, "37e 向左：7 → 6（行内左移一格）");
        final boolean left4 = nav.move(RemoteGridNavigator.Direction.LEFT);
        check(!left4 && nav.focusIndex() == 6, "37e 首列再向左：不动（边界，不绕回）");
        final boolean up1 = nav.move(RemoteGridNavigator.Direction.UP);
        check(up1 && nav.focusIndex() == 3, "37e 向上：6 → 3（同一列上一行）");

        // 阅读顺序：next/prev 按行优先，跨越行尾/行首也各只走一格。
        // 换一个新导航器：applyScan 会保留「同一位置的焦点」（重扫不弹回第一格），
        // 这里要测的是从第一格起的顺序，故不复用上面焦点已经跑到 3 的那个实例。
        RemoteGridNavigator nav2 = new RemoteGridNavigator();
        nav2.applyScan(result("android.widget.FrameLayout", "com.example", grid9(), 9),
                1080, 1920, 2000L);
        check(!nav2.prev() && nav2.focusIndex() == 0, "37e 首格 prev → 不动（不绕回末格）");
        nav2.next(); nav2.next();                     // 0→1→2
        final boolean crossed = nav2.next() && nav2.focusIndex() == 3;
        check(crossed, "37e 行尾 next → 下一行首格（2 → 3），阅读顺序是行优先");

        // 重扫保焦点：同一块区域重扫后焦点不弹回第一格（确认失败重试的体验依据）。
        nav2.next();                                  // 3 → 4
        final int before = nav2.focusIndex();
        nav2.applyScan(result("android.widget.FrameLayout", "com.example", grid9(), 9),
                1080, 1920, 2500L);
        check(before == 4 && nav2.focusIndex() == 4,
                "37e 重扫保焦点：4 → 重扫后仍在 4（不弹回第一格）");

        // ── 37f：降级四类触发 + 过期 + 自愈 ──────────────────────────────────
        RemoteGridNavigator d = new RemoteGridNavigator();
        d.applyScan(null, 1080, 1920, 1000L);
        final boolean nullRoot = d.degrade() == RemoteNodeScan.Degrade.NULL_ROOT && !d.usable();

        RemoteNodeScan.Result web = result("android.webkit.WebView", "com.xingin.xhs",
                new ArrayList<RemoteNodeScan.Box>(), 0);
        d.applyScan(web, 1080, 1920, 2000L);
        final boolean webview = d.degrade() == RemoteNodeScan.Degrade.WEBVIEW;

        List<RemoteNodeScan.Box> one = new ArrayList<RemoteNodeScan.Box>();
        one.add(box(0, 300, 1080, 900));
        d.applyScan(result("android.widget.FrameLayout", "com.example", one, 1), 1080, 1920, 3000L);
        final boolean sparse = d.degrade() == RemoteNodeScan.Degrade.SPARSE;

        d.applyScan(result("android.widget.FrameLayout", "com.android.systemui", grid9(), 9),
                1080, 1920, 4000L);
        final boolean excluded = d.degrade() == RemoteNodeScan.Degrade.EXCLUDED;

        check(nullRoot && webview && sparse && excluded,
                "37f 降级四触发：null 根 / WebView 根 / 视口候选 <2 / 系统窗口（EXCLUDED）");

        check(RemoteGridNavigator.fallbackSwipe(RemoteDispatcher.Action.GRID_PREV) == 1L
                        && RemoteGridNavigator.fallbackSwipe(RemoteDispatcher.Action.GRID_NEXT) == 0L
                        && RemoteGridNavigator.fallbackSwipe(RemoteDispatcher.Action.GRID_CONFIRM) == 0L,
                "37f 降级动作全部改走盲滑：prev→下滑(1)，next/confirm→上滑(0)");

        // 自愈：窗口变化 invalidate 后，同一块区域重扫一次就回到网格态。
        d.applyScan(result("android.widget.FrameLayout", "com.example", grid9(), 9),
                1080, 1920, 5000L);
        final boolean recovered = d.usable() && d.degrade() == RemoteNodeScan.Degrade.NONE;
        d.invalidate();
        final boolean invalid = d.stale(5001L);
        d.applyScan(result("android.widget.FrameLayout", "com.example", grid9(), 9),
                1080, 1920, 5500L);
        check(recovered && invalid && d.usable(),
                "37f 自愈：此前降级的界面重扫出网格后自动回到 GRID_OK（invalidated → rescan）");

        // 5 s 过期：判据是「超过 5000 ms」，不是「等于」。
        RemoteGridNavigator t = new RemoteGridNavigator();
        t.applyScan(result("android.widget.FrameLayout", "com.example", grid9(), 9),
                1080, 1920, 10000L);
        check(!t.stale(15000L) && t.stale(15001L),
                "37f 缓存 5 s 过期：10000 ms 扫描 → 15000 尚新、15001 过期");

        // ════════ 组 38（40 批：光标几何 / 全屏挂起 / 窄带）════════

        // 39f/39g · 光标：中心起步、步长恒定、36 px 钳制（64 px 圈不出屏）、可见性常量。
        RemoteCursor cur = new RemoteCursor(1080, 1920);
        check(cur.x() == 540 && cur.y() == 960,
                "39f 光标起点 = 可用区中心 (540,960)");
        cur.move(RemoteGridNavigator.Direction.RIGHT, 80);
        check(cur.x() == 620 && cur.y() == 960,
                "39f 一步 80 px：RIGHT 540→620，纵向不动（步长恒定）");
        for (int i = 0; i < 100; i++) cur.move(RemoteGridNavigator.Direction.RIGHT, 80);
        check(cur.x() == 1044, "39f 右边界钳制 x=1044（1080−36），推 100 次也不出屏");
        for (int i = 0; i < 100; i++) cur.move(RemoteGridNavigator.Direction.LEFT, 80);
        check(cur.x() == 36, "39f 左边界钳制 x=36");
        for (int i = 0; i < 100; i++) cur.move(RemoteGridNavigator.Direction.UP, 80);
        final boolean upEdge = cur.y() == 36;
        for (int i = 0; i < 100; i++) cur.move(RemoteGridNavigator.Direction.DOWN, 80);
        check(upEdge && cur.y() == 1884, "39f 上/下边界钳制 y=36 / y=1884（1920−36）");
        cur.center();
        cur.move(RemoteGridNavigator.Direction.LEFT, 40);
        check(cur.x() == 500, "39f 步长 40 档：中心左移一格 540→500（步长来自帧，不写死）");
        cur.center();
        cur.move(RemoteGridNavigator.Direction.LEFT, 20);
        check(cur.x() == 520, "39f 步长 20 档：中心左移 540→520");

        // 39g · 光标可见性：外圈 ≥60 px、线宽 ≥4 px、十字臂 ≥20/线宽 ≥3（纯黑由绘制层保证）。
        check(RemoteCursor.EDGE_MARGIN == 36
                        && RemoteCursor.RING_DIAMETER >= 60 && RemoteCursor.RING_STROKE >= 4
                        && RemoteCursor.CROSS_ARM >= 20 && RemoteCursor.CROSS_STROKE >= 3,
                "39g 光标可见性：64 px 外圈 / 5 px 线宽 / 20 px 十字 / 3 px 线宽 / 36 px 边距");

        // 小屏兜底：可用区 < 72 px（2×36）时光标落中心而不是负数。
        RemoteCursor tiny = new RemoteCursor(0, 0, 20, 20);
        check(tiny.x() == 10 && tiny.y() == 10, "39f 可用区过窄时落中心（不产生负坐标）");

        // 40a · 步长自适应：档 0/1/2 = W/12、W/24、W/48，夹 [20, 320]。
        check(RemoteCursor.stepPx(1080, 0) == 90
                        && RemoteCursor.stepPx(1080, 1) == 45
                        && RemoteCursor.stepPx(1080, 2) == 22,
                "40a 手机 1080：90 / 45 / 22（默认档 ≈ 41 批 80 px 手感，不回退）");
        check(RemoteCursor.stepPx(2960, 0) == 247
                        && RemoteCursor.stepPx(2960, 1) == 123
                        && RemoteCursor.stepPx(2960, 2) == 62,
                "40a S9U 2960：247 / 123 / 62（默认档横穿一屏约 12 次按键）");
        check(RemoteCursor.stepPx(100, 2) == 20 && RemoteCursor.stepPx(9000, 0) == 320,
                "40a 极端宽/窄夹在 [20, 320]（小屏不过小、宽屏不过大）");
        cur.center();
        cur.move(RemoteGridNavigator.Direction.RIGHT, RemoteCursor.stepPx(cur.width(), 0));
        check(cur.x() == 630, "40a 端到端：1080 屏档 0 一步 90 px（540→630）");

        // 38h · overlay 全屏挂起/恢复：HIDE 与 SHOW 成对、无残留。
        RemoteOverlayGovernor gov = new RemoteOverlayGovernor();
        RemoteOverlayGovernor.Op in = gov.onWindow(true, true, true);
        RemoteOverlayGovernor.Op stay = gov.onWindow(true, false, true);
        RemoteOverlayGovernor.Op out = gov.onWindow(true, false, false);
        RemoteOverlayGovernor.Op idle = gov.onWindow(true, true, false);
        int hides = (in == RemoteOverlayGovernor.Op.HIDE ? 1 : 0);
        int shows = (out == RemoteOverlayGovernor.Op.SHOW ? 1 : 0);
        check(in == RemoteOverlayGovernor.Op.HIDE && stay == RemoteOverlayGovernor.Op.NONE
                        && out == RemoteOverlayGovernor.Op.SHOW
                        && idle == RemoteOverlayGovernor.Op.NONE
                        && hides == shows && !gov.suspended(),
                "38h 进全屏撤一次、退全屏恢复一次，HIDE/SHOW 成对且无残留");

        // 38h · 全屏媒体：两个条件缺一不可（纯判定）。
        int[] full = {0, 0, 1080, 1920};
        int[] belowBar = {0, 80, 1080, 1840};
        java.util.List<String> video = java.util.Arrays.asList(
                "android.widget.FrameLayout", "android.view.SurfaceView");
        java.util.List<String> feed = java.util.Arrays.asList(
                "android.widget.FrameLayout", "androidx.recyclerview.widget.RecyclerView");
        check(RemoteFullscreen.looksFullscreenVideo(full, 1080, 1920, video)
                        && RemoteFullscreen.looksFullscreenVideo(belowBar, 1080, 1920, video)
                        && !RemoteFullscreen.looksFullscreenVideo(full, 1080, 1920, feed)
                        && !RemoteFullscreen.looksFullscreenVideo(new int[]{0, 0, 1080, 900},
                        1080, 1920, video),
                "38h 全屏媒体：铺满可视区 + 视频表面类，缺一则不判（列表预览/半屏播放器不误撤）");

        // 会话没开时窗口变化不得发指令（避免无会话的 overlay 幽灵）。
        RemoteOverlayGovernor idleGov = new RemoteOverlayGovernor();
        check(idleGov.onWindow(false, true, true) == RemoteOverlayGovernor.Op.NONE,
                "38h 会话未开：全屏事件不产生 HIDE（没有东西可撤）");

        System.out.println("RemoteGridTest 结果 / result: " + pass + " checks, " + fail + " failed");
        if (fail != 0) System.exit(1);
    }
}
