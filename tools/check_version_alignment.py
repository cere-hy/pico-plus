#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""40 批版本统一 · 出件期一致性门禁。

根因：39/40 批只改 AndroidManifest（56/1.9.23、57/1.9.24），忘改
UpdateChecker 的硬编码常量（停在 38 批的 55/1.9.22）。同 sha 6b16a371
在 aapt 里是 56/1.9.23，在 UI 诊断行却是 55/1.9.22——OTA 判定用常量比
feed，会认为设备停在旧版。

40 批修法：PackageManager 是运行时唯一真相，MainActivity.onCreate 最早处
绑定；UI/OTA/壁纸诊断全部走 currentCode()/currentName() 读口。本脚本在出件
期把「Manifest ↔ 兜底常量 ↔ 全部消费者」钉死，防止只改一处再次漂移。

用法 / usage: python3 tools/check_version_alignment.py
不进常驻门禁（门禁项数冻结 16/17），由 build-apk.sh 7f 步调用。
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MANIFEST = ROOT / "tools/android/apk/AndroidManifest.xml"
UC = ROOT / "tools/android/apk/src/dev/readpico/push/UpdateChecker.java"
MA = ROOT / "tools/android/apk/src/dev/readpico/push/MainActivity.java"
WC = ROOT / "tools/android/apk/src/com/cere/readpico/wallpaper/WallpaperCoordinator.java"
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
    manifest = txt(MANIFEST)
    uc = txt(UC)
    ma = txt(MA)
    wc = txt(WC)
    build = txt(BUILD)

    m = re.search(r'android:versionCode="(\d+)"', manifest)
    n = re.search(r'android:versionName="([^"]+)"', manifest)
    if not m or not n:
        bad("AndroidManifest 缺 versionCode / versionName")
        print("JUDGEMENT: VERSION_ALIGN FAIL（%d PASS / %d FAIL）" % (okc, red))
        return 1
    code, name = m.group(1), n.group(1)

    c = re.search(r'public static final int CURRENT_VERSION_CODE\s*=\s*(\d+)\s*;', uc)
    v = re.search(r'public static final String CURRENT_VERSION_NAME\s*=\s*"([^"]+)"\s*;', uc)
    if not c or not v:
        bad("UpdateChecker 缺 CURRENT_VERSION_* 兜底常量")
    else:
        if c.group(1) == code:
            ok("兜底 versionCode=%s 与 Manifest 一致" % code)
        else:
            bad("兜底 versionCode=%s 与 Manifest %s 不一致（39/40 批漂移同型）"
                % (c.group(1), code))
        if v.group(1) == name:
            ok("兜底 versionName=%s 与 Manifest 一致" % name)
        else:
            bad("兜底 versionName=%s 与 Manifest %s 不一致"
                % (v.group(1), name))

    # 运行时真相：必须在 onCreate 里用 PackageManager 绑定，且只能绑一次。
    if "getPackageInfo(getPackageName()" in ma and "bindFromPackageManager" in ma:
        ok("MainActivity.onCreate 用 PackageManager 绑定运行时版本")
    else:
        bad("MainActivity 未见 PackageManager → bindFromPackageManager 接线")
    if "getLongVersionCode()" in ma:
        ok("API 28+ 走 getLongVersionCode()，低版本回退 versionCode")
    else:
        bad("缺 getLongVersionCode()：高位 versionCode 会被截断")
    if "public static void resetBindingForTest()" in uc:
        ok("绑定态可被宿主测试复位（不污染生产路径）")
    else:
        bad("缺 resetBindingForTest()，测试间绑定态会串")
    for api in ("public static int currentCode()", "public static String currentName()"):
        if api in uc:
            ok("读口 %s 在案" % api.split("(")[0].split()[-1])
        else:
            bad("缺读口 %s" % api.split("(")[0].split()[-1])

    # 消费者不得再直接读常量：MainActivity 的 UI/OTA 诊断、壁纸生成/推送诊断。
    for label, src in (("MainActivity", ma), ("WallpaperCoordinator", wc)):
        hits = re.findall(r'CURRENT_VERSION_(?:CODE|NAME)', src)
        if not hits:
            ok("%s 不直读常量，全部走 currentCode/currentName" % label)
        else:
            bad("%s 仍直读兜底常量 %d 处：%s" % (label, len(hits), sorted(set(hits))))
    if "CURRENT_APP_VER" in ma:
        bad("MainActivity 仍有硬编码 CURRENT_APP_VER（壁纸诊断版本漂移）")
    else:
        ok("壁纸诊断版本串不再硬编码（随 PackageManager 走）")

    # 具体三处消费者钉死：UI 身份行、OTA 判定、壁纸生成/推送诊断。
    ui_ok = ("formatApkInfo(" in ma
             and re.search(r'formatApkInfo\([^;]*currentName\(\)[^;]*currentCode\(\)', ma, re.S))
    if ui_ok:
        ok("UI 身份行 APK ver/versionCode 实参取自 current* 读口")
    else:
        bad("UI 身份行仍可能取常量（formatApkInfo 实参未走 current*）")
    if re.search(r'UpdateChecker\.decide\([^;]*currentCode\(\)', ma, re.S):
        ok("OTA 判定以 currentCode() 比 feed（不是兜底常量）")
    else:
        bad("OTA 判定未用 currentCode()")
    if len(re.findall(r'UpdateChecker\.currentCode\(\)', wc)) >= 2:
        ok("壁纸生成 / 推送两处诊断都走 currentCode()")
    else:
        bad("壁纸诊断 currentCode() 不足两处")

    # 出件链必须调用本脚本，防止只改源码不跑门禁。
    if "check_version_alignment.py" in build:
        ok("出件链 build-apk.sh 调用本门禁")
    else:
        bad("出件链未调用 check_version_alignment.py")

    print("JUDGEMENT: VERSION_ALIGN %s（%d PASS / %d FAIL）"
          % ("PASS" if red == 0 else "FAIL", okc, red))
    return 0 if red == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
