/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：38 批 网格遥控预研 —— 节点扫描的纯逻辑核（零 Android 依赖）。
 *       39 批 施工：判据由 isClickable 换成「isClickable || 动作表含 ACTION_CLICK」，
 *       容器粒度与视口上限随之上线。
 *
 * 为什么抽出来：真机上「扫描会不会崩」取决于 null 根、WebView 根、零尺寸节点、
 * 超深树这四类输入，而这四类在 JVM 上用一棵假树就能逐条喂；把遍历、截断、去重
 * 写在这里，Android 层只剩「把 AccessibilityNodeInfo 包成 Source」这一件事。
 * 与 35 批 RemoteSwipeGeometry、37 批 rm_tilt_logic.h 同一个理由：判据要能被咬住。
 *
 * 39 批判据为什么必须换（38 批真机铁证，不是猜测）：
 *   小红书首页 y=280~2492 整片卡片区 **0 框**，10 个框全落在顶/底导航。卡片是
 *   delegate-only 控件——`isClickable()` 返回 false，可点性藏在动作表的 ACTION_CLICK 里。
 *   只认 isClickable 等于「只认自己实现 onClick 的控件」，把整个 App 的主内容区漏掉。
 *   换判据后同一棵树上卡片全部入候选，粒度问题（B 站一张卡被切成两三个框）由
 *   容器规范化收口：外层卡片本身成了候选，包含且面积 ≥1.5× 的内层小框并入它。
 *
 * 口径（38 批令 §二·2 + 39 批令 §一·2）：
 *   深度 ≤ 12 层、节点上限 200（含不可点击节点，按**访问过的节点**计）；
 *   候选 = (isClickable || 动作表含 ACTION_CLICK) && enabled && bounds 有效；
 *   容器规范化 —— 包含且面积 ≥1.5× 则丢内层（内层多半是卡片里的文字/图标）；
 *   **bounds 面积 > 视口 80% 的容器不作候选**（防整屏吞成一个焦点；它的子节点照收）；
 *   自身包名与系统 UI/输入法窗口不入候选（active window 是他们时整页降级，见 decide）。
 *
 * 日志纪律：本类只暴露数量、bounds、className、packageName。
 * **绝不**读 text / contentDescription —— 不读就不会误落日志。
 *
 * English: pure scan core. 12-level depth cap, 200-node cap, candidate =
 * clickable OR carries ACTION_CLICK (39th batch: delegate-only widgets were the
 * whole reason Xiaohongshu showed zero boxes), container normalisation by
 * containment, 80 % viewport cap. No node text is ever read.
 */
package dev.readpico.push;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

public final class RemoteNodeScan {

    /** 深度上限（根为第 0 层）。 */
    public static final int MAX_DEPTH = 12;
    /** 访问节点上限（含不可点击节点）。 */
    public static final int MAX_NODES = 200;
    /** 触发容器规范化的面积比：外层 ≥ 内层 1.5 倍才认为「内层只是卡片里的一小块」。 */
    private static final double CONTAINER_RATIO = 1.5;
    /** 容器面积上限（占视口比例）：超过它就不是卡片，是列表/整屏。 */
    public static final double MAX_AREA_RATIO = 0.8;

    /** 自身包名：扫到自己没有意义，遥控面板自己就是候选会干扰判读。 */
    public static final String SELF_PKG = "dev.readpico.push";

    /**
     * 降级原因。与 38 批设计稿 §二 一一对应，另加 EXCLUDED（系统 UI / 输入法 / 自身）
     * 与 NARROW（40 批：候选全挤在顶部/底部 15% 的窄带，典型是播放器页面的返回条）。
     * 名字入日志，因此不写中文、不改措辞。
     */
    public enum Degrade { NONE, NULL_ROOT, WEBVIEW, SPARSE, EXCLUDED, NARROW }

    /** 40 批：窄带判据——候选中心全在 top 15% 之上或 bottom 15% 之下。 */
    public static final double NARROW_BAND = 0.15;

    private RemoteNodeScan() { }

    /** 节点来源。Android 侧用 AccessibilityNodeInfo 适配；宿主用假树。 */
    public interface Source {
        int childCount();
        Source child(int i);
        /** 自己实现了点击（onClick / setOnClickListener）。 */
        boolean clickable();
        /**
         * 动作表里有 ACTION_CLICK —— delegate-only 控件的可点性只在这里。
         * 39 批新增：38 批的真机读数证明漏掉这一条等于漏掉整个主内容区。
         */
        boolean hasClickAction();
        boolean enabled();
        /** {left, top, right, bottom}，屏幕坐标；取不到返回 null。 */
        int[] bounds();
        String className();
        String packageName();
    }

