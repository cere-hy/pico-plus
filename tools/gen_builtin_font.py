#!/usr/bin/env python3
"""Scan UI strings, merge GB2312 level 1, and subset OFL Noto Sans SC into
main/assets/builtin.ttf.

63 批：字集不再只来自源码字符串。AI 释义页的中文是**第三种文本源**——由模型自由
生成，谁也无法预先扫出来。旧字集只有 1,260 个码点，遇到「警、素、谨、慎」这类
常用字就掉进 1-bit 位图，同一行里粗细交替。现在把 GB2312 一级（3,755 字）整体并入，
覆盖日常中文的自由文本；仍是子集，不是全量（全量 3.55 MB 超分区）。
Batch 63: the charset is no longer just source-string literals. AI definitions are a third
text source generated freely at runtime, impossible to pre-scan. The old 1,260-codepoint set
dropped common characters into the 1-bit bitmap, producing mixed stroke weights within one
line. GB2312 level 1 (3,755) is now merged in; still a subset, not the full 3.55 MB face.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CHARSET = ROOT / "main/font/charset.txt"
OUT = ROOT / "main/assets/builtin.ttf"
SCAN_DIRS = [
    ROOT / "main/ui",
    ROOT / "main/app",
    ROOT / "main/apps",
    ROOT / "main/factory",
    ROOT / "main/assets",
    ROOT / "main/app_main.c",
    ROOT / "main/display.c",
    ROOT / "main/sleep.c",
    ROOT / "main/settings.c",
    ROOT / "main/ota_update.c",
    ROOT / "main/ota_online.c",
    ROOT / "components/sy7636a",
    ROOT / "components/sc7a20h",
    ROOT / "components/read_pico",
    ROOT / "components/read_pico_pmu",
]
TEXT_SUFFIXES = {".md", ".txt"}
# 63 批：扩到 GB2312 一级后子集约 915 KB，旧的 700 KB 上限会误报。app 分区仍余
# 约 770 KB，这条上限是「防手滑全量」的哨兵，不是体积目标。
# Batch 63: GB2312 level 1 lands near 915 KB, so the old 700 KB cap would false-fail.
# About 770 KB of app-partition headroom remains; this cap guards against a full-face
# slip, it is not a size target.
MAX_BYTES = 1100 * 1024
BUILTIN_WEIGHT = 500
STRING_RE = re.compile(r'"(?:\\.|[^"\\])*"')


def gb2312_level1() -> str:
    """GB2312 一级汉字（0xB0A1–0xD7FE，3,755 字）。日常中文的自由文本基本落在这里。
    GB2312 level 1 (0xB0A1-0xD7FE, 3,755 chars) - where free-form everyday Chinese lands."""
    chars: list[str] = []
    for hi in range(0xB0, 0xD8):
        for lo in range(0xA1, 0xFF):
            try:
                chars.append(bytes((hi, lo)).decode("gb2312"))
            except UnicodeDecodeError:
                continue
    return "".join(chars)


def ascii_printable() -> str:
    return "".join(chr(i) for i in range(0x20, 0x7F))


# 63b：APK 的 AI prompt 模板强制模型输出【】标题、〔…〕→ 等结构符号，这些码点落在
# CJK 符号区，不在 GB2312 一级汉字（0xB0A1–0xD7FE）里，63 扩字集时漏掉了，DejaVuSans
# 主字体下回退到 builtin 就成了 tofu 方块。白名单一次补齐模板符号 + 常见 AI 装饰符。
# 只收「确认无字形会显示成方块且有实际用途」的码点；CJK 汉字与已是 ASCII 的不列。
# Batch 63b: the APK prompt forces structural marks (【】, 〔…〕→ …) that live in the CJK
# symbols block, outside GB2312 level-1 Han, so batch 63's charset expansion missed them.
# They became tofu under DejaVuSans. Whitelist the template marks plus common AI ornaments.
SYMBOL_WHITELIST = "".join(chr(cp) for cp in (
    0x3010, 0x3011,  # 【】 方头括号：APK 全部节标题
    0x3014, 0x3015,  # 〔〕 方头括号：脉络节引用
    0x2190, 0x2192, 0x2193,  # ← → ↓ 方向箭头：脉络节、结构提示
    0x2022, 0x25CF,  # • ● 实心圆点：列表项
    0x25A0, 0x25A1,  # ■ □ 实心/空心方：列表项、勾选框
    0x2605, 0x2606,  # ★ ☆ 星：评级/强调
    0x2713,          # ✓ 勾：对勾列表（源字体无 ✗ 字形，不列）
    0x00D7, 0x00F7,  # × ÷ 乘除号
    0x00B1,          # ± 正负号
    0x2191,          # ↑ 上箭头（ Zagreb / 常见 AI 输出）
))


def symbol_whitelist() -> str:
    return SYMBOL_WHITELIST


def load_preset(path: Path) -> str:
    chars: list[str] = []
    if not path.is_file():
        return ""
    for line in path.read_text(encoding="utf-8").splitlines():
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        chars.append(s)
    return "".join(chars)


def unescape(literal: str) -> str:
    body = literal[1:-1]
    return (
        body.replace("\\\\", "\0")
        .replace("\\n", "\n")
        .replace("\\t", "\t")
        .replace("\\\"", '"')
        .replace("\0", "\\")
    )


def scan_sources() -> str:
    texts: list[str] = []
    files: list[Path] = []
    for item in SCAN_DIRS:
        if item.is_file():
            files.append(item)
        elif item.is_dir():
            files.extend(item.rglob("*.c"))
            files.extend(item.rglob("*.h"))
            files.extend(item.rglob("*.md"))
            files.extend(item.rglob("*.txt"))
    for path in files:
        data = path.read_text(encoding="utf-8", errors="ignore")
        if path.suffix in TEXT_SUFFIXES:
            texts.append(data)
            continue
        for match in STRING_RE.finditer(data):
            texts.append(unescape(match.group(0)))
    return "".join(texts)


def unique_text(*parts: str) -> str:
    seen: set[str] = set()
    out: list[str] = []
    for part in parts:
        for ch in part:
            if ch in seen or ch in "\n\r\t":
                continue
            seen.add(ch)
            out.append(ch)
    return "".join(sorted(out, key=lambda c: ord(c)))


def subset_variable(src: Path, text: str, dest: Path) -> int:
    from fontTools.subset import Subsetter, Options
    from fontTools.ttLib import TTFont

    font = TTFont(src)
    options = Options()
    options.layout_features = ["*"]
    options.notdef_outline = True
    options.recommended_glyphs = True
    options.name_IDs = ["*"]
    options.name_legacy = True
    options.glyph_names = False
    options.ignore_missing_glyphs = True
    subsetter = Subsetter(options=options)
    subsetter.populate(text=text)
    subsetter.subset(font)
    dest.parent.mkdir(parents=True, exist_ok=True)
    font.save(dest)
    font.close()
    return dest.stat().st_size


def subset_medium(src: Path, text: str, dest: Path, weight: int = BUILTIN_WEIGHT,
                  ttc_index: int = 0) -> int:
    from fontTools.subset import Subsetter, Options
    from fontTools.ttLib import TTFont
    from fontTools.varLib.instancer import instantiateVariableFont

    # .ttc 里 SC 面不一定在 0 号（Noto Sans CJK 的 0 号是 JP，2 号才是 SC）。
    # 选错面会拿到日式字形：笔形不同，肉眼可辨。-1 表示单文件字体。
    # The SC face of a .ttc is not always index 0 (Noto Sans CJK: 0 is JP, 2 is SC).
    # Picking the wrong face yields Japanese glyph shapes. -1 means a single-face file.
    if ttc_index >= 0 and src.suffix.lower() == ".ttc":
        vf = TTFont(src, fontNumber=ttc_index)
    else:
        vf = TTFont(src)
    if "fvar" in vf:
        inst = instantiateVariableFont(vf, {"wght": weight}, inplace=False)
        vf.close()
        vf = inst
    actual = vf["OS/2"].usWeightClass
    if actual != weight:
        # 静态字体只能提供它自带的字重。如实降级并打出来，不假装成功。
        # A static face can only offer its own weight; degrade openly instead of pretending.
        print(f"warning: source offers wght={actual}, requested {weight}; using {actual}",
              file=sys.stderr)
    style = {400: "Regular", 500: "Medium", 700: "Bold"}.get(actual, f"W{actual}")
    for name_id, value in (
        (1, "Noto Sans SC"),
        (2, style),
        (4, f"Noto Sans SC {style}"),
        (6, f"NotoSansSC-{style}"),
    ):
        vf["name"].setName(value, name_id, 3, 1, 0x409)
    options = Options()
    # 63 批：正文排版不需要 GPOS/GSUB（stb_truetype 只读 'kern'），保留它们会把子集
    # 从 915 KB 抬到 1.79 MB，直接超分区。GPOS 一律裁掉。
    # Batch 63: body layout needs no GPOS/GSUB (stb_truetype reads 'kern' only); keeping
    # them inflates the subset from 915 KB to 1.79 MB and blows the partition. Dropped.
    options.layout_features = ["*"]
    options.drop_tables += ["GPOS", "GSUB", "BASE", "STAT", "vhea", "vmtx", "VORG"]
    options.notdef_outline = True
    options.recommended_glyphs = True
    options.ignore_missing_glyphs = True
    options.glyph_names = False
    subsetter = Subsetter(options=options)
    subsetter.populate(text=text)
    subsetter.subset(vf)
    dest.parent.mkdir(parents=True, exist_ok=True)
    vf.save(dest)
    vf.close()
    return dest.stat().st_size


def default_src() -> Path:
    for path in (
        ROOT / "sdcard/fonts/Hei.ttf",
        ROOT / "flash/fonts/Hei.ttf",
        Path("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"),
    ):
        if path.is_file():
            return path
    return ROOT / "sdcard/fonts/Hei.ttf"


def default_ttc_index(src: Path) -> int:
    # Noto Sans CJK 的 .ttc：0 = JP，2 = SC。中文界面必须取 SC。
    # Noto Sans CJK .ttc: 0 = JP, 2 = SC. A Chinese UI must take SC.
    return 2 if src.suffix.lower() == ".ttc" else -1


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--src", type=Path, default=default_src())
    parser.add_argument("--out", type=Path, default=OUT)
    parser.add_argument("--weight", type=int, default=BUILTIN_WEIGHT)
    parser.add_argument("--ttc-index", type=int, default=None,
                        help="face index inside a .ttc; defaults to 2 (SC) for .ttc")
    parser.add_argument("--no-gb2312", action="store_true",
                        help="debug only: skip GB2312 level 1 (reproduces the 1,260-cp face)")
    args = parser.parse_args()
    if not args.src.is_file():
        print(f"missing source font: {args.src}", file=sys.stderr)
        return 1
    ttc_index = default_ttc_index(args.src) if args.ttc_index is None else args.ttc_index

    parts = [ascii_printable(), load_preset(CHARSET), scan_sources(), symbol_whitelist()]
    if not args.no_gb2312:
        parts.append(gb2312_level1())
    text = unique_text(*parts)
    cjk = sum(1 for ch in text if "\u4e00" <= ch <= "\u9fff")
    symbols = sum(1 for ch in text if ch in SYMBOL_WHITELIST)
    print(f"charset {len(text)} chars ({cjk} CJK, {symbols} template symbols)")

    size = subset_medium(args.src, text, args.out, weight=args.weight, ttc_index=ttc_index)
    mode = f"wght={args.weight} ttc={ttc_index}"
    print(f"wrote {args.out} ({size} bytes, {mode})")
    if size > MAX_BYTES:
        print("subset still too large", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
