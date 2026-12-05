/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：38 批 · 组 36c —— 节点扫描四种边界输入的宿主用例（零 Android）。
 *       39 批 · 组 37a / 37b / 37c：判据换成 ACTION_CLICK、容器聚合、自身/系统窗口。
 *
 * 四种必须在真机前就证明「不崩」的输入（38 批令 §四）：
 *   ① root=null（安全窗口 / 输入法覆盖 / 目标 App 拒绝）
 *   ② 根是 WebView（小红书/浏览器常见）
 *   ③ 满树零尺寸节点（不可见容器：bounds 0,0,0,0）
 *   ④ 深树超 12 层（截断而不是栈溢出）
 * 另加两条口径：容器规范化（外层卡片 + 内层小按钮只算一个）与 200 节点上限。
 *
 * 39 批新增的三条（都对着 38 批真机读数）：
 *   37a delegate-only 控件（isClickable=false、动作表有 ACTION_CLICK）必须被抓到 ——
 *       小红书整片卡片区 0 框的铁证就是这条判据缺位；
 *   37b 卡片聚合（B 站一张卡被切成两三个框）与「>80% 视口容器不作候选」；
 *   37c 自身 / 系统 UI / 输入法窗口不入候选（含根即降级）。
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
        boolean clickAction;
        boolean enabled = true;
        final List<Fake> kids = new ArrayList<Fake>();

        Fake(int l, int t, int r, int bb) { b = new int[] {l, t, r, bb}; }
        Fake cls(String c) { cls = c; return this; }
        Fake pkg(String p) { pkg = p; return this; }
        Fake click(boolean v) { clickable = v; return this; }
        /** delegate-only：自己没实现点击，动作表里有 ACTION_CLICK。 */
        Fake clickAction(boolean v) { clickAction = v; return this; }
        Fake kid(Fake c) { kids.add(c); return this; }

        @Override public int childCount() { return kids.size(); }
        @Override public RemoteNodeScan.Source child(int i) { return kids.get(i); }
        @Override public boolean clickable() { return clickable; }
        @Override public boolean hasClickAction() { return clickAction; }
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
        for (int i = 1; i <= 30; i++) {
            Fake k = new Fake(0, 0, 1080, 1920);
            cur.kid(k);
            cur = k;
            if (i == 25) k.click(true);
        }
        RemoteNodeScan.Result r4 = RemoteNodeScan.scan(deep, 1080, 1920);
        check(r4.truncated == 1 && r4.visited <= 13 && r4.matched == 0,
                "36c-④ 30 层深树 → 第 12 层截断、不栈溢出、超深节点不收");

        // ⑤ 容器规范化：外层 clickable 卡片 + 内层 clickable 小按钮 → 只留外层
        Fake card = new Fake(40, 200, 1040, 800).click(true);
        card.kid(new Fake(80, 240, 300, 320).click(true));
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

        // ── 37a：delegate-only 控件必须被抓到（38 批小红书 0 框的根因） ──────────
        Fake page = new Fake(0, 0, 1080, 1920).clickAction(true);
        Fake card1 = new Fake(40, 280, 1040, 700).clickAction(true);   // 卡片：isClickable=false
        Fake card2 = new Fake(40, 720, 1040, 1140).clickAction(true);
        page.kid(card1);
        page.kid(card2);
        RemoteNodeScan.Result r37a = RemoteNodeScan.scan(page, 1080, 1920);
        // 根自身也 delegate-clickable 且占满视口 → 被 80% 上限剔除，只剩两张卡。
        check(r37a.matched == 2 && r37a.boxes.get(0).top == 280 && r37a.boxes.get(1).top == 720,
                "37a delegate-only（isClickable=false + ACTION_CLICK）卡片被抓到（2 框；根 100% 视口被上限剔除）");
        // 反例：既不可点、也没有 ACTION_CLICK 的容器不得凭空入候选。
        Fake plain = new Fake(0, 200, 1080, 800);
        RemoteNodeScan.Result r37a2 = RemoteNodeScan.scan(plain, 1080, 1920);
        check(r37a2.matched == 0, "37a 对照组：无点击能力的容器 0 框（判据没有放宽成「凡节点皆候选」）");

        // ── 37b：卡片聚合 + 超视口容器不作候选 ─────────────────────────────────
        // B 站式：卡容器 delegate-only，内含标题/封面/作者三个各自可点的子块。
        Fake feed = new Fake(0, 0, 1080, 1920);
        Fake bcard = new Fake(24, 300, 1056, 1000).clickAction(true);
        bcard.kid(new Fake(40, 320, 1040, 420).click(true));    // 标题行
        bcard.kid(new Fake(40, 430, 1040, 900).click(true));    // 封面
        bcard.kid(new Fake(40, 910, 500, 980).click(true));     // 作者
        feed.kid(bcard);
        RemoteNodeScan.Result r37b = RemoteNodeScan.scan(feed, 1080, 1920);
        check(r37b.matched == 1 && r37b.boxes.get(0).top == 300 && r37b.boxes.get(0).bottom == 1000,
                "37b 一张卡 + 三个可点子块 → 聚合到卡片 1 框（不再切成两三个框）");

        // 整屏可点的容器（面积 > 80% 视口）不作候选，子节点照收 —— 防整屏吞成一格。
        Fake full = new Fake(0, 0, 1080, 1700).click(true);   // 88.5% 视口
        full.kid(new Fake(60, 300, 1020, 800).click(true));
        full.kid(new Fake(60, 900, 1020, 1400).click(true));
        RemoteNodeScan.Result r37b2 = RemoteNodeScan.scan(full, 1080, 1920);
        check(r37b2.matched == 2 && r37b2.boxes.get(0).top == 300 && r37b2.boxes.get(1).top == 900,
                "37b >80% 视口的容器不作候选，两个子卡片各自成框（不合并不吞屏）");

        // ── 37c：自身 / 系统窗口不入候选，根上是它们时整页降级 ────────────────
        Fake sys = new Fake(0, 0, 1080, 1920).pkg("com.android.systemui");
        Fake sysCard = new Fake(40, 300, 1040, 900).pkg("com.android.systemui").click(true);
        sys.kid(sysCard);
        RemoteNodeScan.Result r37c = RemoteNodeScan.scan(sys, 1080, 1920);
        check(r37c.matched == 0 && RemoteNodeScan.isExcludedPackage("dev.readpico.push")
                        && RemoteNodeScan.isExcludedPackage("com.sohu.inputmethod.sogou")
                        && !RemoteNodeScan.isExcludedPackage("tv.danmaku.bili"),
                "37c 系统 UI / 自身 / 输入法包名不入候选；正常 App 包名不被误伤");

        Fake self = new Fake(0, 0, 1080, 1920).pkg("dev.readpico.push");
        RemoteNodeScan.Result r37c2 = RemoteNodeScan.scan(self, 1080, 1920);
        check(RemoteNodeScan.decide(r37c, 1080, 1920) == RemoteNodeScan.Degrade.EXCLUDED
                        && RemoteNodeScan.decide(r37c2, 1080, 1920) == RemoteNodeScan.Degrade.EXCLUDED,
                "37c 根是系统窗口 / 自身时 decide=EXCLUDED（整页降级，不是逐框过滤）");

        // ── 38e：窄带降级（候选全在 top 15% / bottom 15%）─────────────────
        Fake player = new Fake(0, 0, 1080, 1920);
        player.kid(new Fake(40, 80, 200, 200).click(true));        // 顶部返回条
        player.kid(new Fake(900, 1760, 1040, 1860).click(true));   // 底部工具条
        RemoteNodeScan.Result narrow = RemoteNodeScan.scan(player, 1080, 1920);
        check(RemoteNodeScan.decide(narrow, 1080, 1920) == RemoteNodeScan.Degrade.NARROW,
                "38e 窄带：两个候选都在上下 15% 带内 → NARROW（改道光标）");

        Fake mixed = new Fake(0, 0, 1080, 1920);
        mixed.kid(new Fake(40, 80, 200, 200).click(true));
        mixed.kid(new Fake(300, 800, 780, 1200).click(true));      // 中央一个
        RemoteNodeScan.Result mixedR = RemoteNodeScan.scan(mixed, 1080, 1920);
        check(RemoteNodeScan.decide(mixedR, 1080, 1920) == RemoteNodeScan.Degrade.NONE,
                "38e 对照：只要有一个候选在中间带，就不是 NARROW");

        Fake one = new Fake(0, 0, 1080, 1920);
        one.kid(new Fake(40, 80, 200, 200).click(true));
        RemoteNodeScan.Result oneR = RemoteNodeScan.scan(one, 1080, 1920);
        check(RemoteNodeScan.decide(oneR, 1080, 1920) == RemoteNodeScan.Degrade.SPARSE,
                "38e 优先级：候选 <2 先判 SPARSE，不抢 NARROW 的名额");

        System.out.println("RemoteNodeScanTest 结果 / result: " + pass + " checks, " + fail + " failed");
        if (fail != 0) System.exit(1);
    }
}
