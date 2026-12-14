#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""58b 批 · probe（修账再采：打点三修 + warm 明细 + 顺序读分母）的结构牙。

58 的三个自伤点，逐条钉住：
  1. warm 后没补 TICK，循环首次 ADD 把整个 warm 又收进 row → warm 双计、gap −205 ms。
  2. 对外 row 再加一份 warm，与 (1) 叠加；修法是把 57 的闭合式平移，不是去掉 warm。
  3. s_glyph_us 只在 probe_open 清零，blit 窗口读它读到上帧残留，gd 恒 0。
本批另加 warm 三列（blocks/bytes/calls）与 512 KB 顺序读分母（整页 warm 的唯一开关）。

变异模式每次只应精确红一条。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOK = ROOT / "main/apps/app_book.c"
FONT_C = ROOT / "main/font/ttf_font.c"
FONT_H = ROOT / "main/font/ttf_font.h"
CMAKE = ROOT / "CMakeLists.txt"
C58 = ROOT / "tools/check_58_probe.py"
LOOP = ROOT / "main/app/app_loop.c"

results = []


def check(cid, desc, cond):
    results.append((cid, desc, bool(cond)))


def body(text, start, end):
    i = text.find(start)
    if i < 0:
        return ""
    j = text.find(end, i + len(start))
    return text[i:j if j >= 0 else len(text)]


