#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""43 批发布收口 · 挂账清算结构牙（7d 空号补位）。

清五笔挂账，全部是构建期可判的源码形状：
  1. 40i 断言入链：短按切态档位不变 / 长按档位+1 模式不变 / 连按三次回默认；
  2. show() 重入守卫：RemoteControlPanel.show() 有 dialog.isShowing() 早退；
  3. fw_tag 与真实串对齐：PROJECT_VER 从 CMake 动态读取（43 批 26.12.7-release→[127]，
     47 批起 26.12.9-reanchor→[129]），按 minor*10+patch 编码，判据不钉死具体版本串；
  4. run_26930_gates.sh 补 exit "$rc"：外层退出码与判决同源；
  5. 版本三处一致：Manifest ↔ UpdateChecker 兜底 ↔ UpdateCheckerTest，
     期望值从 Manifest 动态读取（43 批 61/1.9.28 → 48 批 62/1.9.29），不钉死。

不进常驻门禁（门禁项数冻结），由 build-apk.sh 7d 步调用（补 39 批网格牙下线后的空号）。
历史批钉值改动态读取：升版不再造成假红（47/48 发布纪律：不放宽判据、只去快照钉值）。
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HOST = ROOT / "tools/app_remote_host_test.c"
PANEL = ROOT / "tools/android/apk/src/dev/readpico/push/RemoteControlPanel.java"
MANIFEST = ROOT / "tools/android/apk/AndroidManifest.xml"
UC = ROOT / "tools/android/apk/src/dev/readpico/push/UpdateChecker.java"
UCTEST = ROOT / "tools/android/apk/test/UpdateCheckerTest.java"
CMAKE = ROOT / "CMakeLists.txt"
GATE = ROOT.parent / "run_26930_gates.sh"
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


def txt(p):
    return p.read_text(encoding="utf-8") if p.exists() else ""


def main():
    host = txt(HOST)
    panel = txt(PANEL)
    manifest = txt(MANIFEST)
    uc = txt(UC)
    uctest = txt(UCTEST)
    cmake = txt(CMAKE)
    gate = txt(GATE)
    build = txt(BUILD)

    # ── 40i：唯一隐藏交互的单列硬判据 ─────────────────────────────────
    if "40i" in host and "short_keeps_step" in host and "hold_keeps_mode" in host \
            and "triple_back" in host and "连按三次回默认" in host:
        ok("40i 三判据入链（短按档位不变 / 长按模式不变 / 三次回默认）")
    else:
        bad("40i 断言或其三个判据分量缺失")
    # 判据须咬在函数体内，不是注释里提一句
    if "check(short_keeps_step && hold_keeps_mode && triple_back" in host:
        ok("40i check() 实参咬住三个布尔分量（防只改注释假绿）")
    else:
        bad("40i check() 未咬住三判据分量")

    # ── show() 重入守卫 ──────────────────────────────────────────────
    show_body = panel[panel.find("public void show()"):panel.find("public void show()") + 600] \
        if "public void show()" in panel else ""
    if "dialog.isShowing()" in show_body and "refresh();" in show_body and "return;" in show_body \
            and "重入守卫" in show_body:
        ok("show() 重入守卫：已显示则只 refresh 早退，不重建 dialog/订阅")
    else:
        bad("show() 缺重入守卫或其早退分支")

    # ── fw_tag 与真实版本串对齐（动态读取，不钉死具体串）───────────────
    m = re.search(r'set\(PROJECT_VER\s+"0\.3\.9-pico(\d+)\.(\d+)\.(\d+)-(release|reanchor)"\)', cmake)
    if m:
        minor, patch = int(m.group(2)), int(m.group(3))
        expected = minor * 10 + patch
        ok("fw_tag：PROJECT_VER=26.12.%d-%s → minor*10+patch=[%d]（动态对齐）"
           % (patch, m.group(4), expected))
    else:
        bad("PROJECT_VER 非 0.3.9-pico<minor>.<patch>-(release|reanchor)，fw_tag 编码失效")
    # fw_tag 算法本体仍在（动态解析 esp_app_get_description，不许硬编码 [127]）
    loop = txt(ROOT / "main/app/app_loop.c")
    if "esp_app_get_description()->version" in loop and "minor * 10 + patch" in loop \
            and "[%d]" in loop:
        ok("fw_tag 仍动态解析版本串，未硬编码 [127]（单一真相）")
    else:
        bad("fw_tag 被改成硬编码或脱离 PROJECT_VER")

    # ── exit $rc：外层退出码与判决同源 ─────────────────────────────────
    if "GATE_RC=$rc" in gate and re.search(r'exit\s+"?\$rc"?', gate):
        ok("run_26930_gates.sh 补 exit $rc（外层 $? 反映判决，陷阱结构性消失）")
    else:
        bad("run_26930_gates.sh 仍只 echo 判决行、未 exit $rc")

    # ── 版本三处一致（期望值从 Manifest 动态读取，不钉死）──────────────
    mc = re.search(r'android:versionCode="(\d+)"', manifest)
    mn = re.search(r'android:versionName="([^"]+)"', manifest)
    uc_code = re.search(r'CURRENT_VERSION_CODE\s*=\s*(\d+)', uc)
    uc_name = re.search(r'CURRENT_VERSION_NAME\s*=\s*"([^"]+)"', uc)
    want_code = mc.group(1) if mc else '?'
    want_name = mn.group(1) if mn else '?'
    if mc and mn and int(want_code) > 0 and want_name:
        ok("AndroidManifest = %s / %s（真相源）" % (want_code, want_name))
    else:
        bad("AndroidManifest 版本字段缺失")
    if uc_code and uc_name and (uc_code.group(1), uc_name.group(1)) == (want_code, want_name):
        ok("UpdateChecker 兜底常量 = Manifest 同值 %s / %s" % (want_code, want_name))
    else:
        bad("UpdateChecker 兜底常量未与 Manifest 对齐（%s/%s vs %s/%s）"
            % (uc_code.group(1) if uc_code else '?', uc_name.group(1) if uc_name else '?',
               want_code, want_name))
    if ("CURRENT_VERSION_CODE == %s" % want_code) in uctest \
            and ('"%s".equals(UpdateChecker.CURRENT_VERSION_NAME)' % want_name) in uctest:
        ok("UpdateCheckerTest 断言与 Manifest 同值 %s / %s" % (want_code, want_name))
    else:
        bad("UpdateCheckerTest 断言未与 Manifest 对齐")

    # ── 出件链挂位：7d 补空号 ─────────────────────────────────────────
    if "check_43_release.py" in build and "7d" in build:
        ok("出件链 build-apk.sh 7d 挂 check_43_release.py（空号补位）")
    else:
        bad("出件链 7d 未挂本牙")

    print("JUDGEMENT: 43RELEASE %s（%d PASS / %d FAIL）"
          % ("PASS" if red == 0 else "FAIL", okc, red))
    return 0 if red == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
