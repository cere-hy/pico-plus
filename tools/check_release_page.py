#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""43 批发布页版本一致性门禁（发布硬门）。

发布页上的值必须与真相源逐字节一致，任一不符发布失败：
  D 区块 APK_VERSION_NAME / CODE  ← aapt dump badging 读 APK 产物（构建期）
  D 区块 FW_VERSION                ← CMakeLists.txt PROJECT_VER（构建期）
  E 区块 APK_*/FW_*（文件名/sha/size）← 发布版 APK / factory 包实际出件
  E 区块 DICT_*（文件名/sha/size）   ← 词典静态资源（GitHub Release v1.0-gen10）

「显示值≠真实值」第六次出现的位置在发布页：本地源 v1.6.5 比线上 v1.6.6 旧、
页面写 1.9.27 实际发 1.9.28。本脚本把页面版本渲染点钉死为各 1 次，并逐值比对产物。

内容完整性判据（44 批补）：版本一致性只能证明「写进去的值对」，证不了「该有的行没丢」。
E 区三件（App / 固件 / 词典）必须各 1 行、更多功能 ≥5 项、历史更新含版本条目——
缺一行下载就是一次线上回归，这类回归由存在性判据拦，不靠人眼。

45 批补：隐藏入口不写字 = 用户找不到。新增「如何进入遥控模式」区块（步骤 ≥3、
六个动作字面串、双功能行两个语境各写全、退出/返回两行照设备原文）与「双栏阅读」
详情内的 AI 伴读特征串（字数/分帧/四风格/占位态/API key）。第 14 条内含子判据，
不另占编号；不新增 companion.html 入口链接。

用法：
  python3 tools/check_release_page.py --inject   # 构建期：从产物注入真值到占位符
  python3 tools/check_release_page.py            # 校验：页面值 vs 真相源
默认路径（可用环境变量覆盖）：
  PAGE=/workspace/read-pico-github/index.html
  APK=/workspace/ReadPicoPush-1.9.28-61-6248d4d6.apk
  FW=/workspace/crosspoint_readpico-release-0.3.9-pico26.12.7-release-6889de4e_factory.bin
  DICT=（可选）本机词典文件；不给则用 v1.0-gen10 release 的登记值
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
DICT = Path(os.environ["DICT"]) if os.environ.get("DICT") else None

# 词典是静态资源，不随批出件：真相源 = GitHub Release v1.0-gen10 的 asset。
# 登记值取自该 release 的 asset digest（sha256 2bb228e4935d…479ee7）与 size，
# 与线上旧页标注的「约 8.9 MB · 12.4 万词 · 2bb228e4…9ee7」互为印证。
# 后续若把词典纳入出件链，只需给 DICT=<文件路径>，本脚本自动改读现算值。
DICT_URL = "https://github.com/cere-hy/pico-plus/releases/download/v1.0-gen10/dict.bin"
DICT_REGISTERED = {
    "DICT_FILENAME": "dict.bin",
    "DICT_SHA256_8": "2bb228e4",
    "DICT_SIZE": "9,279,846 B",
}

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
    "DICT_FILENAME": "{{DICT_FILENAME}}",
    "DICT_SHA256_8": "{{DICT_SHA256_8}}",
    "DICT_SIZE": "{{DICT_SIZE}}",
}

# 历史更新区块内版本号是合法出现（历史列举，不是版本渲染）。计数与旧串检查
# 一律先剥离该区间，避免「历史列表里有 1.9.27」被误判成「页面写了旧版本」。
HISTORY_RE = re.compile(r"<!--\s*HISTORY_BLOCK[^>]*-->.*?<!--\s*/HISTORY_BLOCK\s*-->", re.S)


