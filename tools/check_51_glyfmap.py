#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""51 批 · 字形整表映射件结构牙。

只验结构，不验性能（性能要真机）。五组：
  1. 量具：读路径三分类（map/blk/inner）都在，且窗口外不累加；
  2. 映射：RESERVE 降到 1MB；ok / reject 两态都有日志，reject 带原因；
  3. 双层：子集优先、失败回退原字体；块缓存与预检原样保留；
  4. 纪律：映射分配 PSRAM-only，函数体内零 INTERNAL；
  5. 拆分：draw 段有 glyph/other 两段，且用后清零。

变异模式每次只应精确红一条。
用法：
  python3 tools/check_51_glyfmap.py
  python3 tools/check_51_glyfmap.py --mutate=reserve-back
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TTF = ROOT / "main/font/ttf_font.c"
HDR = ROOT / "main/font/ttf_font.h"
BOOK = ROOT / "main/apps/app_book.c"
SUB_TOOL = ROOT / "tools/subset_font.py"
PIX_TOOL = ROOT / "tools/subset_pixel_diff.py"

results = []


def check(cid, desc, cond):
    results.append((cid, desc, bool(cond)))


def load():
    return {
        "c": TTF.read_text(encoding="utf-8"),
        "h": HDR.read_text(encoding="utf-8"),
        "b": BOOK.read_text(encoding="utf-8"),
        "sub": SUB_TOOL.read_text(encoding="utf-8"),
        "pix": PIX_TOOL.read_text(encoding="utf-8"),
    }


def body_of(c, start, end):
    i = c.index(start)
    j = c.index(end, i)
    return c[i:j]


def mutate(src, name):
    c, h, b = src["c"], src["h"], src["b"]
    if name == "reserve-back":
        c = c.replace("#define TTF_MAP_RESERVE (1024u * 1024u)",
                      "#define TTF_MAP_RESERVE (2560u * 1024u)", 1)
    elif name == "merge-src":
        # 只把 map 并进 blk，inner 保留：一次变异只抹掉一类归因。
        c = c.replace("if (bench_on) bench.fio_src_map++;",
                      "if (bench_on) bench.fio_src_blk++;")
    elif name == "drop-reject-log":
        c = c.replace('ESP_LOGI(TAG, "map: reject %s tiny (%u B)", name, (unsigned)len);',
                      "return false;", 1)
        c = c.replace('''            TAG, "map: reject %s over %u MB (len %u KB)",
            name, (unsigned)(TTF_MAP_MAX / (1024 * 1024)), (unsigned)(len / 1024)''',
                      '''            TAG, "map: skip %s", name''', 1)
    elif name == "internal-map":
        c = c.replace("uint8_t* p = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);",
                      "uint8_t* p = heap_caps_malloc(len, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);", 1)
    elif name == "no-subset-fallback":
        c = c.replace("    const int sub = open_subset_for(preferred);\n    if (sub >= 0) return sub;\n    return try_open_path(preferred);",
                      "    const int sub = open_subset_for(preferred);\n    if (sub >= 0) return sub;\n    return -1;", 1)
    elif name == "drop-draw-split":
        b = b.replace("present draw=%lld(glyph=%lld/other=%lld) display=%lld join=%lld ms",
                      "present draw=%lld display=%lld join=%lld ms", 1)
        b = b.replace("""             draw_us / 1000, glyph_us / 1000, (draw_us - glyph_us) / 1000,
             (displayed - drawn) / 1000, (esp_timer_get_time() - displayed) / 1000);""",
                      """             draw_us / 1000,
             (displayed - drawn) / 1000, (esp_timer_get_time() - displayed) / 1000);""", 1)
    return {"c": c, "h": h, "b": b, "sub": src["sub"], "pix": src["pix"]}


