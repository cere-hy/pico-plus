#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""42 批 · 组 40 结构牙（UI 排版规范 + 步长自适应）。

为什么单独一份：这批的两类缺陷（30476 文案画出屏、40 批显示值≠真实值）都不是
运行时逻辑错，而是「绘制/文案纪律」错。逻辑测试抓不到，必须在源码层咬住调用
形状。判据只读源码与文档，不改任何文件；出件时由 build-apk.sh 7e 步调用。
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FW = os.path.join(ROOT, "main", "apps", "app_remote.c")
CUR = os.path.join(ROOT, "tools", "android", "apk", "src", "dev", "readpico", "push",
                   "RemoteCursor.java")
MOUSE = os.path.join(ROOT, "tools", "android", "apk", "src", "dev", "readpico", "push",
                     "RemoteMouseSession.java")
DISP = os.path.join(ROOT, "tools", "android", "apk", "src",
                    "com", "cere", "readpico", "wallpaper", "RemoteDispatcher.java")
HOST = os.path.join(ROOT, "tools", "app_remote_host_test.c")
GRIDTEST = os.path.join(ROOT, "tools", "android", "apk", "test", "RemoteGridTest.java")
SPEC = os.path.join(ROOT, "docs", "ui-layout-spec.md")
LEDGER = os.path.join(ROOT, "docs", "ACCEPTANCE_LEDGER.md")

ok_n = bad_n = 0


def ok(msg):
    global ok_n
    ok_n += 1
    print("  [PASS] " + msg)