    /** 一个框。只带几何与身份，不带任何节点文本。 */
    public static final class Box {
        public final int left, top, right, bottom;
        public final String className;
        public final String packageName;

        Box(int[] b, String cls, String pkg) {
            this.left = b[0];
            this.top = b[1];
            this.right = b[2];
            this.bottom = b[3];
            this.className = cls == null ? "?" : cls;
            this.packageName = pkg == null ? "?" : pkg;
        }

        public int width() { return right - left; }
        public int height() { return bottom - top; }
        public int cx() { return (left + right) / 2; }
        public int cy() { return (top + bottom) / 2; }
        public long area() { return (long) Math.max(0, width()) * Math.max(0, height()); }

        /** 与视口有交集（滚出屏幕的卡片不算）。 */
        public boolean inViewport(int w, int h) {
            return w > 0 && h > 0 && right > 0 && bottom > 0 && left < w && top < h;
        }

        public boolean sameBounds(int l, int t, int r, int b) {
            return left == l && top == t && right == r && bottom == b;
        }

        /** 供日志用的单行；字段白名单之外什么都不带。 */
        public String toLog() {
            return "SCAN box=" + left + "," + top + "," + right + "," + bottom
                    + " pkg=" + packageName + " cls=" + className;
        }
    }

    /** 一次扫描的结果。 */
    public static final class Result {
        public boolean nullRoot;
        public int visited;
        public int truncated;      // 0/1：是否因深度或节点数被截断
        public int matched;        // 去重后的框数
        public int inViewport;     // 与视口有交集的框数
        /** 根节点的身份：降级判定用（WebView / 自身 / 系统窗口）。 */
        public String rootClass = "?";
        public String rootPkg = "?";
        public List<Box> boxes = new ArrayList<Box>();

        /** 一行摘要（入日志）。 */
        public String summary() {
            return "SCAN done nodes=" + visited + " boxes=" + matched
                    + " viewport=" + inViewport + " truncated=" + truncated
                    + (nullRoot ? " root=null" : " root=" + rootPkg);
        }
    }

    /**
     * 扫一棵树。root 为 null 不抛异常，返回 nullRoot=true 的空结果。
     * viewW/viewH 用于算视口；≤0 时视口数按 0 记（不做猜测）。
     */
    public static Result scan(Source root, int viewW, int viewH) {
        Result r = new Result();
        if (root == null) {
            r.nullRoot = true;
            return r;
        }
        r.rootClass = safeCls(root);
        r.rootPkg = safePkg(root, "?");
        List<Box> raw = new ArrayList<Box>();
        walk(root, 0, r, raw, null);
        r.boxes = normalize(raw, viewW, viewH);
        r.matched = r.boxes.size();
        r.inViewport = countInViewport(r.boxes, viewW, viewH);
        return r;
    }

    /**
     * 降级判定（38 批设计稿 §二，39 批落地）。顺序即优先级：先判「根本读不到」，
     * 再判「读到了但不是卡片网格」。
     */
    public static Degrade decide(Result r, int viewW, int viewH) {
        if (r == null || r.nullRoot) return Degrade.NULL_ROOT;
        if (r.rootClass != null && r.rootClass.contains("WebView")) return Degrade.WEBVIEW;
        if (isExcludedPackage(r.rootPkg)) return Degrade.EXCLUDED;
        if (r.inViewport < 2) return Degrade.SPARSE;
        if (allNarrow(r, viewW, viewH)) return Degrade.NARROW;
        return Degrade.NONE;
    }

    /**
     * 候选全在上下两条窄带里：这种界面（全屏播放器只留顶部返回条、底部工具栏）
     * 网格语义没有意义，40 批改道鼠标光标。只看视口内候选；没有候选时不判窄带
     * （那是 SPARSE 的职责，优先级更高）。
     */
    public static boolean allNarrow(Result r, int viewW, int viewH) {
        if (r == null || r.boxes == null || viewW <= 0 || viewH <= 0) return false;
        final int topBand = (int) (viewH * NARROW_BAND);
        final int bottomBand = viewH - topBand;
        boolean any = false;
        for (Box b : r.boxes) {
            if (!b.inViewport(viewW, viewH)) continue;
            any = true;
            final int cy = b.cy();
            if (cy >= topBand && cy <= bottomBand) return false;
        }
        return any;
    }

