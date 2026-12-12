#!/usr/bin/env python3
"""51 批 · 离线子集工具。

按一本书的字符集生成子集 TTF，并给出四件事：
  1. 覆盖校验：书里每个码位是否都在子集 cmap 里，缺的逐个列出；
  2. 实测账：glyf / loca / hmtx / cmap 与总文件字节；
  3. 固定命名：subset-<字体stem>-<书哈希8>.ttf，供固件按书匹配；
  4. JSON 摘要：给判据脚本与施工回执直接引用。

用法：
  python3 tools/subset_font.py --font FONT.ttf --book BOOK.txt --out-dir DIR
  python3 tools/subset_font.py --font FONT.ttf --book BOOK.txt --out-dir DIR --json
"""
import argparse
import json
import os
import subprocess
import sys

from fontTools.ttLib import TTFont

# 参与子集裁剪的表；其余表（name/post/OS2/head/hhea/maxp）按 pyftsubset 默认保留。
SUBSET_TABLES = ("glyf", "loca", "cmap", "hmtx", "vmtx", "kern", "GDEF", "GPOS", "GSUB")


def read_book_cps(path):
    """取书中所有**需要字形**的码位。

    换行、制表、零宽等控制字符本来就没有字形，不能算「覆盖缺失」；
    空格（Zs）保留，它在 cmap 里通常是 U+0020。
    Control characters have no glyphs by definition and must not count as
    coverage gaps; spaces stay because U+0020 is a real cmap entry.
    """
    import unicodedata

    raw = open(path, "rb").read()
    text = raw.decode("utf-8", errors="replace")
    cps = sorted({
        ord(ch) for ch in text
        if unicodedata.category(ch) not in ("Cc", "Cf", "Cs", "Zl", "Zp")
    })
    return text, cps


def font_cmap(path):
    f = TTFont(path, lazy=True)
    cmap = set()
    for table in f["cmap"].tables:
        cmap |= set(table.cmap.keys())
    f.close()
    return cmap


def table_sizes(path):
    f = TTFont(path, lazy=True)
    reader = f.reader
    out = {}
    for tag in f.keys():
        if tag == "GlyphOrder":
            continue
        try:
            out[tag] = reader.tables[tag].length
        except Exception:
            pass
    total = os.path.getsize(path)
    f.close()
    return out, total


def book_hash(path):
    """与固件 apply_book_font_tag 同算法：FNV-1a(书名 stem) 低 32 位。

    The firmware derives the same tag from the book stem, so a subset dropped next
    to the font is picked up without any index file.
    """
    stem = os.path.splitext(os.path.basename(path))[0]
    h = 2166136261
    for b in stem.encode("utf-8"):
        h ^= b
        h = (h * 16777619) & 0xFFFFFFFF
    return f"{h:08x}"


def sanitize_stem(stem):
    keep = []
    for ch in stem:
        if ch.isalnum() or ch in "-_.":
            keep.append(ch)
        else:
            keep.append("-")
    return "".join(keep).strip("-") or "font"


def restore_bounds(src_path, dst_path):
    """把原字体记录的字形边界逐字拷回子集。

    fontTools 保存时默认重算 bbox，实测会把「万」的 yMin 从 10 改成 11——
    轮廓没动，但 FreeType 按 bbox 定位，渲染就整体差一像素。设备上用的
    是原字体，所以子集必须保留原值，否则像素线永远过不了。
    Recalculation shifts a recorded yMin by one unit; the outline is untouched but
    FreeType positions by bbox, so the subset must carry the original numbers.
    """
    src = TTFont(src_path)
    dst = TTFont(dst_path)
    sg, dg = src["glyf"], dst["glyf"]
    src_names = set(src.getGlyphOrder())
    moved = 0
    for name in dst.getGlyphOrder():
        if name not in src_names:
            continue
        s, d = sg[name], dg[name]
        try:
            s.expand(sg)
            d.expand(dg)
        except Exception:
            continue
        if getattr(s, "numberOfContours", 0) <= 0 or not hasattr(s, "xMin"):
            continue
        d.xMin, d.yMin, d.xMax, d.yMax = s.xMin, s.yMin, s.xMax, s.yMax
        moved += 1
    dst.recalcBBoxes = False
    dst.save(dst_path, reorderTables=False)
    src.close()
    dst.close()
    return moved