def load():
    return {
        "book": BOOK.read_text(encoding="utf-8"),
        "fontc": FONT_C.read_text(encoding="utf-8"),
        "fonth": FONT_H.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
        "c58": C58.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, fontc, fonth, cmake, c58, loop = (
        d["book"], d["fontc"], d["fonth"], d["cmake"], d["c58"], d["loop"])
    dr = body(book, "static void draw_reader(uint8_t *fb,size_t page,int64_t text_us)",
              "// 预渲染目标解析")
    fp = body(book, "static void frame_phases_log(void) {", "// 56 批：五段打点从")
    reset = body(fontc, "void ttf_blit_probe_reset(void) {", "void ttf_blit_probe_read(")
    px = body(fontc, "int ttf_draw_text_px(\n", "int ttf_draw_text_px_spaced(")
    spaced = body(fontc, "int ttf_draw_text_px_spaced(", "// 竖排里要转 90° 的字符")
    fitted = body(fontc, "int ttf_draw_text_px_fitted(", "void ttf_draw_text_px_bw(")
    block = body(fontc, "static bool io_load_block(uint32_t base)", "static bool file_read_at(")
    run = body(fontc, "static bool io_load_run(uint32_t base, int blocks)", "static void io_flush_touches(")
    seq = body(fontc, "void ttf_io_bench_seq(void) {", "static bool try_map_table_ex(")

    # ---- A 修账（58 的三个自伤点）----
    check("58bA1", "修 1：三个绘制函数 warm 之后补 TICK（warm < SKIP < 循环深度）",
          all(("BLIT_ROW_SKIP();" in b and
               b.find("warm_runs(pixel_height, text);") < b.find("BLIT_ROW_SKIP();") <
               b.find("++s_text_draw_depth;")) for b in (px, spaced, fitted)))
    check("58bA2", "warm 计时仍在 BLIT_ROW_ADD 之后（58 的顺序不破）",
          all(b.find("BLIT_ROW_ADD();") < b.find("warm_runs(pixel_height, text);")
              for b in (px, spaced, fitted)))
    row_line = [l for l in dr.splitlines() if "s_frame_ph.row_us = " in l]
    check("58bA3", "修 2：对外 row 只含一次 warm；gap 由 row 反算（平移，不翻正）",
          len(row_line) == 1 and row_line[0].count("blit.warm_us") == 1 and
          "book_layout_phase_blit_row_us()" in row_line[0] and
          "s_frame_ph.gap_us = s_frame_ph.blit_us - (s_frame_ph.mix_us + s_frame_ph.row_us);" in dr)
    check("58bA4", "row_other = row − warm，且钳零（本体口径）",
          "s_frame_ph.row_other_us = s_frame_ph.row_us - blit.warm_us;" in dr and
          "if (s_frame_ph.row_other_us < 0) s_frame_ph.row_other_us = 0;" in dr)
    check("58bA5", "blit 口径不动：blit = 落墨 − glyph",
          "s_frame_ph.blit_us = ph_i - blit.glyph_us;" in dr)

    # ---- B 明细（warm 三列 + 顺序读分母）----
    check("58bB1", "warm 三列计数器存在并进结构体",
          "static uint32_t s_blit_warm_blocks;" in fontc and
          "static uint32_t s_blit_warm_bytes;" in fontc and
          "static uint32_t s_blit_warm_calls;" in fontc and
          "uint32_t warm_blocks;" in fonth and
          "out->warm_blocks = s_blit_warm_blocks;" in fontc)
    check("58bB2", "块读两条路径都在 s_warm_active 下累加（warm 之外的栅格读不算）",
          block.count("if (s_warm_active) {") == 1 and
          "s_blit_warm_calls++;\n                s_blit_warm_blocks++;" in block and
          run.count("if (s_warm_active) {") == 1 and
          "s_blit_warm_blocks += (uint32_t)blocks;" in run)
    check("58bB3", "blit: warm 行带 blocks/bytes/calls 三列",
          '"blit: warm dt=%lldus blocks=%u bytes=%u calls=%u"' in fp and
          "s_frame_ph.warm_blocks = blit.warm_blocks;" in dr)
    check("58bB4", "512 KB 顺序读分母：只跑一次、打 MB/s、开书时调用",
          "static bool s_seq_done;" in seq and
          "const uint32_t total = 512u * 1024u;" in seq and
          "mbps=%.2f" in seq and
          "ttf_io_bench_seq();" in book)

    # ---- C 读数（gd 复活）----
    check("58bC1", "修 3：reset 同时清 s_glyph_us，并把清零前的值留给 pre",
          "s_glyph_us = 0;" in reset and
          "s_blit_pre_glyph_us = s_glyph_us;" in reset and
          "out->pre_glyph_us = s_blit_pre_glyph_us;" in fontc)
    check("58bC2", "gd 改从 blit 结构读，与 present 的 glyph 同源对账",
          "s_frame_ph.glyph_dr_us = blit.glyph_us;" in dr and
          "ttf_probe_glyph_us();" not in dr)
    check("58bC3", "present 行打 gd + pre（对账入口没被删，且能答 measure 份额）",
          " gd=%lld pre=%lld display=" in book and
          "s_frame_ph.pre_glyph_us = blit.pre_glyph_us;" in dr)

    # ---- D 纪律 ----
    # 59：旧线放宽——58b 之后版本串前进到 probe59，旧判据只要求「晚于 58」。
    check("58bD1", "版本串是本批 probe58b 或其后继（59 起允许，不把新批判红）",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.\d+\.\d+-probe(?:58b|59|6\d)[bc]?"\)', cmake) is not None)
    m = re.search(r'pico26\.(\d+)\.(\d+)-probe(?:58b|59|6\d)', cmake)
    ident = (int(m.group(1)) * 10 + int(m.group(2))) if m else 136
    # 59：136 已被后续批次继承，判据改成「不早于 136、且不撞 131–135」。
    check("58bD2", "身份码 = minor*10+patch ≥136，不撞 131–135",
          ident >= 136 and ident not in (131, 132, 133, 134, 135) and
          "minor * 10 + patch" in loop)
    check("58bD3", "CMake 只有一条字面版本，没有残留旧批号",
          len(re.findall(r'set\(PROJECT_VER "0\.3\.9-', cmake)) == 1 and
          len(re.findall(r'probe\d+', cmake)) == 1)
    check("58bD4", "58 的版本判据已放宽（probe58b 不把旧线判红）",
          "probe(?:5[89]|6\d)[a-z]?" in c58)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "warm-no-retick": ("fontc", "    BLIT_ROW_SKIP();\n\n    const char* cursor", "    const char* cursor"),
            "row-double-warm": ("book",
                                "s_frame_ph.row_us = blit.row_us + book_layout_phase_blit_row_us() + blit.warm_us;",
                                "s_frame_ph.row_us = blit.row_us + book_layout_phase_blit_row_us() + blit.warm_us + blit.warm_us;"),
            "gap-sign-flip": ("book",
                              "s_frame_ph.row_us = blit.row_us + book_layout_phase_blit_row_us() + blit.warm_us;",
                              "s_frame_ph.row_us = blit.row_us + book_layout_phase_blit_row_us();"),
            "gd-zero": ("book", "s_frame_ph.glyph_dr_us = blit.glyph_us;",
                        "s_frame_ph.glyph_dr_us = ttf_probe_glyph_us();"),
            "warm-cols-missing": ("book",
                                  '    ESP_LOGI(TAG, "blit: warm dt=%lldus blocks=%u bytes=%u calls=%u",\n',
                                  '    ESP_LOGI(TAG, "blit: warm dt=%lldus",\n'),
            "seq-missing": ("book", "    ttf_io_bench_seq();\n", ""),
            "ver-stale": ("cmake", "0.3.9-pico26.12.16-probe58b", "0.3.9-pico26.12.16-probe57"),
            "id-collide": ("cmake", "0.3.9-pico26.12.16-probe58b", "0.3.9-pico26.12.15-probe58b"),
        }
        if args.mutate in m:
            k, old, new = m[args.mutate]
            if old not in d[k]:
                print("MUTATION TARGET MISSING: %s" % args.mutate)
                return 2
            d[k] = d[k].replace(old, new, 1)

    run_all(d)
    bad = [r for r in results if not r[2]]
    for cid, desc, ok in results:
        print(("%s %s %s" % ("PASS" if ok else "FAIL", cid, desc)))
    print("\nJUDGEMENT: 58b %d checks, %d failed%s" %
          (len(results), len(bad), (" (mutate=%s)" % args.mutate) if args.mutate else ""))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