def bad(msg):
    global bad_n
    bad_n += 1
    print("  [FAIL] " + msg)


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def main():
    for p in (FW, CUR, MOUSE, DISP, HOST, GRIDTEST, SPEC, LEDGER):
        if not os.path.isfile(p):
            bad("缺文件 " + os.path.relpath(p, ROOT))
            return 1

    fw, cur, mouse, disp = read(FW), read(CUR), read(MOUSE), read(DISP)
    host = read(HOST)
    grid = read(GRIDTEST)
    spec = read(SPEC)
    ledger = read(LEDGER)

    # ── 40a：步长按屏宽比例换算，夹 [20, 320] ──────────────────────────
    if re.search(r"stepPx\s*\(\s*int width\s*,\s*int tier\s*\)", cur):
        if all(k in cur for k in ("STEP_MIN", "STEP_MAX", "Math.rint")):
            if re.search(r"tier\s*==\s*1\s*\?\s*24\s*:\s*\(\s*tier\s*==\s*2\s*\?\s*48\s*:\s*12\s*\)", cur):
                ok("40a 档位 0/1/2 = W/12、W/24、W/48，Math.rint（22.5→22）")
            else:
                bad("40a 除数不是 12/24/48")
        else:
            bad("40a 缺 STEP_MIN / STEP_MAX / Math.rint")
    else:
        bad("40a RemoteCursor.stepPx 缺失")

    if "stepPx(1080, 0) == 90" in grid and "stepPx(2960, 0) == 247" in grid \
            and "stepPx(100, 2) == 20" in grid and "stepPx(9000, 0) == 320" in grid:
        ok("40a 宿主读数 1080→90/45/22、2960→247/123/62、极端夹紧")
    else:
        bad("40a 宿主缺换算读数（1080/2960/夹紧）")

    if re.search(r"return\s+s\s*==\s*3\s*\?\s*0\s*:\s*s;", disp) \
            and "MOUSE_UP, Channel.MOUSE, step" in disp:
        ok("40a 路由只传档位（stepOf 3→0），像素在会话层换算")
    else:
        bad("40a 路由仍传像素或保留位未归 0")

    if "RemoteCursor.stepPx(cursor.width(), tier)" in mouse \
            and "step=\" + step + \" tier=\" + tier" in mouse:
        ok("40a 鼠标会话按 cursor.width() 换算，日志同时记 step 与 tier")
    else:
        bad("40a 鼠标会话未按可用宽换算或日志缺 tier")

    # ── 40b：测量先行（不溢出），30476 的机器牙 ───────────────────────
    if re.search(r"static int rm_text_fit\(", fw):
        if "ui_text_fixed_width_px(px, text)" in fw and '"…"' in fw:
            ok("40b rm_text_fit：先量宽、超宽按码点截尾补省略号")
        else:
            bad("40b rm_text_fit 未量宽或未补省略号")
    else:
        bad("40b rm_text_fit 缺失")

    # 状态区四行必须全走 rm_text_fit，禁止 ui_text 直绘（30476 的形状）
    body = fw[fw.index("static void rm_paint_status"):]
    body = body[:body.index("static void render")]
    fits = len(re.findall(r"rm_text_fit\(fb, UI_MARGIN", body))
    direct = re.findall(r"ui_text\(fb,\s*UI_MARGIN", body)
    if fits >= 4 and not direct:
        ok("40b 状态区四行统一走 rm_text_fit，无 ui_text 直绘")
    else:
        bad("40b 状态区仍有直绘行（rm_text_fit=%d, direct=%d)" % (fits, len(direct)))

    if "int ui_text_fixed_width_px(int px, const char* text)" in host \
            and "g_text_right_max" in host and "40b" in host:
        ok("40b 宿主有字模量宽桩与最右沿记录，40b 用例在案")
    else:
        bad("40b 宿主缺量宽桩 / 最右沿记录 / 40b 用例")

    # ── 40g（42ui2）：模式按钮单行回归，提示不进主控件（U7） ──────────
    # 42 批的两行制（40c）已作废：56 px 按钮塞 26+15 px 两行压到边框，且九宫格
    # 节奏被单侧打破。判据改为「按钮内只允许一行、且没有副字字面量」。
    if '"模式：%s"' in fw and '"长按=步长：%s"' not in fw and '"长按=步长"' not in fw:
        ok("40g 模式按钮只留自身语义「模式：X」，无副字残留")
    else:
        bad("40g 模式按钮仍有副字「长按=步长」")

    one_box = len(re.findall(r"ui_text_box\(fb, \(EpdRect\)\{rm\.x \+ 8", body))
    if one_box == 1:
        ok("40g 模式按钮只画一行 ui_text_box（与体感按钮同基线/字级）")
    else:
        bad("40g 模式按钮绘制行数 %d（应为 1）" % one_box)

    if all(('"%s"' % c) in fw for c in ("大", "中", "小")) and "rm_step_cn" in fw:
        ok("40g 档位名 大/中/小 由 rm_step_cn 统一给（设备不显示像素）")
    else:
        bad("40g rm_step_cn 档位名缺失")

    if "40g" in host and "步长→" in host and "长按=步长" in host:
        ok("40g 宿主单行回归 + 回执行用例在案")
    else:
        bad("40g 宿主缺单行回归用例")

    # ── 40h：提示行只写非显然信息；切档回执行带到期复原 ────────────────
    # 判据锚在函数体内，不认「别处还有这句字面量」——否则只改实现不改注释也能假绿。
    hint_body = fw[fw.index("static void rm_set_mode_hint"):]
    hint_body = hint_body[:hint_body.index("\n}")]
    step_body = fw[fw.index("static app_redraw_t rm_step_cycle"):]
    step_body = step_body[:step_body.index("\n}")]
    if '"长按模式键=调步长"' in hint_body and "方向键" not in hint_body \
            and '"步长→%s"' in step_body and "s_step_flash_until" in step_body \
            and "RM_STEP_FLASH_MS" in step_body \
            and "ctx->now_ms >= s_step_flash_until" in fw:
        ok("40h 提示行「长按模式键=调步长」；回执行「步长→X」1.6 s 后复原")
    else:
        bad("40h 提示行文案或回执行/复原缺失（锚在 rm_set_mode_hint / rm_step_cycle 体内）")

    if "40h" in host and "长按模式键=调步长" in host and "步长→" in host:
        ok("40h 宿主两态提示行 + 回执行复原用例在案")
    else:
        bad("40h 宿主缺提示行/复原用例")

    # ── 40d：旧断言作废登记 ───────────────────────────────────────────
    if "40d" in ledger and ("作废" in ledger or "停用" in ledger):
        ok("40d 台账登记旧断言作废（38j/39f 固定像素）")
    else:
        bad("40d 台账未登记旧断言作废")

    # ── 40e：锚与双冷编（结构侧核对清单，运行读数由门禁给）─────────────
    anchor = os.path.join(ROOT, "tools", "check_frozen_anchor.sh")
    if os.path.isfile(anchor):
        a = read(anchor)
        if "app_remote.c" not in a:
            ok("40e 冻结锚清单不含 app_remote.c（绘制改动在锚外）")
        else:
            bad("40e app_remote.c 被写进冻结锚")
    else:
        bad("40e 冻结锚脚本缺失")

    # ── 40f：二态循环 + 退出两行常留 ─────────────────────────────────
    if body.count("返回遥控：右下角箭头") == 1 and "物理下键" in body:
        ok("40f 退出两行仍常留（U4 复验）")
    else:
        bad("40f 退出两行被文案改动挤掉")
    if "40f" in host and "二态循环回归" in host:
        ok("40f 宿主二态循环 + 退出常留用例在案")
    else:
        bad("40f 宿主缺二态循环回归用例")

    # ── U1/U2/U3/U5/U7：规范落码的形状 ──────────────────────────────
    if '"长按模式键=调步长"' in hint_body and "方向键=移光标" not in body \
            and "点按发送" not in body:
        ok("U7 提示行只写按钮字面表达不了的信息，与键面零重复")
    else:
        bad("U7 提示行仍重复键面字样或缺失")

    # U2：键面只允许 render 与 rm_redraw_keys 两处直调 draw_key（按调用形状数，
    # 不数注释里提到的 `draw_key(`）。
    calls = len(re.findall(r"for \(int i = 0; i < RM_ROWS \* RM_COLS; \+\+i\) draw_key\(fb, i\);", fw))
    if calls == 2:
        ok("U2 键面直绘只有 render 与 rm_redraw_keys 两处")
    else:
        bad("U2 draw_key 逐键直绘出现 %d 处（应为 2：先抹后画被绕过）" % calls)

    # U3：显示值 = 真实值——固件不再出现像素常量
    if not re.search(r"return 40;|return 20;|步长%u|step -> %u px", fw):
        ok("U3 固件不再输出像素值（显示档位名，像素由 APK 算）")
    else:
        bad("U3 固件仍在显示固定像素")

    # ── U6 / 规范文档：七条必须齐全 ─────────────────────────────────
    missing = [u for u in ("U1", "U2", "U3", "U4", "U5", "U6", "U7") if u not in spec]
    if not missing:
        ok("U1..U7 七条规范入库 docs/ui-layout-spec.md")
    else:
        bad("规范文档缺条目 " + ",".join(missing))

    if "30476" in spec and "测量" in spec and "照片" in spec:
        ok("U1 事故对照与 U6 照片清单写入规范")
    else:
        bad("规范缺 30476 对照 / 测量条款 / 照片清单")

    # ── 出件链：42 批牙替换 41 批牙 ────────────────────────────────
    build = read(os.path.join(ROOT, "tools", "android", "apk", "build-apk.sh"))
    if "check_42_uilayout.py" in build:
        ok("出件链 7e 已挂 42 批结构牙")
    else:
        bad("出件链未挂 check_42_uilayout.py")

    print("JUDGEMENT: 42UILAYOUT %s（%d PASS / %d FAIL）"
          % ("PASS" if bad_n == 0 else "FAIL", ok_n, bad_n))
    return 0 if bad_n == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