def run_subset(font, book, out, text):
    text_path = out + ".chars.txt"
    with open(text_path, "w", encoding="utf-8") as fh:
        fh.write(text)
    cmd = [
        sys.executable, "-m", "fontTools.subset", font,
        "--text-file=" + text_path,
        "--output-file=" + out,
        "--layout-features=*",
        "--glyph-names",
        "--symbol-cmap",
        "--legacy-cmap",
        "--notdef-glyph",
        "--notdef-outline",
        "--recommended-glyphs",
        "--name-IDs=*",
        "--name-legacy",
        "--name-languages=*",
    ]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    os.unlink(text_path)
    if proc.returncode != 0:
        raise SystemExit("pyftsubset failed:\n" + proc.stdout + proc.stderr)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--font", required=True)
    ap.add_argument("--book", required=True)
    ap.add_argument("--out-dir", required=True)
    ap.add_argument("--tag", default="", help="书哈希；缺省按书内容 sha256 前 8 位")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    text, cps = read_book_cps(args.book)
    src_cmap = font_cmap(args.font)
    missing_src = [cp for cp in cps if cp not in src_cmap]

    tag = args.tag or book_hash(args.book)
    stem = sanitize_stem(os.path.splitext(os.path.basename(args.font))[0])
    os.makedirs(args.out_dir, exist_ok=True)
    out = os.path.join(args.out_dir, f"subset-{stem}-{tag}.ttf")

    run_subset(args.font, args.book, out, text)
    restore_bounds(args.font, out)

    dst_cmap = font_cmap(out)
    missing_dst = [cp for cp in cps if cp not in dst_cmap]

    src_tables, src_total = table_sizes(args.font)
    dst_tables, dst_total = table_sizes(out)

    def kb(n):
        return round(n / 1024.0, 1)

    report = {
        "font": os.path.abspath(args.font),
        "book": os.path.abspath(args.book),
        "tag": tag,
        "out": os.path.abspath(out),
        "book_chars": len(text),
        "book_unique_cps": len(cps),
        "source_missing_cps": [f"U+{cp:04X}" for cp in missing_src],
        "subset_missing_cps": [f"U+{cp:04X}" for cp in missing_dst],
        "coverage_pct": round(100.0 * (len(cps) - len(missing_dst)) / max(1, len(cps)), 3),
        "src_total_bytes": src_total,
        "subset_total_bytes": dst_total,
        "src_tables_kb": {k: kb(v) for k, v in sorted(src_tables.items())},
        "subset_tables_kb": {k: kb(v) for k, v in sorted(dst_tables.items())},
        "ratio": round(dst_total / max(1, src_total), 4),
    }

    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
    else:
        print(f"font        {report['font']}")
        print(f"book        {report['book']}  ({report['book_chars']} 字符 / {report['book_unique_cps']} 唯一码位)")
        print(f"subset      {report['out']}")
        print(f"coverage    {report['coverage_pct']}%  缺失 {len(missing_dst)}")
        if missing_dst:
            print("missing     " + " ".join(report["subset_missing_cps"][:40]))
        print(f"size        {src_total:,} B -> {dst_total:,} B  ({report['ratio']*100:.1f}%)")
        for tag_name in ("glyf", "loca", "cmap", "hmtx", "GPOS", "GSUB"):
            if tag_name in dst_tables:
                print(f"  {tag_name:<6} {dst_tables[tag_name]:>10,} B   (原 {src_tables.get(tag_name, 0):,} B)")

    if missing_dst:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
