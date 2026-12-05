#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""39 批 · 组 37 的结构牙（37c / 37f / 37g / 37h / 37i）。

为什么这几条用结构判据而不是运行时：37a/37b/37d/37e 已经有真正的宿主用例
（RemoteNodeScanTest / RemoteGridTest / RemoteControlTest，出件时由 build-apk.sh
编译运行），它们咬的是「算得对不对」。剩下这五条咬的是「装没装上」——只有源码
层看得见：

  37c 自身/系统窗口排除：黑名单在、诊断路径的 pkg 输出还在（诊断读数与网格判据同源）
  37f 降级三触发实装（null 根 / WebView / 视口 <2，另加系统窗口）+ 窗口变化自愈钩子
      + **固件零感**：固件侧不出现 degrade、不新增事件号、帧长仍是 24
  37g 日志零文本：节点/网格五个类 0 处 getText / contentDescription
  37h 判据随改：固件翻页键走 send2(ev7, mode)；APK routeOf 有 param=2 三支；
      旧断言「PAGE 仍 param=0」在测试里已不存在
  37i 告知文案在位（38 批债：a559aa0 未含此检查，按令并入本条）

用法 / usage: python3 tools/check_39_gridremote.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
APK = ROOT / "tools/android/apk/src"
PUSH = APK / "dev/readpico/push"
WALL = APK / "com/cere/readpico/wallpaper"

SCAN = PUSH / "RemoteNodeScan.java"
PROBE = PUSH / "RemoteNodeProbe.java"
SESSION = PUSH / "RemoteGridSession.java"
NAV = PUSH / "RemoteGridNavigator.java"
CONFIRM = PUSH / "RemoteGridConfirm.java"
PANEL = PUSH / "RemoteControlPanel.java"
DISPATCH = WALL / "RemoteDispatcher.java"
SERVICE = PUSH / "RemoteGestureService.java"
SINK = PUSH / "RemoteAndroidSink.java"
RTEST = ROOT / "tools/android/apk/test/RemoteControlTest.java"
GRIDTEST = ROOT / "tools/android/apk/test/RemoteGridTest.java"
FIRMWARE_REMOTE = ROOT / "main/apps/app_remote.c"
FIRMWARE_EVT = ROOT / "components/push_sink/include/remote_evt.h"

okc = 0
red = 0


def ok(msg):
    global okc
    okc += 1
    print("  37 PASS  " + msg)


def bad(msg):
    global red
    red += 1
    print("  37 FAIL  " + msg)


def read(p):
    return p.read_text(encoding="utf-8", errors="replace")


def one_line(s):
    return re.sub(r"\s+", " ", s)