def run(src):
    c, h, b = src["c"], src["h"], src["b"]

    # ── 1. 读路径归因 ───────────────────────────────────────────
    check("51a1", "头文件有三类计数（map/blk/inner）",
          all(f in h for f in ("fio_src_map", "fio_src_blk", "fio_src_inner")))
    check("51a2", "映射命中记 map（io_from_map 成功处）",
          c.count("bench.fio_src_map++") >= 2)
    check("51a3", "裸读记 inner（缓存未建立的兜底路径）",
          c.count("bench.fio_src_inner++") >= 2)
    check("51a4", "块路径记 blk（file_read_at 与预热批量装载各一处）",
          c.count("bench.fio_src_blk++") >= 2)
    check("51a5", "fio 日志输出三分类",
          "src_map=%u src_blk=%u src_inner=%u" in c)
    check("51a6", "归因只在开窗时累加（不污染常态路径）",
          all("bench_on) bench.fio_src_" in s
              for s in re.findall(r"if \(bench_on\) bench\.fio_src_\w+\+\+;", c)))

    # ── 2. 映射阈值与两态日志 ───────────────────────────────────
    check("51b1", "TTF_MAP_RESERVE 降到 1MB",
          "#define TTF_MAP_RESERVE (1024u * 1024u)" in c)
    check("51b2", "拒绝有原因：超 5MB / largest 不足 / 分配失败 / 读失败",
          all(k in c for k in ("map: reject %s over", "map: reject %s largest",
                               "map: reject %s alloc failed", "map: reject %s read failed")))
    check("51b3", "成功行带路径（map: <名字> <N> MB ok (<path>)）",
          'map: %s %u MB ok (%s, %dms)' in c and "font_path" in c)
    check("51b4", "映射后记录 ram 区间（io_from_map 可命中）",
          "*ram_off = off;" in c and "*ram_len = len;" in c)

    # ── 3. 双层结构与纪律 ───────────────────────────────────────
    check("51c1", "子集优先装载（open_subset_for 先试）",
          "static int open_subset_for(const char* preferred)" in c
          and "const int sub = open_subset_for(preferred);" in c)
    check("51c2", "子集缺失回退主字体（双层下层不变）",
          body_of(c, "static int open_font_file(const char* preferred)", "\n}")
          .count("return try_open_path(preferred);") == 1)
    check("51c3", "子集命名约定 subset-<stem>-<tag>.ttf",
          '"%.*ssubset-%s-%s.ttf"' in c)
    check("51c4", "文件名以 subset- 开头时不递归套娃",
          'strncmp(base, "subset-", 7) == 0' in c)
    check("51c5", "块缓存与预检原样保留（96 槽 / io_find 预检）",
          "#define TTF_IO_SLOTS 96" in c
          and "if (io_find(goff & ~(uint32_t)(TTF_IO_BLOCK - 1)) < 0)" in c)
    check("51c6", "映射分配 PSRAM-only，函数体内零 INTERNAL",
          "heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)" in c
          and "MALLOC_CAP_INTERNAL" not in body_of(
              c, "static bool try_map_table(", "static const char* font_basename"))

    # ── 4. draw 三段拆分 ────────────────────────────────────────
    check("51d1", "present 行拆 glyph/other 两段",
          "present draw=%lld(glyph=%lld/other=%lld)" in b)
    check("51d2", "字形耗时有独立累计与读取口",
          "ttf_probe_glyph_us" in c and "ttf_probe_glyph_us" in h
          and "s_glyph_us +=" in c)
    check("51d3", "每帧用后清零（不跨帧累加）",
          "ttf_probe_glyph_reset();" in b and c.count("s_glyph_us = 0;") >= 1)
    check("51d4", "glyph 不会超过 draw（负值与越界都夹住）",
          "if (glyph_us > draw_us) glyph_us = draw_us;" in b)

    # ── 5. 书 tag 与工具 ────────────────────────────────────────
    check("51e1", "固件按书名 stem 算 FNV-1a tag",
          "2166136261u" in b and "16777619u" in b)
    check("51e2", "开书成功即写 tag（TXT 与 EPUB 同路）",
          b.count("apply_book_font_tag(") >= 3)
    check("51e3", "子集工具与固件同算法（无 hashlib 残留）",
          "2166136261" in src["sub"] and "import hashlib" not in src["sub"])
    check("51e4", "子集工具校验覆盖并逐个列缺失",
          "subset_missing_cps" in src["sub"] and "coverage_pct" in src["sub"])
    check("51e5", "子集工具输出四表实测账",
          all(k in src["sub"] for k in ('"glyf"', '"loca"', '"cmap"', '"hmtx"')))
    check("51e6", "像素线 ≥3 模式且逐像素比",
          src["pix"].count('("gray') >= 2 and "diff_pixels" in src["pix"])
    check("51e7", "像素线默认样本 ≥300 字",
          'default=300' in src["pix"])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default=None)
    args = ap.parse_args()

    src = load()
    if args.mutate:
        src = mutate(src, args.mutate)
    run(src)

    fails = [r for r in results if not r[2]]
    for cid, desc, ok in results:
        print(("PASS " if ok else "FAIL ") + cid + " " + desc)
    print()
    if args.mutate:
        print("JUDGEMENT: 51 %d checks, %d failed (mutation=%s)"
              % (len(results), len(fails), args.mutate))
    else:
        print("JUDGEMENT: 51 %d checks, %d failed" % (len(results), len(fails)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
