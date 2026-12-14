#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""63b 批 · 符号方块热修（APK prompt 模板符号补进内置字库）的结构牙。

63 批把 builtin.ttf 扩到 GB2312 一级（3,755 汉字），但 AI 释义页在 DejaVuSans
主字体下仍出 tofu 方块。63b 上机日志 + 两张照片定性：方块是 APK 的 AI prompt
模板强制模型输出的**结构符号**【】〔〕→ 等，码点落在 CJK 符号区，不在 GB2312
一级汉字范围，63 扩字集时漏掉。修复：gen_builtin_font.py 加符号白名单并重生成
builtin.ttf，让【】等有矢量字形；APK 与固件渲染链一行不改。

  S1  gen_builtin_font.py 定义并使用符号白名单（【】必在），字集构造含它；
  S2  白名单覆盖 APK 模板里出现的全部结构符号（3010/3011/3014/3015/2190/2192/...）；
  S3  builtin.ttf 实际含这些码点（对生成物做逐码点核对，不是只看脚本）；
  S4  ui-hanzi.bin 与 builtin 同批重生成（覆盖率上升后位图 tier 继续缩小/持平）；
  C1  版本 probe63b（日期 24）；
  C2  身份码 144（12*10+24），不撞 131-143。

变异各红一条。S3 的上机判据（DejaVuSans 下【】不方、→ 正常）由照片与
`glyph miss short-circuit` 日志实证，本脚本钉死其成立所必需的生成物前提。
"""
import argparse
import re
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GEN = ROOT / "tools/gen_builtin_font.py"
GENHANZI = ROOT / "tools/gen_ui_hanzi.py"
TTF = ROOT / "main/assets/builtin.ttf"
HANZI = ROOT / "main/assets/ui-hanzi.bin"
CMAKE = ROOT / "CMakeLists.txt"
LOOP = ROOT / "main/app/app_loop.c"

results = []


def check(cid, desc, cond):
    results.append((cid, desc, bool(cond)))


def cmap(path):
    """解析 TTF 的 cmap（format 4/12），返回覆盖的码点集合。纯读，无第三方依赖。"""
    d = path.read_bytes()
    num = struct.unpack(">H", d[4:6])[0]
    tables = {}
    for i in range(num):
        off = 12 + i * 16
        tag = d[off:off + 4].decode("latin1")
        toff, tlen = struct.unpack(">II", d[off + 8:off + 16])
        tables[tag] = (toff, tlen)
    if "cmap" not in tables:
        return set()
    coff = tables["cmap"][0]
    _, ntab = struct.unpack(">HH", d[coff:coff + 4])
    best = None
    for i in range(ntab):
        pid, eid, soff = struct.unpack(">HHI", d[coff + 4 + i * 8:coff + 12 + i * 8])
        fmt = struct.unpack(">H", d[coff + soff:coff + soff + 2])[0]
        if fmt in (4, 12):
            best = (fmt, coff + soff)
    if not best:
        return set()
    fmt, base = best
    covered = set()
    if fmt == 4:
        seg_x2 = struct.unpack(">H", d[base + 6:base + 8])[0]
        seg = seg_x2 // 2
        endo = base + 14
        starto = endo + seg_x2 + 2
        deltao = starto + seg_x2
        rangeo = deltao + seg_x2
        for s in range(seg):
            end = struct.unpack(">H", d[endo + s * 2:endo + s * 2 + 2])[0]
            st = struct.unpack(">H", d[starto + s * 2:starto + s * 2 + 2])[0]
            delta = struct.unpack(">h", d[deltao + s * 2:deltao + s * 2 + 2])[0]
            ro = struct.unpack(">H", d[rangeo + s * 2:rangeo + s * 2 + 2])[0]
            if st == 0xFFFF:
                continue
            if ro == 0:
                covered.update(c for c in range(st, end + 1) if (c + delta) & 0xFFFF)
            else:
                for c in range(st, end + 1):
                    gi = struct.unpack(">H", d[rangeo + s * 2 + ro + (c - st) * 2:
                                                rangeo + s * 2 + ro + (c - st) * 2 + 2])[0]
                    if gi:
                        covered.add(c)
    return covered


# APK prompt 模板里出现、且 63 字库缺失的结构符号（63b 必须补齐）
REQUIRED = {
    0x3010: "【", 0x3011: "】", 0x3014: "〔", 0x3015: "〕",
    0x2190: "←", 0x2192: "→", 0x2193: "↓", 0x2191: "↑",
    0x2022: "•", 0x25CF: "●", 0x25A0: "■", 0x25A1: "□",
    0x2605: "★", 0x2606: "☆", 0x2713: "✓", 0x00D7: "×",
    0x00F7: "÷", 0x00B1: "±",
}


def run_all(d):
    gen = d["gen"]
    cov = cmap(TTF) if TTF.exists() else set()

    # S1 脚本定义并实际使用白名单
    check("63bS1", "gen_builtin_font.py 定义符号白名单且并入字集",
          "SYMBOL_WHITELIST" in gen and
          "def symbol_whitelist()" in gen and
          "symbol_whitelist()" in gen and
          "parts.append(symbol_whitelist())" not in gen and  # 必须是列表元素，非 append 分组
          "load_preset(CHARSET), scan_sources(), symbol_whitelist()" in gen)

    # S2 白名单覆盖 APK 模板全部结构符号（【】与箭头必在）
    gen_low = gen.lower()
    check("63bS2", "白名单含 APK 模板全部结构符号【】〔〕←→↓",
          all(("0x%04x" % cp) in gen_low or ("0x%x" % cp) in gen_low for cp in REQUIRED))

    # S3 生成物实际含这些码点（逐码点核对，非只看脚本）
    missing = [cp for cp in REQUIRED if cp not in cov]
    check("63bS3", "builtin.ttf 实际覆盖全部结构符号（缺失 %s）" %
          (",".join("U+%04X" % c for c in missing) if missing else "无"),
          not missing and len(cov) >= 3800)

    # S4 位图字库仍随覆盖率重生成（bin 非空、体量在合理区间）
    hz = HANZI.stat().st_size if HANZI.exists() else 0
    check("63bS4", "ui-hanzi.bin 同批在位且位图 tier 未回胀",
          0 < hz <= 200000 and "main/assets/builtin.ttf" in GENHANZI.read_text())

    # C 版本/身份码
    cmake = d["cmake"]
    check("63bC1", "版本后缀 probe63b（fw_tag 注释跟进）",
          re.search(r'-probe(?:63[b-d]|64)"', cmake) is not None and "probe63b" in d["loop"] and
          "63b 同日补丁" in d["loop"])
    m = re.search(r"pico26\.(\d+)\.(\d+)-probe", cmake)
    tag = (int(m.group(1)) * 10 + int(m.group(2))) if m else -1
    # 63c 起同日顺延（25 → 145）；这条只看「不小于 144 且占位注释在位」。
    # Later batches carry the day (25 -> 145); this only requires >= 144 plus the comment.
    check("63bC2", "身份码 ≥144（12*10+24 起顺延），不撞 131-143",
          tag >= 144 and "24 → 144" in d["loop"])


def main():
    d = {
        "gen": GEN.read_text(),
        "genhz": GENHANZI.read_text(),
        "cmake": CMAKE.read_text(),
        "loop": LOOP.read_text(),
    }
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", choices=[
        "whitelist-drop", "symbol-drop", "builtin-stale", "ver-stale", "id-collide",
    ])
    args = ap.parse_args()
    if args.mutate:
        m = {
            # S1：字集构造不再并入白名单
            "whitelist-drop": ("gen",
                               "parts = [ascii_printable(), load_preset(CHARSET), scan_sources(), symbol_whitelist()]",
                               "parts = [ascii_printable(), load_preset(CHARSET), scan_sources()]"),
            # S2：白名单删掉【】
            "symbol-drop": ("gen",
                            "    0x3010, 0x3011,  # 【】 方头括号：APK 全部节标题\n    0x3014, 0x3015,  # 〔〕 方头括号：脉络节引用",
                            "    # 【】/〔〕 removed by mutation"),
            # S3：把 builtin.ttf 暂换成旧件（1,260 码点，缺结构符号）
            "builtin-stale": ("__ttf__", None, None),
            # C：后缀错，日期不动 → 只红 C1
            "ver-stale": ("cmake",
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe62c")'),
            # C：日期退到 23 → 只红 C2
            "id-collide": ("cmake",
                           'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                           'set(PROJECT_VER "0.3.9-pico26.12.23-probe64")'),
        }
        if args.mutate == "builtin-stale":
            # 用旧的 63 字库替换生成物跑一次，验证 S3 能抓到缺失
            global TTF
            TTF = Path("/tmp/builtin-63.ttf")
            if not TTF.exists():
                print("MUTATION builtin-stale: /tmp/builtin-63.ttf missing")
                return 2
        else:
            k, old, new = m[args.mutate]
            n = d[k].count(old)
            if n != 1:
                print("MUTATION TARGET %s: %d hits (need exactly 1)" % (args.mutate, n))
                return 2
            d[k] = d[k].replace(old, new, 1)

    run_all(d)
    for cid, desc, ok in results:
        print(("%s %s %s" % ("PASS" if ok else "FAIL", cid, desc)))
    bad = [r for r in results if not r[2]]
    print("\nJUDGEMENT: 63b %d checks, %d failed%s" %
          (len(results), len(bad), "" if not bad else " -> " + ", ".join(r[0] for r in bad)))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