def strip_history(s):
    return HISTORY_RE.sub("", s)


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
    truth = {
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
    if DICT is not None:
        d8, _ = sha8(DICT)
        truth.update({"DICT_FILENAME": DICT.name, "DICT_SHA256_8": d8,
                      "DICT_SIZE": size_fmt(DICT.stat().st_size)})
    else:
        truth.update(DICT_REGISTERED)
    return truth


def inject(truth):
    s = PAGE.read_text(encoding="utf-8")
    for key, placeholder in PH.items():
        s = s.replace(placeholder, truth[key] or ("<MISSING_" + key + ">"))
    PAGE.write_text(s, encoding="utf-8")
    print("INJECT_OK: %s <- %s" % (PAGE.name, ", ".join("%s=%s" % (k, v) for k, v in truth.items())))
    return 0


def check(truth):
    s = PAGE.read_text(encoding="utf-8")
    # 版本渲染计数与旧串检查都在「剥离历史更新区块」后的文本上做。
    render_src = strip_history(s)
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
    render_text = render_src
    for token in (truth["APK_FILENAME"], truth["FW_FILENAME"], truth["DICT_FILENAME"]):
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
    # 旧版本串不得残留（防「写 1.9.27 实际发 1.9.28」）。历史更新区块已剥离。
    stale = [v for v in ("1.9.27", "1.9.26", "1.9.25", "1.6.6", "26.11.31", "42ui2")
             if v in render_src]
    if not stale:
        ok("无旧版本串残留（历史更新区块外）")
    else:
        bad("页面残留旧版本串：" + ",".join(stale))
    if render_src.count("versionCode") == 1:
        ok("versionCode 字样全页 1 次（D 区块唯一渲染）")
    else:
        bad("versionCode 字样全页 %d 次" % render_src.count("versionCode"))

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

    # 判据 11（44 批补 · 内容完整性）：E 区必须三件齐全，词典行与真相源一致。
    # 版本一致性只能证「写进去的值对」，证不了「该有的行没丢」——缺一行下载是线上回归。
    e_rows = len(re.findall(r'class="mono">(?:安卓 App|固件工厂包|词典文件)｜', s))
    dict_line = "词典文件｜%s · %s · %s" % (
        truth["DICT_FILENAME"], truth["DICT_SHA256_8"], truth["DICT_SIZE"])
    if e_rows == 3 and dict_line in s and DICT_URL in s:
        ok("E 区三件齐全（App / 固件 / 词典各 1 行），词典行与 Release asset 一致（%s / %s / %s）"
           % (truth["DICT_FILENAME"], truth["DICT_SHA256_8"], truth["DICT_SIZE"]))
    else:
        bad("E 区下载行 %d 行（应 3 行）或词典行/链接不符，期望：%s（链接 %s）"
            % (e_rows, dict_line, DICT_URL))

    # 判据 12（内容完整性）：更多功能清单存在且 ≥5 项。
    more_items = len(re.findall(r'<details class="more">', s))
    if more_items >= 5:
        ok("「更多功能」区块存在且 %d 项（≥5）" % more_items)
    else:
        bad("「更多功能」区块仅 %d 项（应 ≥5）" % more_items)

    # 判据 13（内容完整性）：历史更新折叠清单存在且含版本条目。
    hist = HISTORY_RE.search(s)
    hist_vers = len(re.findall(r'<span class="v">', hist.group(0))) if hist else 0
    if hist and "历史更新（点开查看）" in hist.group(0) and hist_vers >= 9:
        ok("「历史更新」折叠清单存在，%d 条版本" % hist_vers)
    else:
        bad("「历史更新」区块缺失或版本条目不足（%d 条，应 ≥9）" % hist_vers)

    # 判据 14（45 批补）：隐藏入口区块 + 双功能键两个语境 + 设备原文两行。
    # 子判据「14 附」只在本条内判，不另占编号：双功能行必须同时含首页/阅读页，
    # 且分别紧邻遥控/框选段落，防「只写一半」。
    entry_m = re.search(r'<section[^>]*id="entry"[^>]*>.*?</section>', s, re.S)
    entry = entry_m.group(0) if entry_m else ""
    steps = len(re.findall(r'<li\b', entry))
    entry_literals = ["屏幕顶部边缘向下滑", "第 5 个圆钮", "虚线方框",
                      "遥控 Remote", "框选段落", "功能随所在界面切换"]
    missing_literals = [v for v in entry_literals if v not in entry]
    device_lines = ["退出：物理下键 → 功能菜单 → 首页", "返回遥控：右下角箭头"]
    missing_device = [v for v in device_lines if v not in entry]
    dual_m = re.search(r'<p[^>]*>([^<]*这颗钮是双功能的[^<]*)</p>', entry)
    dual = dual_m.group(1) if dual_m else ""
    dual_ok = bool(
        "首页" in dual and "阅读页" in dual
        and re.search(r"首页[^；。]*遥控", dual)
        and re.search(r"阅读页[^；。]*框选段落", dual)
    )
    if entry and "如何进入遥控模式" in entry and steps >= 3 and not missing_literals \
            and not missing_device and dual_ok:
        ok("「如何进入遥控模式」区块存在，%d 步；六字面串齐全，双功能行两语境写全，设备原文两行在" % steps)
    else:
        bad("进入区块判据失败：区块=%s 步骤=%d 缺字面串=%s 缺设备原文=%s 双功能两语境=%s"
            % (bool(entry), steps, missing_literals, missing_device, dual_ok))

    # 判据 15（45 批补）：AI 伴读正文并入双栏阅读详情；不新增 companion.html 入口。
    more_m = re.search(r'<details class="more">\s*<summary><b>双栏阅读</b>.*?</details>', s, re.S)
    more = more_m.group(0) if more_m else ""
    companion_literals = ["180～220 字", "Unicode 码点", "3～4 帧", "毒舌双语译者",
                          "摘要生成中…", "API key"]
    missing_companion = [v for v in companion_literals if v not in more]
    if more and not missing_companion and "companion.html" not in s:
        ok("「双栏阅读」详情含 AI 伴读六特征串，且未新增 companion.html 入口")
    else:
        bad("AI 伴读合并判据失败：缺特征串=%s companion.html 出现=%d 次"
            % (missing_companion, s.count("companion.html")))

    print("JUDGEMENT: RELEASE_PAGE %s（%d PASS / %d FAIL）"
          % ("PASS" if red == 0 else "FAIL", okc, red))
    return 0 if red == 0 else 1


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else ""
    for p in (PAGE, APK, FW, AAPT):
        if mode != "--inject" and not p.exists():
            print("MISSING: %s" % p)
            return 1
    if DICT is not None and not DICT.exists():
        print("MISSING: %s" % DICT)
        return 1
    truth = collect_truth()
    if mode == "--inject":
        return inject(truth)
    return check(truth)


if __name__ == "__main__":
    sys.exit(main())
