#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""41 批 · 组 39 的结构牙（39a / 39b / 39c / 39d / 39e / 39f / 39g / 39h）。

运行时能咬的由宿主用例覆盖（app_remote_host_test 的 39a/39b/39c/39e/39f/39i/39k，
RemoteControlTest 的 39a/39c/39d/39e/39h，RemoteGridTest 的 39f/39g）。
本脚本只咬「装没装上」：字符串、常量、接线与日志格式——JVM 上看不见的部分。

39b（键面抹底）与 39d（toggle rc 日志）是先红点：本脚本对应条目在删掉擦除/
rc 日志时必须红。

用法 / usage: python3 tools/check_41_mousefocus.py
不进常驻门禁（门禁项数冻结 16/17），由 build-apk.sh 7e 步调用。
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FW = ROOT / "main/apps/app_remote.c"
SETT = ROOT / "main/settings.c"
DISP = ROOT / "tools/android/apk/src/com/cere/readpico/wallpaper/RemoteDispatcher.java"
MOUSE = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteMouseSession.java"
CURSOR = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteCursor.java"
MEDIA = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteMediaBridge.java"
BUILD = ROOT / "tools/android/apk/build-apk.sh"

okc = 0
red = 0


def ok(msg):
    global okc
    okc += 1
    print("  [PASS] " + msg)


def bad(msg):
    global red
    red += 1
    print("  [FAIL] " + msg)


def read(p):
    return p.read_text(encoding="utf-8") if p.exists() else ""