def main():
    scan = read(SCAN)
    probe = read(PROBE)
    session = read(SESSION)
    nav = read(NAV)
    confirm = read(CONFIRM)
    panel = read(PANEL)
    disp = read(DISPATCH)
    service = read(SERVICE)
    sink = read(SINK)
    rtest = read(RTEST)
    gridtest = read(GRIDTEST)
    fw = read(FIRMWARE_REMOTE)
    evt = read(FIRMWARE_EVT)

    # ── 37c：自身 / 系统窗口 ─────────────────────────────────────────────────
    if 'SELF_PKG = "dev.readpico.push"' in scan and "com.android.systemui" in scan \
            and "inputmethod" in scan:
        ok("37c 排除名单在位（自身 / systemui / inputmethod）")
    else:
        bad("37c 排除名单缺失或改名（自身 / systemui / inputmethod）")
    if "isExcludedPackage" in one_line(scan) and "isExcludedPackage(pkg)" in scan:
        ok("37c 候选级也过滤（不只是根级降级）：walk 内按包名丢框")
    else:
        bad("37c walk 内未按包名过滤候选")
    if "b.toLog()" in probe and "SCAN box=" not in probe:
        ok("37c 诊断路径仍走 Box.toLog()（pkg 由此输出，读数与网格判据同源）")
    else:
        bad("37c 诊断路径丢了 pkg 输出")

    # ── 37f：降级三触发 + 自愈 + 固件零感 ────────────────────────────────────
    d = one_line(scan)
    triggers = ["Degrade.NULL_ROOT" in d or "Degrade.NULL_ROOT" in scan,
                "WebView" in scan,
                "SPARSE" in scan,
                "EXCLUDED" in scan]
    if all(triggers):
        ok("37f 降级四触发实装（null 根 / WebView / 视口<2 / 系统窗口）")
    else:
        bad("37f 降级触发不全：%s" % triggers)

    s = one_line(session)
    if "degradeRoute(" in s and "fallbackSwipe(" in nav and "svc.perform(RemoteDispatcher.Action.PAGE" in s:
        ok("37f 降级动作改走盲滑（复用 37 批 PAGE 手势路径，不新开通道）")
    else:
        bad("37f 降级动作没有落到 PAGE 手势路径")
    if "TYPE_WINDOW_STATE_CHANGED" in session and "nav.invalidate()" in session:
        ok("37f 自愈钩子：WINDOW_STATE_CHANGED → 缓存作废 → 下一次动作重扫")
    else:
        bad("37f 缺窗口变化自愈钩子")
    if "RESCAN_MIN_MS = 500L" in session:
        ok("37f 重扫限频 500 ms（39 批令 §三）")
    else:
        bad("37f 重扫限频不是 500 ms")

    # 固件零感：固件不认识「网格」这回事，照发原帧；不发新事件号、帧长不变。
    if "degrade" not in fw.lower() and "GRID" not in fw:
        ok("37f 固件零感：app_remote.c 无 degrade / GRID 字样（降级只发生在 APK 侧）")
    else:
        bad("37f 固件侧出现了降级/网格分支（固件不该知道手机降级了）")
    if "#define REMOTE_EV_MAX REMOTE_EV_TILT_R" in evt and "#define REMOTE_EVT_LEN 24u" in evt:
        ok("37f 无新事件号（REMOTE_EV_MAX 仍是 TILT_R）、帧长仍 24 B")
    else:
        bad("37f 事件号上界或帧长被动过")

    # ── 37g：日志零文本 ─────────────────────────────────────────────────────
    files = [SCAN, PROBE, SESSION, NAV, CONFIRM]
    # 只认调用形态（带括号）；注释里出现「不读 text / contentDescription」不算违规——
    # 判据咬的是「有没有读」，不是「有没有提到」。
    calls = (re.compile(r"\bgetText\s*\("), re.compile(r"\bgetContentDescription\s*\("))
    hits = []
    for f in files:
        t = read(f)
        for pat in calls:
            if pat.search(t):
                hits.append("%s:%s" % (f.name, pat.pattern))
    if not hits:
        ok("37g 节点/网格五个类 0 处 getText / contentDescription（不读就不会落日志）")
    else:
        bad("37g 出现读取节点文本的调用：%s" % ", ".join(hits))

    # ── 37h：判据随改 ───────────────────────────────────────────────────────
    if re.search(r"REMOTE_EV_PAGE \? \(uint32_t\)s_mode : 0u", one_line(fw)):
        ok("37h 固件：翻页键 param = 当前模式（其余八键恒 0）")
    else:
        bad("37h 固件：翻页键未按模式带 param")
    h = one_line(disp)
    if "MODE_GRID" in h and "Action.GRID_CONFIRM" in h and "Action.GRID_NEXT" in h \
            and "Action.GRID_PREV" in h:
        ok("37h APK：routeOf 的 param=2 三支到位（ev7/10/11 → GRID）")
    else:
        bad("37h APK：routeOf 缺 param=2 分支")
    if "35g（Java）" not in rtest and "35g 旧断言作废" in rtest:
        ok("37h 旧断言「PAGE 仍 param=0」已作废并登记（35g → 37h）")
    else:
        bad("37h 旧断言仍在或未登记作废")
    if "GRID click rc=" in confirm and "retry=1" in confirm:
        ok("37h/37d 确认日志格式 GRID click rc=…（重试带 retry=1）")
    else:
        bad("37h/37d 确认日志格式缺失")

    # ── 37i：告知文案在位（38 批债） ────────────────────────────────────────
    p = one_line(panel)
    if "不读取、不记录任何文字内容" in p:
        ok("37i 面板告知文案在位（节点扫描只读结构、不读文字）")
    else:
        bad("37i 面板告知文案缺失或被改写")

    # ── 结构性收尾：网格三件都在出件链上 ────────────────────────────────────
    build = read(ROOT / "tools/android/apk/build-apk.sh")
    missing = [n for n in ("RemoteGridNavigator.java", "RemoteGridConfirm.java",
                           "RemoteGridSession.java") if n not in build]
    if not missing and "RemoteGridTest.java" in build:
        ok("37 网格三件 + 宿主用例都挂在 build-apk.sh 上（出件即验）")
    else:
        bad("37 出件链缺件：%s" % (missing or "RemoteGridTest.java"))
    if "gridAction(" in service and "exitGrid(" in sink:
        ok("37 退出网格态由投递壳触发（非网格帧到达即撤，路由层保持纯函数）")
    else:
        bad("37 网格进出没接上（service.gridAction / sink.exitGrid）")

    print("JUDGEMENT: 39GRIDREMOTE %s（%d PASS / %d FAIL）"
          % ("PASS" if red == 0 else "FAIL", okc, red))
    return 0 if red == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
