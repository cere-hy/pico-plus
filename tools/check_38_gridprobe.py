#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""38 批 · 组 36b / 36d / 36e 结构牙（36a 在 check_36a11y_gesture.sh 里随产物验）。

为什么用结构判据而不是运行时：36d（悬浮框生命周期）与 36e（面板按钮文案）都要
真 Android 视图/窗口管理器，宿主 JVM 起不来；能证明的是「代码里成对、有守卫、
有超时、有状态分支」，真机截图另记 BLOCKED。36c 是真正跑起来的（RemoteNodeScanTest）。

口径：
  36b  33a 旧断言作废（不再要求 canRetrieveWindowContent=false），新判据在 build-apk 链上
  36d  悬浮框：TYPE_ACCESSIBILITY_OVERLAY、NOT_TOUCHABLE|NOT_FOCUSABLE、add/remove 成对、
       10 s 自动撤、服务解绑/销毁撤
  36e  面板无空白按钮：每个 Button 都有 setText；总开关文案随状态（开/关）
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PANEL = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteControlPanel.java"
PROBE = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteNodeProbe.java"
SVC = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteGestureService.java"
CFG = ROOT / "tools/android/apk/res/xml/remote_a11y_config.xml"
CHK33A = ROOT / "tools/check_36a11y_gesture.sh"
BUILD = ROOT / "tools/android/apk/build-apk.sh"

okc = 0
red = 0


def ok(msg):
    global okc
    okc += 1
    print("  36 PASS  " + msg)


def bad(msg):
    global red
    red += 1
    print("  36 FAIL  " + msg)


def read(p):
    return p.read_text(encoding="utf-8", errors="replace")


def one_line(s):
    return re.sub(r"\s+", " ", s)


def main():
    panel = read(PANEL)
    probe = read(PROBE)
    svc = read(SVC)
    cfg = read(CFG)
    chk = read(CHK33A)
    build = read(BUILD)

    # ── 36b：33a 判据随改 ────────────────────────────────────────────────────
    if 'canRetrieveWindowContent="false"' not in cfg:
        ok("36b 配置里旧值 false 已不存在（36 批旧断言作废）")
    else:
        bad("36b 配置仍是 canRetrieveWindowContent=false")
    if 'canRetrieveWindowContent="true"' in cfg:
        ok("36b 配置已声明 canRetrieveWindowContent=true")
    else:
        bad("36b 配置缺 canRetrieveWindowContent=true")
    if "canRetrieveWindowContent" in chk and "作废" in chk:
        ok("36b 33a 脚本已随改并登记「旧断言作废」")
    else:
        bad("36b 33a 脚本未随改 / 未登记作废")
    if "check_36a11y_gesture.sh" in build:
        ok("36b 新判据挂在 build-apk.sh 出件链上")
    else:
        bad("36b build-apk.sh 未调用 33a 判据")

    # ── 36d：悬浮框 ─────────────────────────────────────────────────────────
    p = one_line(probe)
    if "TYPE_ACCESSIBILITY_OVERLAY" in p:
        ok("36d 悬浮框类型 = TYPE_ACCESSIBILITY_OVERLAY（无需悬浮窗权限）")
    else:
        bad("36d 未用 TYPE_ACCESSIBILITY_OVERLAY")
    if "FLAG_NOT_TOUCHABLE" in p and "FLAG_NOT_FOCUSABLE" in p:
        ok("36d flags 同时含 NOT_TOUCHABLE | NOT_FOCUSABLE（不挡目标 App 触摸）")
    else:
        bad("36d flags 缺 NOT_TOUCHABLE 或 NOT_FOCUSABLE")
    if "OVERLAY_MS = 10000L" in p and "postDelayed(dismissOverlay, OVERLAY_MS)" in p:
        ok("36d 10 s 自动撤（OVERLAY_MS=10000 + postDelayed）")
    else:
        bad("36d 未见 10 s 自动撤")
    if "wm.addView(v, lp)" in p and "wm.removeView(overlay)" in p:
        ok("36d addView / removeView 成对")
    else:
        bad("36d add/remove 不成对")
    if "if (!overlayShowing) return;" in p and "overlayShowing = false;" in p:
        ok("36d removeView 有 showing 守卫（不重复撤、不误撤）")
    else:
        bad("36d removeView 缺 showing 守卫")
    if "public void shutdown()" in p and "hideOverlay();" in p:
        ok("36d shutdown() 撤框 + 取消待执行扫描")
    else:
        bad("36d shutdown() 未撤框")
    svc_one = one_line(svc)
    if svc_one.count("releaseProbe();") >= 2:
        ok("36d 服务 onUnbind / onDestroy 两个解绑点都调 releaseProbe()")
    else:
        bad("36d 服务解绑点未收摊（releaseProbe 少于 2 处）")

    # ── 36e：面板按钮文案 ───────────────────────────────────────────────────
    # 覆盖循环里创建的注入按钮（`Button b = new Button(ctx)`）——只认 final 会漏掉 9 个。
    names = re.findall(r"(?:final )?Button (\w+) = new Button\(ctx\);", panel)
    if not names:
        bad("36e 未解析到任何 Button 声明")
    missing = [n for n in names if not re.search(r"\b" + re.escape(n) + r"\.setText\(", panel)]
    if not missing:
        ok("36e 面板 %d 处 Button 创建（运行时 13 个）全部有 setText（无空白按钮）" % len(names))
    else:
        bad("36e 以下按钮无任何 setText：%s" % ", ".join(missing))
    if re.search(r'toggle\.setText\(toggleLabel\(\)\)', panel) and \
            re.search(r'return "遥控：" \+ \(isEnabled\(\) \? "开" : "关"\);', panel):
        ok("36e 总开关文案 = 「遥控：开/关」动态（初始与 refresh 共用 toggleLabel）")
    else:
        bad("36e 总开关文案不是动态状态")
    if re.search(r"if \(toggleView != null\) toggleView\.setText\(toggleLabel\(\)\);", panel):
        ok("36e 点击后即时刷新（refresh 内重设开关文案）")
    else:
        bad("36e 点击后未刷新开关文案")
    if not re.search(r'\.setText\(""\)', panel):
        ok("36e 无空字符串文案")
    else:
        bad("36e 存在 setText(\"\") 空文案")

    # 48-R3：节点扫描按钮已删除。改为断言「总开关独立存在 + 节点扫描已清除」。
    if re.search(r'final Button toggle = new Button\(ctx\);', panel) and \
            '节点扫描' not in panel and 'startNodeScan' not in panel:
        ok("36e 遥控总开关独立存在；节点扫描按钮/回调已按 48-R3 清除")
    else:
        bad("36e 总开关缺失或节点扫描未清除（48-R3 应删净）")

    print("JUDGEMENT: 38GRIDPROBE %s（%d PASS / %d FAIL）"
          % ("PASS" if red == 0 else "FAIL", okc, red))
    return 0 if red == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