def main():
    fw = read(FW)
    sett = read(SETT)
    disp = read(DISP)
    mouse = read(MOUSE)
    cur = read(CURSOR)
    media = read(MEDIA)
    build = read(BUILD)

    # ── 39a：二态 + param 规则 ───────────────────────────────────────────
    if re.search(r"#define\s+RM_MODE_COUNT\s+2u", fw) and \
            re.search(r"#define\s+RM_MODE_MOUSE\s+1u", fw) and "RM_MODE_GRID" not in fw:
        ok("39a 固件二态：RM_MODE_COUNT=2 / RM_MODE_MOUSE=1，网格宏已移除")
    else:
        bad("39a 固件仍是多态（MODE_COUNT/MOUSE/GRID 不符）")
    if "rm_mode <= 1 ? rm_mode : 0" in sett and "mode > 1" in sett:
        ok("39a settings 二态：旧值 2/3 读出归 0，写入 >1 丢弃")
    else:
        bad("39a settings 仍收 2/3（旧 NVS 值会把用户卡在已删除的态）")
    if "REMOTE_EV_PLAY || ev == REMOTE_EV_PAUSE" in fw and \
            "s_mode == RM_MODE_MOUSE ? (uint32_t)RM_MODE_MOUSE : 0u" in fw:
        ok("39a param：ev1/2 鼠标态带 1、视频态 0（toggle / 翻页）")
    else:
        bad("39a param：ev1/2 未按二态带模式")
    if "RM_PARAM_MEDIA_OVERRIDE" not in fw.split("#define RM_PARAM_MEDIA_OVERRIDE")[-1]:
        ok("39a bit4 媒体覆盖不再置位（宏仅留作旧帧识别）")
    else:
        bad("39a 仍有 bit4 置位代码")

    # ── 39b：键面先抹底再画（30436）────────────────────────────────────
    m = re.search(r"static void rm_redraw_keys\(uint8_t\* fb\) \{(.*?)\n\}", fw, re.S)
    if m and "ui_fill_round_rect" in m.group(1) and "draw_key" in m.group(1):
        body = m.group(1)
        if body.index("ui_fill_round_rect") < body.index("draw_key"):
            ok("39b 键面抹底：rm_redraw_keys 先 fill 再逐键 draw_key")
        else:
            bad("39b 键面抹底顺序反了：draw 在 fill 之前，仍会叠字")
    else:
        bad("39b 缺 rm_redraw_keys（先抹底再画）")
    if "rm_redraw_keys(ctx->fb)" in fw and "rm_mode_cycle" in fw:
        ok("39b 模式切换调用 rm_redraw_keys（跨态换字必经擦除）")
    else:
        bad("39b 模式切换未走抹底重绘")

    # ── 39c：九键字样 + APK 路由 ────────────────────────────────────────
    for s in ('return "轻点"', 'return "翻页"', 'return "播放/暂停"'):
        if s not in fw:
            bad("39c 固件键面缺 %s" % s)
            break
    else:
        ok("39c 固件键面：PAGE=轻点 / PAUSE=翻页 / PLAY=播放暂停")
    if "case RemoteEventProto.EV_PLAY:" in disp and "Action.TOGGLE" in disp and \
            "case RemoteEventProto.EV_PAUSE:" in disp and "Action.MOUSE_TAP" in disp:
        ok("39c APK 路由：PLAY→TOGGLE / PAUSE→PAGE / PAGE→MOUSE_TAP")
    else:
        bad("39c APK 鼠标路由缺键")
    if "MODE_MOUSE = 1" in disp:
        ok("39c APK 鼠标=1（与固件 param 低 2 位一致）")
    else:
        bad("39c APK MODE_MOUSE 不是 1")

    # ── 39d：toggle 查状态 + rc 入日志 ──────────────────────────────────
    if "PlaybackState.STATE_PLAYING" in media and "getActiveSessions" in media:
        ok("39d toggle 查 MediaSession PlaybackState 决定 PLAY/PAUSE")
    else:
        bad("39d toggle 未查播放状态")
    if re.search(r'TOGGLE.*rc=', media) or re.search(r'rc=.*TOGGLE', media):
        ok("39d toggle 结果 rc 入日志（删 rc 本条约红）")
    else:
        bad("39d toggle 日志缺 rc=")

    # ── 39e：体感上下翻页 ──────────────────────────────────────────────
    if re.search(r"EV_TILT_L:\s*\n\s*//[^\n]*\n\s*return new Route\(Action\.PAGE, Channel\.GESTURE, 1L",
                 disp) or "Action.PAGE, Channel.GESTURE, 1L, \"mouse\"" in disp:
        if "Action.PAGE, Channel.GESTURE, 0L, \"mouse\"" in disp:
            ok("39e 体感：ev10→PAGE(1 下滑) / ev11→PAGE(0 上滑)，不碰光标")
        else:
            bad("39e 体感 ev11 未映射到 PAGE(0)")
    else:
        bad("39e 体感 ev10 未映射到 PAGE(1)")
    if "app_remote_tilt_set_mode" in fw:
        ok("39e 倾斜回调仍随帧带模式（param 1）")
    else:
        bad("39e 倾斜帧不带模式")

    # ── 39f：36 px 钳制 + 步长三档 ─────────────────────────────────────
    if re.search(r"EDGE_MARGIN\s*=\s*36", cur):
        ok("39f 光标钳制边距 36 px（64 px 外圈 + 系统手势区）")
    else:
        bad("39f EDGE_MARGIN 不是 36")
    # 42 批（40d）：固定像素断言作废——固件只发档位编号，APK 按屏宽换算像素。
    # 这里只咬「档位经 param bit2..3 传递」这条协议不变（两端常量必须同名同位）。
    if "PARAM_STEP_SHIFT" in disp and "RM_PARAM_STEP_SHIFT" in fw \
            and "stepPx" in cur and "rm_step_cn" in fw:
        ok("39f/40a 步长档位经 param bit2..3 传递（42 批起像素按屏宽换算）")
    else:
        bad("39f 步长档位协议断裂（PARAM_STEP_SHIFT / stepPx / rm_step_cn）")

    # ── 39g：光标可见性 ────────────────────────────────────────────────
    for name, lo in (("RING_DIAMETER", 60), ("RING_STROKE", 4),
                     ("CROSS_ARM", 20), ("CROSS_STROKE", 3)):
        m2 = re.search(name + r"\s*=\s*(\d+)", cur)
        if not m2 or int(m2.group(1)) < lo:
            bad("39g %s 缺失或 < %d" % (name, lo))
            break
    else:
        ok("39g 光标尺寸：外圈 ≥60、线宽 ≥4、十字臂 ≥20、线宽 ≥3")
    if "Color.BLACK" in mouse and "drawCircle(x, y, radius, ring)" in mouse:
        ok("39g 准星纯黑最黑档 + 外圈 drawCircle")
    else:
        bad("39g 准星不是纯黑/未画外圈")
    if "overlay.invalidate(oldX - 36, oldY - 36" in mouse and \
            "overlay.invalidate(cursor.x() - 36, cursor.y() - 36" in mouse:
        ok("39g 移动只刷旧/新两块脏矩形（各外扩 36 px）")
    else:
        bad("39g 移动仍整页 invalidate（残影/耗电）")

    # ── 39h：视频态回归 + 出件链 ───────────────────────────────────────
    if "return new Route(actionOf(event), channelOf(event), 0L, null)" in disp and \
            "Action.PAGE, Channel.GESTURE, 0L, null" in disp:
        ok("39h 视频态 ev1..9 param 恒 0、ev7 上滑（35 批逐字节）")
    else:
        bad("39h 视频态回归路径不完整")
    if "check_41_mousefocus.py" in build and "check_40_navcomplete.py" not in build:
        ok("出件链已换 41 批结构牙（40 批网格牙作废）")
    else:
        bad("出件链未切换到 check_41（或仍调 40 批网格牙）")

    print("JUDGEMENT: 41MOUSEFOCUS %s（%d PASS / %d FAIL）"
          % ("PASS" if red == 0 else "FAIL", okc, red))
    return 0 if red == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
