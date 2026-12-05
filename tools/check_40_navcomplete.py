#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""40 批 · 组 38 的结构牙（38b / 38d / 38e / 38h / 38i / 38j / 38k）。

运行时能咬的已经由宿主用例覆盖（app_remote_host_test 的 38a/38b/38f/38g/38i/38j/38k，
RemoteGridTest 的 38d/38h，RemoteNodeScanTest 的 38e）。本脚本只咬「装没装上」：
字符串、常量、接线与日志格式——这些在 JVM 上看不见。

用法 / usage: python3 tools/check_40_navcomplete.py
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FW = ROOT / "main/apps/app_remote.c"
SETT = ROOT / "main/settings.c"
DISP = ROOT / "tools/android/apk/src/com/cere/readpico/wallpaper/RemoteDispatcher.java"
SINK = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteAndroidSink.java"
SVC = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteGestureService.java"
GRID = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteGridSession.java"
MOUSE = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteMouseSession.java"
CURSOR = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteCursor.java"
SCREEN = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteScreenMetrics.java"
GOV = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteOverlayGovernor.java"
SCAN = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteNodeScan.java"
MEDIA = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteMediaBridge.java"
BUILD = ROOT / "tools/android/apk/build-apk.sh"

okc = 0
red = 0


def read(p):
    return p.read_text(encoding="utf-8")


def one(t):
    return re.sub(r"\s+", " ", t)


def ok(msg):
    global okc
    okc += 1
    print("  %2d PASS  %s" % (okc, msg))


def bad(msg):
    global red
    red += 1
    print("  %2d FAIL  %s" % (okc + red, msg))


