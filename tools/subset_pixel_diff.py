#!/usr/bin/env python3
"""51 批 · 子集像素质量线。

同一码位分别用原字体与子集字体渲染，逐像素比对。

为什么不带 hinting：固件用 stb_truetype，它不做 TrueType grid-fitting；
FreeType 默认开 hinting，同一条轮廓在 48 px 下会因指令执行差出 1 行墨迹
（实测「万」顶部覆盖率 252/255 vs 0）。带 hinting 比出来的差异是渲染器
差异，不是轮廓差异。`FT_LOAD_NO_HINTING` 才和固件同一条路径。

四种模式（eego 手册 §6.1 继承 + 固件实际字号）：
  gray16  16 px 灰度
  gray22  22 px 灰度
  bw22    22 px 单色（阈值 128）
  gray48  48 px 灰度（正文实际字号）

另加轮廓判据：glyf 点集 / endPts / flags / 指令逐点一致（不依赖渲染器）。

用法：
  python3 tools/subset_pixel_diff.py --font SRC.ttf --subset SUB.ttf \
      --chars-from BOOK.txt --min-chars 300 [--json]
"""
import argparse
import json
import sys

import freetype
import numpy as np

MODES = [
    ("gray16", 16, False),
    ("gray22", 22, False),
    ("bw22", 22, True),
    ("gray48", 48, False),
]

LOAD = freetype.FT_LOAD_RENDER | freetype.FT_LOAD_NO_HINTING | freetype.FT_LOAD_TARGET_NORMAL


def sample_chars(book_path, minimum):
    text = open(book_path, "r", encoding="utf-8", errors="replace").read()
    seen, got = [], set()
    for ch in text:
        if ch in got or ch in "\n\r\t":
            continue
        got.add(ch)
        seen.append(ch)
    if len(seen) < minimum:
        for hi in range(0xB0, 0xD8):
            for lo in range(0xA1, 0xFF):
                try:
                    ch = bytes([hi, lo]).decode("gb2312")
                except UnicodeDecodeError:
                    continue
                if ch in got:
                    continue
                got.add(ch)
                seen.append(ch)
                if len(seen) >= minimum:
                    break
            if len(seen) >= minimum:
                break
    return [c for c in seen if c.strip()]


def bitmap(face, ch, px):
    face.set_pixel_sizes(0, px)
    face.load_char(ch, LOAD)
    b = face.glyph.bitmap
    if b.rows == 0 or b.width == 0:
        return np.zeros((0, 0), dtype=np.uint8)
    return np.array(b.buffer, dtype=np.uint8).reshape(b.rows, b.width)


class OutlineIndex:
    """一次性加载字体，逐字取轮廓签名（避免每字重开 18 MB 文件）。"""

    def __init__(self, path):
        from fontTools.ttLib import TTFont

        self.f = TTFont(path)
        self.cmap = self.f.getBestCmap()
        self.glyf = self.f["glyf"]

    def sig(self, ch):
        gname = self.cmap.get(ord(ch))
        if gname is None or gname not in self.glyf:
            return None
        g = self.glyf[gname]
        g.expand(self.glyf)
        if getattr(g, "numberOfContours", 0) <= 0:
            return ("empty",)
        coords, ends, flags = g.getCoordinates(self.glyf)
        prog = getattr(g, "program", None)
        bc = prog.getBytecode() if prog is not None else b""
        return (len(coords), tuple(ends), tuple(coords), bytes(flags), len(bc))

    def close(self):
        self.f.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--font", required=True)
    ap.add_argument("--subset", required=True)
    ap.add_argument("--chars-from", required=True)
    ap.add_argument("--min-chars", type=int, default=300)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    chars = sample_chars(args.chars_from, args.min_chars)
    fa = freetype.Face(args.font)
    fb = freetype.Face(args.subset)

    results = {}
    failures = []
    total_px = 0
    total_diff = 0

    for name, px, mono in MODES:
        diff_px = 0
        seen_px = 0
        bad = []
        for ch in chars:
            a = bitmap(fa, ch, px)
            b = bitmap(fb, ch, px)
            if a.shape != b.shape:
                bad.append([ch, f"shape {a.shape} vs {b.shape}"])
                continue
            if mono:
                a = np.where(a > 127, 255, 0).astype(np.uint8)
                b = np.where(b > 127, 255, 0).astype(np.uint8)
            d = int((a != b).sum())
            seen_px += a.size
            diff_px += d
            if d:
                bad.append([ch, d])
        results[name] = {
            "chars": len(chars),
            "pixels": seen_px,
            "diff_pixels": diff_px,
            "bad_chars": bad[:20],
            "bad_count": len(bad),
        }
        total_px += seen_px
        total_diff += diff_px
        if diff_px or bad:
            failures.append(name)

    # 轮廓判据：不依赖渲染器
    idx_a = OutlineIndex(args.font)
    idx_b = OutlineIndex(args.subset)
    outline_bad = []
    for ch in chars:
        if idx_a.sig(ch) != idx_b.sig(ch):
            outline_bad.append(ch)
    idx_a.close()
    idx_b.close()

    report = {
        "font": args.font,
        "subset": args.subset,
        "chars": len(chars),
        "hinting": "off",
        "modes": results,
        "total_pixels": total_px,
        "total_diff_pixels": total_diff,
        "outline_mismatch": outline_bad[:20],
        "outline_mismatch_count": len(outline_bad),
        "verdict": "PASS" if (not failures and not outline_bad) else "FAIL",
        "failed_modes": failures,
    }

    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
    else:
        print(f"chars {len(chars)}  modes {len(MODES)}  hinting off")
        for name, px, mono in MODES:
            r = results[name]
            print(f"  {name:<8} diff {r['diff_pixels']:>7} / {r['pixels']:>8} px   bad {r['bad_count']}")
            for ch, d in r["bad_chars"][:5]:
                print(f"      {ch!r} {d}")
        print(f"  outline  mismatch {report['outline_mismatch_count']} / {len(chars)}")
        print(f"TOTAL {total_diff} / {total_px} px")
        print(f"JUDGEMENT: {report['verdict']}")

    return 0 if report["verdict"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
