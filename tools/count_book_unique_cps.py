#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""49 批 · 全书唯一字数离线计数（Q3 的“工作集”分母）。

设备日志只能给出「本次会话真正栅格化过的字数」（cache store），拿不到全书分母。
把书源文本（UTF-8 .txt/.md）放到本机跑一遍，就得到全书唯一码位数与 CJK 唯一字数；
两者相除得到「槽位数 / 工作集」的覆盖率。

用法：
  python3 tools/count_book_unique_cps.py 某本书.txt
  python3 tools/count_book_unique_cps.py 某本书.txt --json
"""
import argparse
import json
import sys
import unicodedata
from pathlib import Path


def is_cjk(cp):
    # 常用汉字 + 扩展 A + 兼容区 + 中文标点。/ Common CJK plus Ext-A, compat and punctuation.
    return (0x3400 <= cp <= 0x4DBF or 0x4E00 <= cp <= 0x9FFF
            or 0xF900 <= cp <= 0xFAFF or 0x3000 <= cp <= 0x303F
            or 0xFF00 <= cp <= 0xFFEF)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("path")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    p = Path(args.path)
    text = p.read_text(encoding="utf-8", errors="replace")
    # 去掉 BOM 与不可见控制符，避免把排版字符算进工作集。
    text = text.replace("\ufeff", "")
    unique = {ord(ch) for ch in text
              if not unicodedata.category(ch).startswith("C")}
    cjk = {cp for cp in unique if is_cjk(cp)}
    data = {
        "file": str(p),
        "chars": len(text),
        "unique_cps": len(unique),
        "unique_cjk": len(cjk),
        "slots_note": "字形缓存按 (codepoint,size,weight,stroke) 分槽；"
                      "单字号单字重下槽数≈unique_cps",
    }
    if args.json:
        print(json.dumps(data, ensure_ascii=False, indent=2))
    else:
        print("file        : %s" % data["file"])
        print("chars       : %d" % data["chars"])
        print("unique cps  : %d" % data["unique_cps"])
        print("unique CJK  : %d" % data["unique_cjk"])
        print("note        : %s" % data["slots_note"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