def main():
    fw = one(read(FW))
    disp = one(read(DISP))
    sink = one(read(SINK))
    svc = one(read(SVC))
    grid = one(read(GRID))
    mouse = one(read(MOUSE))
    cursor = one(read(CURSOR))
    screen = one(read(SCREEN))
    gov = one(read(GOV))
    scan = one(read(SCAN))
    media = one(read(MEDIA))

    # ── 38b：键面换字（五个网格键 + 两个状态文案）────────────────────────
    faces = ["上移", "下移", "左移", "右移", "确认", "轻点"]
    if all(x in fw for x in faces) and "rm_key_cn(" in fw and "rm_key_en(" in fw \
            and "rm_key_cn(idx)" in fw and "rm_key_en(idx)" in fw:
        ok("38b 键面：五键（上/下/左/右/确认|轻点）换字，draw_key 走动态标签")
    else:
        bad("38b 键面换字没落到 draw_key")

    # ── 38d：光标几何与轻点日志 ───────────────────────────────────────────
    if "EDGE_MARGIN = 16" in cursor and "STEP_DEFAULT = 80" in cursor \
            and "Math.max(minX, Math.min(maxX, x))" in cursor:
        ok("38d 光标：16 px 边距 + 80 px 默认步长 + 双轴钳制")
    else:
        bad("38d 光标几何缺常量或钳制")
    if "MOUSE tap rc=" in mouse and "onCompleted" in mouse and "onCancelled" in mouse \
            and "TAP_MS = 40L" in mouse and "lineTo(x, y + 1)" in mouse:
        ok("38d 轻点：1 px / 40 ms 短路径，boolean 与 onCompleted/onCancelled 都入日志")
    else:
        bad("38d 轻点日志或路径参数缺失")
    if "RemoteScreenMetrics.usable" in mouse and "WindowMetrics" in screen \
            and "getRealMetrics" in screen and "systemBars" in screen:
        ok("38d/前置2 可用区：API30 WindowMetrics + 26 兼容 getRealMetrics（扣系统栏）")
    else:
        bad("38d/前置2 屏幕尺寸获取不合口径")
    if "MOUSE tap fail -> blind swipe" in mouse and "Action.PAGE, 0L" in mouse:
        ok("38d/38e 轻点失败落盲滑兜底（不静默吞）")
    else:
        bad("38d/38e 轻点失败没有盲滑兜底")

    # ── 38e：窄带 / WebView / null → 自动鼠标 + 自愈 + 盲滑仍在 ─────────────
    if "NARROW" in scan and "NARROW_BAND = 0.15" in scan and "allNarrow" in scan:
        ok("38e 窄带判据：候选全在上下 15% 带内 → NARROW")
    else:
        bad("38e 窄带判据缺失")
    if "Degrade.NARROW" in grid and "Degrade.WEBVIEW" in grid \
            and "Degrade.NULL_ROOT" in grid and "mouse.enterAuto" in grid:
        ok("38e 降级改道：NARROW/WebView/null 根 → mouse.enterAuto")
    else:
        bad("38e 降级没有改道鼠标")
    if "GRID self-heal: leave auto mouse" in grid and "autoMouse = false" in grid \
            and "WINDOW_STATE_CHANGED" in grid:
        ok("38e 自愈：窗口变化 → 放弃自动鼠标 → 下一键重扫网格")
    else:
        bad("38e 自愈钩子缺失")
    if "fallbackSwipe" in read(ROOT / "tools/android/apk/src/dev/readpico/push/RemoteGridNavigator.java") \
            and "blind swipe param=" in grid:
        ok("38e 盲滑兜底仍在（SPARSE/EXCLUDED 走 39 批原路）")
    else:
        bad("38e 盲滑兜底被删")

    # ── 38h：全屏挂起/恢复成对 ────────────────────────────────────────────
    if "RemoteOverlayGovernor.Op.HIDE" in grid and "RemoteOverlayGovernor.Op.SHOW" in grid \
            and "RemoteOverlayGovernor.Op.HIDE" in mouse and "RemoteOverlayGovernor.Op.SHOW" in mouse:
        ok("38h 网格与鼠标都接 governor（HIDE/SHOW 成对）")
    else:
        bad("38h overlay 挂起/恢复未接线")
    if "isFullscreenVideo" in svc and "getWindows()" in svc and "isFocused()" in svc \
            and "looksFullscreenVideo" in svc and "RemoteFullscreen.maximized" in svc:
        ok("38h 全屏判定：焦点窗口铺满可视区 + 视频表面类节点（两条件同时成立）")
    else:
        bad("38h 全屏判定缺失")
    if "GRID overlay hidden: fullscreen" in grid and "GRID overlay restored: fullscreen exit" in grid \
            and "MOUSE overlay hidden: fullscreen" in mouse and "MOUSE overlay restored: fullscreen exit" in mouse:
        ok("38h 进出全屏各有独立日志（现场可对账）")
    else:
        bad("38h 全屏日志不成对")

    # ── 38i：状态区预算与提示替换 ─────────────────────────────────────────
    if "_Static_assert(RM_STATUS_H <= 200" in fw and "160 + 28 <= RM_STATUS_H" in fw:
        ok("38i 状态区预算：编译期 ≤200 px，末行 188 px 硬约束")
    else:
        bad("38i 状态区预算没有编译期约束")
    if "网格：方向键=移动 翻页=确认" in fw and "光标：方向键移动 翻页轻点 步长" in fw \
            and "rm_set_mode_hint" in fw and "点按发送；无订阅链路" in fw:
        ok("38i 操作提示替换「点按发送」行（网格/鼠标/0 态三套文案），退出两行未动")
    else:
        bad("38i 操作提示没有替换通用行")
    if "退出：物理下键 → 功能菜单 → 首页" in fw and "返回遥控：右下角箭头" in fw:
        ok("38i 退出提示两行常留（不因新增提示被挤掉）")
    else:
        bad("38i 退出提示被挤掉")

    # ── 38j：长按步进与 param 位域 ────────────────────────────────────────
    if "RM_LONG_MS 600" in fw and "RM_VOL_REPEAT_MS 500" in fw \
            and "RM_PARAM_STEP_SHIFT 2" in fw and "80" in fw and "40" in fw and "20" in fw \
            and "step -> %u px" in fw:
        ok("38j 长按：600 ms 判定 + 步长 80/40/20 + param 第 2..3 位 + 步长日志")
    else:
        bad("38j 长按或步长编码缺失")
    if "RM_HOLD_MODE" in fw and "rm_step_cycle" in fw and "rm_mode_cycle" in fw:
        ok("38j 模式键：短按切态、长按切步长（同一套按下—结算语法）")
    else:
        bad("38j 模式键长短按未分流")

    # ── 38k：VOL 长按媒体覆盖 ────────────────────────────────────────────
    if "RM_PARAM_MEDIA_OVERRIDE 0x10u" in fw and "hold=vol" in fw \
            and "RM_HOLD_VOL_UP" in fw and "RM_HOLD_VOL_DOWN" in fw:
        ok("38k 固件：VOL 长按发 bit4 媒体覆盖帧，日志带 hold=vol")
    else:
        bad("38k 固件 VOL 长按未落码")
    if "VOL_UP_HOLD" in disp and "VOL_DOWN_HOLD" in disp and "keepsSessions" in disp \
            and "VOL_UP_HOLD" in media and "VOL_DOWN_HOLD" in media:
        ok("38k APK：VOL_*_HOLD 走 MEDIA 且 keepsSessions=true（不撤会话）")
    else:
        bad("38k APK 媒体覆盖路由缺失")
    if "keepsSessions(action)" in sink and "exitSessions" in sink:
        ok("38k 投递壳：只有模式键帧撤会话，长按 VOL / PLAY / PAUSE / BACK / HOME 不撤")
    else:
        bad("38k 投递壳退出规则未按动作分流")

    # ── 38c/38f/38g：路由结构（运行时另有断言）──────────────────────────
    if "MODE_MOUSE" in disp and "MOUSE_TAP" in disp and "MOUSE_LEFT" in disp \
            and "GRID_UP" in disp and "GRID_DOWN" in disp:
        ok("38c routeOf：param=2 四向 + param=3 五键分支在位")
    else:
        bad("38c routeOf 分支缺失")
    if "PARAM_MODE_MASK" in disp and "PARAM_STEP_SHIFT" in disp and "PARAM_MEDIA_OVERRIDE" in disp:
        ok("38c param 位域：模式/步长/媒体覆盖三段互不重叠")
    else:
        bad("38c param 位域缺失")
    # 37 批「夹具在错误坐标系里全绿」同型：只看常量定义不够，必须咬住
    # modeOf 走掩码、且宿主测试端到端验过 param=7/11 仍到 MOUSE。
    if "param & PARAM_MODE_MASK" in disp and "final int mode = modeOf(param)" in disp:
        ok("38c 路由判模式走掩码（param & 0x3），不是 param == 3 全值比对")
    else:
        bad("38c 路由判模式未走掩码：带步长档的 param 会失灵")
    rct = read(ROOT / "tools/android/apk/test/RemoteControlTest.java")
    if "routeOf(3, 7L)" in rct and "routeOf(3, 11L)" in rct and "routeOf(7, 11L)" in rct:
        ok("38c 宿主断言覆盖非零步长档 7/11 的端到端路由")
    else:
        bad("38c 宿主断言缺 param=7/11 端到端案例")
    if "return new Route(Action.PAGE, Channel.GESTURE, 0L, null)" in disp:
        ok("38g ev7 0/1 态归零（上滑），39 批的透传已收口")
    else:
        bad("38g ev7 未归零")

    # ── 出件链：新件必须挂在 build-apk.sh 上 ─────────────────────────────
    build = read(BUILD)
    need = ["RemoteCursor.java", "RemoteScreenMetrics.java", "RemoteOverlayGovernor.java",
            "RemoteFullscreen.java", "RemoteMouseSession.java"]
    miss = [n for n in need if n not in build]
    if not miss:
        ok("40 批四件（光标/屏幕/挂起/鼠标会话）都挂在出件链上")
    else:
        bad("出件链缺件：%s" % miss)

    print("JUDGEMENT: 40NAVCOMPLETE %s（%d PASS / %d FAIL）"
          % ("PASS" if red == 0 else "FAIL", okc, red))
    return 0 if red == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
