/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：38 批 · 组 36c —— 节点扫描四种边界输入的宿主用例（零 Android）。
 *
 * 四种必须在真机前就证明「不崩」的输入（38 批令 §四）：
 *   ① root=null（安全窗口 / 输入法覆盖 / 目标 App 拒绝）
 *   ② 根是 WebView（小红书/浏览器常见）
 *   ③ 满树零尺寸节点（不可见容器：bounds 0,0,0,0）
 *   ④ 深树超 12 层（截断而不是栈溢出）
 * 另加两条口径：容器规范化（外层卡片 + 内层小按钮只算一个）与 200 节点上限。
 */
package dev.readpico.push;

import java.util.ArrayList;
import java.util.List;

public final class RemoteNodeScanTest {

    private static int pass;
    private static int fail;

    private static void check(boolean ok, String msg) {
        if (ok) { pass++; System.out.println("[PASS] " + msg); }
        else { fail++; System.out.println("[FAIL] " + msg); }
    }

    /** 假节点。字段与 Source 一一对应，不涉及任何 Android 类型。 */
    private static final class Fake implements RemoteNodeScan.Source {
        int[] b;
        String cls = "android.view.View";
        String pkg = "com.example";
        boolean clickable;
        boolean enabled = true;
        final List<Fake> kids = new ArrayList<Fake>();

        Fake(int l, int t, int r, int bb) { b = new int[] {l, t, r, bb}; }
        Fake cls(String c) { cls = c; return this; }
        Fake click(boolean v) { clickable = v; return this; }
        Fake kid(Fake c) { kids.add(c); return this; }

        @Override public int childCount() { return kids.size(); }
        @Override public RemoteNodeScan.Source child(int i) { return kids.get(i); }
        @Override public boolean clickable() { return clickable; }
        @Override public boolean enabled() { return enabled; }
        @Override public int[] bounds() { return b; }
        @Override public String className() { return cls; }
        @Override public String packageName() { return pkg; }
    }

    public static void main(String[] args) {
        // ① root=null
        RemoteNodeScan.Result r1 = RemoteNodeScan.scan(null, 1080, 1920);
        check(r1.nullRoot && r1.matched == 0 && r1.visited == 0,
                "36c-① root=null → 空结果、不抛异常");

        // ② WebView 根（无子节点）
        Fake web = new Fake(0, 0, 1080, 1920).cls("android.webkit.WebView");
        RemoteNodeScan.Result r2 = RemoteNodeScan.scan(web, 1080, 1920);
        check(!r2.nullRoot && r2.visited == 1 && r2.matched == 0 && r2.truncated == 0,
                "36c-② WebView 根、零子节点 → visited=1、框=0、不崩");

        // ③ 满树零尺寸节点（30 个 bounds=0 的不可点击容器）
        Fake empty = new Fake(0, 0, 0, 0);
        for (int i = 0; i < 30; i++) empty.kid(new Fake(0, 0, 0, 0));
        RemoteNodeScan.Result r3 = RemoteNodeScan.scan(empty, 1080, 1920);
        check(r3.matched == 0 && r3.inViewport == 0 && r3.visited == 31,
                "36c-③ 零尺寸节点 31 个 → 全部丢弃（无 0 面积框）");

        // ④ 深树 30 层，第 25 层放一个可点击节点
        Fake deep = new Fake(0, 0, 1080, 1920);
        Fake cur = deep;
        Fake deepLeaf = null;
        for (int i = 1; i <= 30; i++) {
            Fake k = new Fake(0, 0, 1080, 1920);
            cur.kid(k);
            cur = k;
            if (i == 25) { k.click(true); deepLeaf = k; }
        }
        RemoteNodeScan.Result r4 = RemoteNodeScan.scan(deep, 1080, 1920);
        check(r4.truncated == 1 && r4.visited <= 13 && r4.matched == 0,
                "36c-④ 30 层深树 → 第 12 层截断、不栈溢出、超深节点不收");

        // ⑤ 容器规范化：外层 clickable 卡片 + 内层 clickable 小按钮 → 只留外层
        Fake card = new Fake(40, 200, 1040, 800).click(true);
        Fake inner = new Fake(80, 240, 300, 320).click(true);
        card.kid(inner);
        RemoteNodeScan.Result r5 = RemoteNodeScan.scan(card, 1080, 1920);
        check(r5.matched == 1 && r5.boxes.get(0).left == 40 && r5.boxes.get(0).right == 1040,
                "36c-⑤ 卡片+内层小按钮 → 容器规范化后只剩外层 1 个框");

        // ⑥ 宽树 500 个可点击子节点 → 节点上限 200，截断为 1
        Fake wide = new Fake(0, 0, 1080, 1920);
        for (int i = 0; i < 500; i++) {
            wide.kid(new Fake(0, i, 1080, i + 10).click(true));
        }
        RemoteNodeScan.Result r6 = RemoteNodeScan.scan(wide, 1080, 1920);
        check(r6.truncated == 1 && r6.visited == RemoteNodeScan.MAX_NODES
                        && r6.matched <= RemoteNodeScan.MAX_NODES,
                "36c-⑥ 500 个兄弟节点 → 访问上限 200、截断=1");

        // ⑦ 视口口径：一半在屏幕上方（滚出）
        Fake list = new Fake(0, 0, 1080, 1920);
        list.kid(new Fake(0, -500, 1080, -300).click(true));
        list.kid(new Fake(0, 100, 1080, 400).click(true));
        RemoteNodeScan.Result r7 = RemoteNodeScan.scan(list, 1080, 1920);
        check(r7.matched == 2 && r7.inViewport == 1,
                "36c-⑦ 视口数只算与屏幕有交集的框（2 框、视口内 1）");

        // ⑧ 日志白名单：Box.toLog 只含几何/包名/类名
        String line = r7.boxes.get(0).toLog();
        check(line.startsWith("SCAN box=") && line.contains("pkg=") && line.contains("cls=")
                        && !line.contains("text=") && !line.contains("desc="),
                "36c-⑧ 日志行只含 bounds/pkg/cls（无节点文本字段）");

        System.out.println("RemoteNodeScanTest 结果 / result: " + pass + " checks, " + fail + " failed");
        if (fail != 0) System.exit(1);
    }
}
