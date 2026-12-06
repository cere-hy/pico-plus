#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""43 批发布页版本一致性门禁（发布硬门）。

发布页上的三个值必须与产物逐字节一致，任一不符发布失败：
  D 区块 APK_VERSION_NAME / CODE  ← aapt dump badging 读 APK 产物（构建期）
  D 区块 FW_VERSION                ← CMakeLists.txt PROJECT_VER（构建期）
  E 区块 APK_*/FW_*（文件名/sha/size）← 发布版 APK / factory 包实际出件

「显示值≠真实值」第六次出现的位置在发布页：本地源 v1.6.5 比线上 v1.6.6 旧、
页面写 1.9.27 实际发 1.9.28。本脚本把页面版本渲染点钉死为各 1 次，并逐值比对产物。

用法：
  python3 tools/check_release_page.py --inject   # 构建期：从产物注入真值到占位符
  python3 tools/check_release_page.py            # 校验：页面值 vs 产物真相源
默认路径（可用环境变量覆盖）：
  PAGE=/workspace/read-pico-github/index.html
  APK=/workspace/ReadPicoPush-1.9.28-61-6248d4d6.apk
  FW=/workspace/crosspoint_readpico-release-0.3.9-pico26.12.7-release-6889de4e_factory.bin
"""
import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PAGE = Path(os.environ.get("PAGE", str(ROOT / "index.html")))
APK = Path(os.environ.get("APK", "/workspace/ReadPicoPush-1.9.28-61-6248d4d6.apk"))
FW = Path(os.environ.get("FW", "/workspace/crosspoint_readpico-release-0.3.9-pico26.12.7-release-6889de4e_factory.bin"))
AAPT = Path(os.environ.get("AAPT", "/opt/android-sdk/build-tools/34.0.0/aapt"))
CMAKE = ROOT / "CMakeLists.txt"

PH = {
    "APK_VERSION_NAME": "{{APK_VERSION_NAME}}",
    "APK_VERSION_CODE": "{{APK_VERSION_CODE}}",
    "APK_FILENAME": "{{APK_FILENAME}}",
    "APK_SHA256_8": "{{APK_SHA256_8}}",
    "APK_SIZE": "{{APK_SIZE}}",
    "FW_VERSION": "{{FW_VERSION}}",
    "FW_FILENAME": "{{FW_FILENAME}}",
    "FW_SHA256_8": "{{FW_SHA256_8}}",
    "FW_SIZE": "{{FW_SIZE}}",
}


def sha8(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()[:8], h.hexdigest()


def size_fmt(n):
    return "%s B" % format(n, ",")


def aapt_badging(apk):
    out = subprocess.check_output([str(AAPT), "dump", "badging", str(apk)],
                                  text=True, stderr=subprocess.STDOUT)
    name = re.search(r"versionName='([^']+)'", out)
    code = re.search(r"versionCode='(\d+)'", out)
    return (code.group(1), name.group(1)) if (name and code) else (None, None)


def cmake_version():
    # 只取字面量版本串；跳过 `set(PROJECT_VER "$ENV{PICO_PROJECT_VER}")` 那条环境变量分支。
    for val in re.findall(r'set\(PROJECT_VER\s+"([^"]+)"\)', CMAKE.read_text(encoding="utf-8")):
        if "$ENV{" not in val:
            return val
    return None


def collect_truth():
    code, name = aapt_badging(APK)
    a8, _ = sha8(APK)
    apk_sz = APK.stat().st_size
    f8, _ = sha8(FW)
    fw_sz = FW.stat().st_size
    fw_ver = cmake_version()
    return {
        "APK_VERSION_CODE": code,
        "APK_VERSION_NAME": name,
        "APK_FILENAME": APK.name,
        "APK_SHA256_8": a8,
        "APK_SIZE": size_fmt(apk_sz),
        "FW_VERSION": fw_ver,
        "FW_FILENAME": FW.name,
        "FW_SHA256_8": f8,
        "FW_SIZE": size_fmt(fw_sz),
    }


def inject(truth):
    s = PAGE.read_text(encoding="utf-8")
    for key, placeholder in PH.items():
        s = s.replace(placeholder, truth[key] or ("<MISSING_" + key + ">"))
    PAGE.write_text(s, encoding="utf-8")
    print("INJECT_OK: %s <- %s" % (PAGE.name, ", ".join("%s=%s" % (k, v) for k, v in truth.items())))
    return 0


def check(truth):
    s = PAGE.read_text(encoding="utf-8")
    okc = red = 0

    def ok(m):
        nonlocal okc
        okc += 1
        print("  [PASS] " + m)

    def bad(m):
        nonlocal red
        red += 1
        print("  [FAIL] " + m)

    # 判据 1：无残留占位符；APK 版本串、FW_VERSION 全页各恰好 1 次。
    leftover = [v for v in PH.values() if v in s]
    if not leftover:
        ok("无未注入的占位符")
    else:
        bad("页面残留占位符：" + ",".join(leftover))

    apk_ver = truth["APK_VERSION_NAME"]
    fw_ver = truth["FW_VERSION"]
    # 文件名里的版本是「出件绑定」不是「版本渲染」：先把两个文件名 token 从文本里
    # 挖掉，再数版本串——判据「各只出现 1 次」针对渲染文本，不针对文件名的一部分。
    render_text = s
    for token in (truth["APK_FILENAME"], truth["FW_FILENAME"]):
        if token:
            render_text = render_text.replace(token, "")
    n_apk = render_text.count(apk_ver) if apk_ver else -1
    n_fw = render_text.count(fw_ver) if fw_ver else -1
    if n_apk == 1:
        ok("APK 版本 %s 渲染文本恰好 1 次（文件名内的版本不计）" % apk_ver)
    else:
        bad("APK 版本 %s 渲染文本出现 %d 次（应恰好 1 次）" % (apk_ver, n_apk))
    if n_fw == 1:
        ok("固件版本 %s 渲染文本恰好 1 次（文件名内的版本不计）" % fw_ver)
    else:
        bad("固件版本 %s 渲染文本出现 %d 次（应恰好 1 次）" % (fw_ver, n_fw))
    # 旧版本串不得残留（防「写 1.9.27 实际发 1.9.28」）
    stale = [v for v in ("1.9.27", "1.9.26", "1.9.25", "1.6.6", "26.11.31", "42ui2")
             if v in s]
    if not stale:
        ok("无旧版本串残留")
    else:
        bad("页面残留旧版本串：" + ",".join(stale))
    if s.count("versionCode") == 1:
        ok("versionCode 字样全页 1 次（D 区块唯一渲染）")
    else:
        bad("versionCode 字样全页 %d 次" % s.count("versionCode"))

    # 判据 4：D 区块版本值与构建期 aapt / CMake 读数一致。
    if ("配套 App：%s（versionCode %s）" % (apk_ver, truth["APK_VERSION_CODE"])) in s:
        ok("D 区块 APK 版本/Code 与 aapt badging 一致（%s / %s）"
           % (apk_ver, truth["APK_VERSION_CODE"]))
    else:
        bad("D 区块 APK 版本/Code 与 aapt 读数不符")
    if ("固件：%s" % fw_ver) in s:
        ok("D 区块固件版本与 CMake PROJECT_VER 一致（%s）" % fw_ver)
    else:
        bad("D 区块固件版本与 CMake PROJECT_VER 不符")

    # 判据 2/3：E 区块下载行与产物文件名 / sha / size 逐字节一致。
    apk_line = "安卓 App｜%s · %s · %s" % (
        truth["APK_FILENAME"], truth["APK_SHA256_8"], truth["APK_SIZE"])
    fw_line = "固件工厂包｜%s · %s · %s" % (
        truth["FW_FILENAME"], truth["FW_SHA256_8"], truth["FW_SIZE"])
    if apk_line in s:
        ok("E 区块 APK 行与产物一致（%s / %s / %s）"
           % (truth["APK_FILENAME"], truth["APK_SHA256_8"], truth["APK_SIZE"]))
    else:
        bad("E 区块 APK 行与产物不符，期望：" + apk_line)
    if fw_line in s:
        ok("E 区块固件行与产物一致（%s / %s / %s）"
           % (truth["FW_FILENAME"], truth["FW_SHA256_8"], truth["FW_SIZE"]))
    else:
        bad("E 区块固件行与产物不符，期望：" + fw_line)

    # 下载链接指向的文件名与 E 区块文件名一致（不许文字描述版本代替文件名）。
    if truth["APK_FILENAME"] in s and truth["FW_FILENAME"] in s:
        ok("下载链接文件名与出件文件名一致")
    else:
        bad("下载链接未指向实际出件文件名")

    print("JUDGEMENT: RELEASE_PAGE %s（%d PASS / %d FAIL）"
          % ("PASS" if red == 0 else "FAIL", okc, red))
    return 0 if red == 0 else 1


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else ""
    for p in (PAGE, APK, FW, AAPT):
        if mode != "--inject" and not p.exists():
            print("MISSING: %s" % p)
            return 1
    truth = collect_truth()
    if mode == "--inject":
        return inject(truth)
    return check(truth)


if __name__ == "__main__":
    sys.exit(main())