    /**
     * 自身 / 系统 UI / 输入法窗口不入候选。
     *
     * 这是一张**启发式黑名单**，不可能完备：active window 真落在这些包上的时候，
     * 网格本来也不该接管。漏掉的包由两处兜住——视口候选 <2 会降级，窗口变化会重扫。
     */
    public static boolean isExcludedPackage(String pkg) {
        if (pkg == null || pkg.length() == 0) return false;
        if (SELF_PKG.equals(pkg)) return true;
        if ("com.android.systemui".equals(pkg)) return true;
        if (pkg.contains("inputmethod")) return true;      // latin / sogou / gboard 等
        if (pkg.startsWith("com.android.input")) return true;
        return false;
    }

    private static boolean isCandidate(Source n) {
        return (safeClickable(n) || safeClickAction(n)) && safeEnabled(n);
    }

    private static void walk(Source n, int depth, Result r, List<Box> out, String inheritedPkg) {
        if (n == null) return;
        if (r.visited >= MAX_NODES) { r.truncated = 1; return; }
        r.visited++;

        String pkg = safePkg(n, inheritedPkg);
        int[] b = safeBounds(n);
        if (isCandidate(n) && valid(b) && !isExcludedPackage(pkg)) {
            out.add(new Box(b, safeCls(n), pkg));
        }

        int cc = safeChildCount(n);
        if (cc <= 0) return;
        if (depth + 1 > MAX_DEPTH) { r.truncated = 1; return; }

        for (int i = 0; i < cc; i++) {
            if (r.visited >= MAX_NODES) { r.truncated = 1; return; }
            Source c = null;
            try { c = n.child(i); } catch (Throwable ignored) { }
            walk(c, depth + 1, r, out, pkg);
        }
    }

    /**
     * 容器规范化 + 去重 + 视口上限：
     *   ① 视口面积 > 80% 的框**不作候选**（整屏可点的容器会把所有卡片吞成一格）；
     *      它照样在遍历里出现，只是被丢在门外，子节点不受牵连。
     *   ② 完全相同的 bounds 只留一个（同一卡片被内外两层同时标可点很常见）。
     *   ③ 外层包含内层且面积 ≥1.5× → 丢内层（内层多半是卡片里的文字/图标）。
     * 朴素 O(n²)，n≤200，40k 次比较可忽略。
     */
    static List<Box> normalize(List<Box> raw, int viewW, int viewH) {
        final long viewport = (long) Math.max(0, viewW) * Math.max(0, viewH);
        List<Box> kept = new ArrayList<Box>();
        Set<String> seen = new HashSet<String>();
        for (Box b : raw) {
            if (viewport > 0 && b.area() > (long) (viewport * MAX_AREA_RATIO)) continue;
            String key = b.left + "," + b.top + "," + b.right + "," + b.bottom;
            if (seen.add(key)) kept.add(b);
        }
        boolean[] drop = new boolean[kept.size()];
        for (int i = 0; i < kept.size(); i++) {
            for (int j = 0; j < kept.size(); j++) {
                if (i == j || drop[j]) continue;
                if (contains(kept.get(i), kept.get(j))
                        && kept.get(i).area() >= kept.get(j).area() * CONTAINER_RATIO) {
                    drop[j] = true;
                }
            }
        }
        List<Box> out = new ArrayList<Box>(kept.size());
        for (int i = 0; i < kept.size(); i++) if (!drop[i]) out.add(kept.get(i));
        return out;
    }

    private static boolean contains(Box outer, Box inner) {
        return outer.left <= inner.left && outer.top <= inner.top
                && outer.right >= inner.right && outer.bottom >= inner.bottom;
    }

    private static int countInViewport(List<Box> boxes, int w, int h) {
        if (w <= 0 || h <= 0) return 0;
        int n = 0;
        for (Box b : boxes) {
            if (b.inViewport(w, h)) n++;
        }
        return n;
    }

    private static boolean valid(int[] b) {
        return b != null && b.length >= 4 && b[2] > b[0] && b[3] > b[1];
    }

    private static int safeChildCount(Source n) {
        try { return Math.max(0, n.childCount()); } catch (Throwable t) { return 0; }
    }

    private static int[] safeBounds(Source n) {
        try { return n.bounds(); } catch (Throwable t) { return null; }
    }

    private static boolean safeClickable(Source n) {
        try { return n.clickable(); } catch (Throwable t) { return false; }
    }

    private static boolean safeClickAction(Source n) {
        try { return n.hasClickAction(); } catch (Throwable t) { return false; }
    }

    private static boolean safeEnabled(Source n) {
        try { return n.enabled(); } catch (Throwable t) { return false; }
    }

    private static String safeCls(Source n) {
        try { return n.className(); } catch (Throwable t) { return null; }
    }

    private static String safePkg(Source n, String inherited) {
        try {
            String p = n.packageName();
            return p != null && p.length() > 0 ? p : inherited;
        } catch (Throwable t) {
            return inherited;
        }
    }
}
