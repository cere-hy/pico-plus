#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""57 批 · probe（首屏贴图三点 / get_glyph 盲区 / 身份码）的结构牙。

只验结构与可复现的静态行为；三问的数值要真机日志。四组：
  A 贴图三点：mix 在 blit_glyph 内、row 在三个绘制循环与行内收尾、clear 单列；
    三点都直接计时，gap 只报不兜底；UART 在锁外。
  B 取用盲区：纯命中帧也出自己的次数与耗时，不再借邻帧；首屏随 blit 窗口覆盖。
  C 纪律：版本串 26.12.15-probe57、身份码 135（131–134 已用）、56 的检查线放宽。
  D 边界：本批只加观测，不改 bionic/prep/翻页；日志仍只有一个出口。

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
LAYOUT = ROOT / "main/book/book_layout.c"
CMAKE = ROOT / "CMakeLists.txt"
C55 = ROOT / "tools/check_55_probe.py"
C56 = ROOT / "tools/check_56_probe.py"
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
        "layout": LAYOUT.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
        "c55": C55.read_text(encoding="utf-8"),
        "c56": C56.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, fontc, fonth, layout, cmake, c55, c56, loop = (
        d["book"], d["fontc"], d["fonth"], d["layout"], d["cmake"], d["c55"], d["c56"], d["loop"])
    dr = body(book, "static void draw_reader(uint8_t *fb,size_t page,int64_t text_us)",
              "// 预渲染目标解析")
    fp = body(book, "static void frame_phases_log(void) {", "// 56 批：五段打点从")
    paint = body(book, "static app_redraw_t paint_reading", "/* ---- 文件与进度")
    blitfn = body(fontc, "static void blit_glyph(", "/* 喂一个码点")
    px = body(fontc, "int ttf_draw_text_px(\n", "int ttf_draw_text_px_spaced(")
    spaced = body(fontc, "int ttf_draw_text_px_spaced(", "// 竖排里要转 90° 的字符")
    fitted = body(fontc, "int ttf_draw_text_px_fitted(", "void ttf_draw_text_px_bw(")

    # ---- A 贴图三点 ----
    check("57A1", "blit 三行 + 覆盖行齐全（mix/row/clear/cover+calls）",
          all(s in fp for s in ('"blit: mix dt=%lldus"', '"blit: row dt=%lldus"',
                                '"blit: clear dt=%lldus"',
                                '"blit: cover glyph=%lldus blit=%lldus gap=%lldus calls=%u"')))
    check("57A2", "mix 直接计时在 blit_glyph 内，普通与加粗两条出口各结一次",
          "const int64_t m0 = s_blit_probe ? esp_timer_get_time() : 0;" in blitfn and
          blitfn.count("s_blit_mix_us += esp_timer_get_time() - m0;") == 2)
    check("57A3", "row 覆盖三个绘制循环与行内收尾，取字/混合不重复计",
          all(("BLIT_ROW_ADD();" in b and "BLIT_ROW_SKIP();" in b) for b in (px, spaced, fitted)) and
          "s_ph_row_us += (ph_row0 - ph_i0) + (ph_i1 - ph_row1);" in layout)
    check("57A4", "窗口顺序：reset → 正文绘制 → read → 外框",
          "ttf_blit_probe_reset();" in dr and "ttf_blit_probe_read(&blit);" in dr and
          dr.find("ttf_blit_probe_reset();") < dr.find("book_layout_draw_page_from(") and
          dr.find("ttf_blit_probe_read(&blit);") > dr.find("book_layout_draw_page_from(") and
          dr.find("ttf_blit_probe_read(&blit);") < dr.find("draw_reader_outer("))
    check("57A5", "blit = ink − glyph；gap = blit − (mix+row)，只报不兜",
          "s_frame_ph.blit_us = ph_i - blit.glyph_us;" in dr and
          "s_frame_ph.gap_us = s_frame_ph.blit_us - (s_frame_ph.mix_us + s_frame_ph.row_us);" in dr and
          "s_frame_ph.row_us = blit.row_us + book_layout_phase_blit_row_us()" in dr)
    check("57A6", "clear 在 ink 窗口之外单列（清屏早于 phase_reset）",
          "const int64_t cl0 = esp_timer_get_time();" in dr and
          "ui_clear_page(fb);" in dr and
          "const int64_t cl_us = esp_timer_get_time() - cl0;" in dr and
          dr.find("const int64_t cl0") < dr.find("book_layout_phase_reset();"))
    check("57A7", "UART 全在锁外：draw_reader 不出现 blit: 字符串，两处出口都先 unlock",
          '"blit:' not in dr and
          "unlock_draw();\n        frame_phases_log();" in book and
          paint.find("unlock_draw();") < paint.find("frame_phases_log();"))

    # ---- B 取用盲区 ----
    check("57B1", "纯命中账落在 bench 上：次数与耗时都累计",
          "uint32_t hit_calls;" in fonth and "int64_t hit_us;" in fonth and
          "bench.hit_calls++;" in fontc and "bench.hit_us += dt;" in fontc)
    check("57B2", "dump 的纯命中分支不再静默，打本帧实测值",
          "if (bench.hit_calls > 0)" in fontc and
          '"glyph hit=%u hit_us=%lldus avg=%lldus (%s)"' in fontc)
    check("57B3", "首屏由 blit 窗口自证：`glyph hit=… (probe)` 走 ttf_font 的 TAG",
          "void ttf_blit_hit_log(uint32_t hit_calls, int64_t hit_us)" in fontc and
          '"glyph hit=%u hit_us=%lldus avg=%lldus (probe)"' in fontc)
    check("57B4", "取用账只算绘制循环（depth 门控），且由 draw_reader 读本帧值",
          "s_blit_probe && s_text_draw_depth > 0" in fontc and
          fontc.count("++s_text_draw_depth;") == 3 and
          fontc.count("--s_text_draw_depth;") == 3 and
          "ttf_blit_stats_t blit;" in dr and "ttf_blit_probe_read(&blit);" in dr)
    check("57B5", "blit 结构含 glyph/hit 两套次数与耗时，reset 一次清干净",
          all(s in fonth for s in ("int64_t mix_us;", "int64_t row_us;", "int64_t glyph_us;",
                                    "int64_t hit_us;", "uint32_t glyph_calls;",
                                    "uint32_t hit_calls;")) and
          "s_blit_mix_us = s_blit_row_us = s_blit_glyph_us = s_blit_hit_us = 0;" in fontc)

    # ---- C 纪律 ----
    check("57C1", "版本串仍在 probe 线上（57 及之后各批不锁死批号）",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.\d+\.\d+-probe(5[7-9]|[6-9]\d)[a-z]?"\)', cmake) is not None)
    m = re.search(r'pico26\.(\d+)\.(\d+)-probe(5[7-9]|[6-9]\d)[a-z]?', cmake)
    ident = (int(m.group(1)) * 10 + int(m.group(2))) if m else 135
    check("57C2", "身份码 = minor*10+patch，且不撞 131–134（57 起为 135）",
          ident >= 135 and ident not in (131, 132, 133, 134) and
          "minor * 10 + patch" in loop)
    check("57C3", "CMake 只有一条字面版本，没有残留旧批号",
          len(re.findall(r'set\(PROJECT_VER "0\.3\.9-', cmake)) == 1 and
          len(re.findall(r'probe\d+', cmake)) == 1)
    check("57C4", "55/56 的版本线判据已放宽到本批（不锁死批号）",
          "probe(5[5-9]|[6-9]\\d)" in c55 and "probe(5[5-9]|[6-9]\\d)" in c56)

    # ---- D 边界 ----
    check("57D1", "draw_reader 仍无提前 return（每个入口都结账）",
          "return;" not in dr)
    check("57D2", "bionic/prep 原路径不动：prep 窗口与 seg 行仍在",
          "ttf_probe_begin(TTF_PROBE_PHASE_PREP);" in book and
          '"bionic=on cov=50%% seg=%d"' in layout)
    check("57D3", "日志只有一个出口：blit 行只在 frame_phases_log，调用点恰好两处",
          '"blit: mix' not in paint and book.count("frame_phases_log();") == 2)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "blit-log-missing": ("book",
                                 '    ESP_LOGI(TAG, "blit: row dt=%lldus", (long long)s_frame_ph.row_us);\n',
                                 ""),
            "mix-untimed": ("fontc",
                            "        if (s_blit_probe) s_blit_mix_us += esp_timer_get_time() - m0;",
                            ""),
            "row-untimed": ("layout",
                            "            s_ph_row_us += (ph_row0 - ph_i0) + (ph_i1 - ph_row1);\n",
                            ""),
            "no-reset": ("book", "    ttf_blit_probe_reset();\n", ""),
            "gap-const": ("book",
                          "s_frame_ph.gap_us = s_frame_ph.blit_us - (s_frame_ph.mix_us + s_frame_ph.row_us);",
                          "s_frame_ph.gap_us = 0;"),
            "clear-zero": ("book",
                           "const int64_t cl_us = esp_timer_get_time() - cl0;",
                           "const int64_t cl_us = 0;"),
            "uart-in-lock": ("book", "    ttf_blit_probe_reset();",
                             "    ttf_blit_probe_reset();\n"
                             '    ESP_LOGI(TAG, "blit: mix dt=0us");'),
            "hit-no-count": ("fontc", "            bench.hit_calls++;\n", ""),
            "no-depth-gate": ("fontc", "s_blit_probe && s_text_draw_depth > 0", "s_blit_probe"),
            "ver-stale": ("cmake", "0.3.9-pico26.12.15-probe57", "0.3.9-pico26.12.15-probe56"),
            "id-collide": ("cmake", "0.3.9-pico26.12.15-probe57", "0.3.9-pico26.12.14-probe57"),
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
    print("\nJUDGEMENT: 57 %d checks, %d failed%s" %
          (len(results), len(bad), (" (mutate=%s)" % args.mutate) if args.mutate else ""))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
