/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：38 批 网格遥控预研 —— 节点扫描的纯逻辑核（零 Android 依赖）。
 *
 * 为什么抽出来：真机上「扫描会不会崩」取决于 null 根、WebView 根、零尺寸节点、
 * 超深树这四类输入，而这四类在 JVM 上用一棵假树就能逐条喂；把遍历、截断、去重
 * 写在这里，Android 层只剩「把 AccessibilityNodeInfo 包成 Source」这一件事。
 * 与 35 批 RemoteSwipeGeometry、37 批 rm_tilt_logic.h 同一个理由：判据要能被咬住。
 *
 * 口径（38 批令 §二·2）：
 *   深度 ≤ 12 层、节点上限 200（含不可点击节点，按**访问过的节点**计）；
 *   只收 clickable && enabled 且 bounds 有效的节点；
 *   clickable 落在子节点时向容器规范化 —— 用「包含且面积 ≥1.5× 则丢内层」实现，
 *   外层容器即卡片，内层小按钮不再重复计数；
 *   视口数 = 与 [0,0,viewW,viewH] 有交集的框数（滚出屏幕的卡片也算进总数，
 *   但不算视口，供 39 批判断「要不要先滚一屏」）。
 *
 * 日志纪律：本类只暴露数量、bounds、className、packageName。
 * **绝不**读 text / contentDescription —— 不读就不会误落日志。
 *
 * English: pure scan core. 12-level depth cap, 200-node cap, clickable+enabled
 * filter, container normalisation by containment, viewport count. No node text
 * is ever read, so it cannot leak into logs.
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

    private RemoteNodeScan() { }

    /** 节点来源。Android 侧用 AccessibilityNodeInfo 适配；宿主用假树。 */
    public interface Source {
        int childCount();
        Source child(int i);
        boolean clickable();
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
        public List<Box> boxes = new ArrayList<Box>();

        /** 一行摘要（入日志）。 */
        public String summary() {
            return "SCAN done nodes=" + visited + " boxes=" + matched
                    + " viewport=" + inViewport + " truncated=" + truncated
                    + (nullRoot ? " root=null" : "");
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
        List<Box> raw = new ArrayList<Box>();
        walk(root, 0, r, raw, null);
        r.boxes = normalize(raw);
        r.matched = r.boxes.size();
        r.inViewport = countInViewport(r.boxes, viewW, viewH);
        return r;
    }

    private static void walk(Source n, int depth, Result r, List<Box> out, String inheritedPkg) {
        if (n == null) return;
        if (r.visited >= MAX_NODES) { r.truncated = 1; return; }
        r.visited++;

        String pkg = safePkg(n, inheritedPkg);
        int[] b = safeBounds(n);
        if (safeClickable(n) && safeEnabled(n) && valid(b)) {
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
     * 容器规范化 + 去重：
     *   ① 完全相同的 bounds 只留一个（同一卡片被内外两层同时标 clickable 很常见）；
     *   ② 外层包含内层且面积 ≥1.5× → 丢内层（内层多半是卡片里的文字/图标）。
     * 朴素 O(n²)，n≤200，40k 次比较可忽略。
     */
    static List<Box> normalize(List<Box> raw) {
        List<Box> kept = new ArrayList<Box>();
        Set<String> seen = new HashSet<String>();
        for (Box b : raw) {
            String key = b.left + "," + b.top + "," + b.right + "," + b.bottom;
            if (seen.add(key)) kept.add(b);
        }
        boolean[] drop = new boolean[kept.size()];
        for (int i = 0; i < kept.size(); i++) {
            for (int j = 0; j < kept.size(); j++) {
                if (i == j || drop[j]) continue;
                if (contains(kept.get(i), kept.get(j))
                        && area(kept.get(i)) >= area(kept.get(j)) * CONTAINER_RATIO) {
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

    private static long area(Box b) {
        return (long) Math.max(0, b.width()) * Math.max(0, b.height());
    }

    private static int countInViewport(List<Box> boxes, int w, int h) {
        if (w <= 0 || h <= 0) return 0;
        int n = 0;
        for (Box b : boxes) {
            if (b.right > 0 && b.bottom > 0 && b.left < w && b.top < h) n++;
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
