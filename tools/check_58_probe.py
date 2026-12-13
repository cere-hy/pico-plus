#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""58 批 · probe（warm 拆桶 / 绘制期 IO 分账 / 本页预栅格观测）的结构牙。

本批只加观测，不改 warm 行为。四组：
  A warm 拆桶：warm_runs 单独计时，落在 row 之外；对外 row 仍含 warm（与 57 可比），
    row_other = row − warm，gap 公式不动。
  B 绘制期 IO：块读/命中/未命中/字节在 draw 调用层单独记，日志带 (draw)，
    与 prep 的 fio 账互不串。
  C 预栅格：绘制窗口内的 miss 数与栅格耗时本帧实测；present 行补 gd（draw_reader
    内的取字份额），分清绘制线程与 prep 重叠。
  D 纪律：版本串 26.12.16-probe58、身份码 136（131–135 已用）、旧检查线放宽。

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
C57 = ROOT / "tools/check_57_probe.py"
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
        "c57": C57.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, fontc, fonth, layout, cmake, c55, c56, c57, loop = (
        d["book"], d["fontc"], d["fonth"], d["layout"], d["cmake"],
        d["c55"], d["c56"], d["c57"], d["loop"])
    dr = body(book, "static void draw_reader(uint8_t *fb,size_t page,int64_t text_us)",
              "// 预渲染目标解析")
    fp = body(book, "static void frame_phases_log(void) {", "// 56 批：五段打点从")
    px = body(fontc, "int ttf_draw_text_px(\n", "int ttf_draw_text_px_spaced(")
    spaced = body(fontc, "int ttf_draw_text_px_spaced(", "// 竖排里要转 90° 的字符")
    fitted = body(fontc, "int ttf_draw_text_px_fitted(", "void ttf_draw_text_px_bw(")
    block = body(fontc, "static bool io_load_block(uint32_t base)", "static bool file_read_at(")
    run = body(fontc, "static bool io_load_run(uint32_t base, int blocks)", "static void io_flush_touches(")

    # ---- A warm 拆桶 ----
    check("58A1", "warm_runs 在三个绘制函数各计时一次，账落 blit 结构",
          fontc.count("s_blit_warm_us += esp_timer_get_time() - w0;") == 3 and
          "int64_t warm_us;" in fonth)
    check("58A2", "warm 在 BLIT_ROW_ADD 之后、循环深度之前（不进 row 的 TICK 窗）",
          all(("BLIT_ROW_ADD();" in b and
               b.find("BLIT_ROW_ADD();") < b.find("warm_runs(pixel_height, text);") <
               b.find("++s_text_draw_depth;")) for b in (px, spaced, fitted)))
    check("58A3", "对外 row 含 warm；row_other = row − warm 且不为负",
          "s_frame_ph.row_us = blit.row_us + book_layout_phase_blit_row_us() + blit.warm_us;" in dr and
          "s_frame_ph.row_other_us = s_frame_ph.row_us - blit.warm_us;" in dr and
          "if (s_frame_ph.row_other_us < 0) s_frame_ph.row_other_us = 0;" in dr)
    check("58A4", "日志出 warm 与 row_other 两行（锁外出口）",
          '"blit: warm dt=%lldus' in fp and '"blit: row_other dt=%lldus"' in fp)
    check("58A5", "闭合口径不变：blit = 落墨 − glyph，gap = blit − (mix+row)",
          "s_frame_ph.blit_us = ph_i - blit.glyph_us;" in dr and
          "s_frame_ph.gap_us = s_frame_ph.blit_us - (s_frame_ph.mix_us + s_frame_ph.row_us);" in dr)
    check("58A6", "reset 覆盖新账：warm/fio/raster 一次清零，调用深度归零",
          "s_blit_warm_us = s_blit_fio_sd_us = s_blit_raster_us = 0;" in fontc and
          "s_draw_call_depth = 0;" in fontc)

    # ---- B 绘制期 IO ----
    check("58B1", "单块路径在 draw 层记账：命中、未命中、SD 用时、字节",
          "if (BLIT_DRAW_ON) s_blit_fio_hit++;" in block and
          "s_blit_fio_sd_us += dt;" in block and
          "s_blit_fio_miss++;" in block and
          "s_blit_fio_bytes += (uint32_t)got;" in block)
    check("58B2", "批量路径（warm 的 run 读）同样记 draw 账，块数按 blocks 计",
          "s_blit_fio_sd_us += esp_timer_get_time() - d0;" in run and
          "s_blit_fio_miss += (uint32_t)blocks;" in run)
    check("58B3", "日志带 (draw) 标签，与 prep 的 fio 行分开",
          '"ttf_font: fio: draw sd=%lldus calls=%u hit=%u miss=%u bytes=%u (draw)"' in fp)
    check("58B4", "draw 门只认绘制调用层（s_draw_call_depth），不是整段 probe 窗口",
          "#define BLIT_DRAW_ON (s_blit_probe && s_draw_call_depth > 0)" in fontc and
          fontc.count("++s_draw_call_depth;") == 3 and
          fontc.count("--s_draw_call_depth;") == 3)
    check("58B5", "draw 账用独立变量，不寄生 bench.fio_*（prep 口径不动）",
          "static int64_t s_blit_fio_sd_us;" in fontc and
          "s_blit_fio_sd_us += dt;" in block and
          "bench.fio_sd_us += dt;" in block)

    # ---- C 预栅格观测 ----
    check("58C1", "绘制窗内的现栅格单独计数与计时",
          "s_blit_raster_n++;" in fontc and "s_blit_raster_us += r1 - r0;" in fontc and
          "uint32_t raster_n;" in fonth)
    check("58C2", "draw-miss 行给出本帧 n/us/avg",
          '"ttf_font: draw-miss n=%u us=%lldus avg=%lldus (probe)"' in fp)
    check("58C3", "present 行补 gd：draw_reader 内的取字份额，可与 glyph 对差",
          "gd=%lld" in fp or "gd=%lld" in book)

    # ---- D 纪律 ----
    # 59：旧线放宽——本批之后版本串已前进到 probe59，旧判据只咬「不是更早的批」。
    check("58D1", "版本串是本批 probe58 或其后继（59 起允许，不把新批判红）",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.\d+\.\d+-probe(?:5[89]|6\d)[a-z]?"\)', cmake) is not None)
    m = re.search(r'pico26\.(\d+)\.(\d+)-probe(?:5[89]|6\d)[a-z]?', cmake)
    ident = (int(m.group(1)) * 10 + int(m.group(2))) if m else 136
    # 59：136 已被后续批次继承，判据改成「不早于 136、且不撞 131–135」。
    check("58D2", "身份码 = minor*10+patch ≥136，131–135 均已用",
          ident >= 136 and ident not in (131, 132, 133, 134, 135) and
          "minor * 10 + patch" in loop)
    check("58D3", "CMake 只有一条字面版本，没有残留旧批号",
          len(re.findall(r'set\(PROJECT_VER "0\.3\.9-', cmake)) == 1 and
          len(re.findall(r'probe\d+', cmake)) == 1)
    check("58D4", "55/56/57 的版本线判据已放宽到本批（不锁死批号）",
          all("probe(5[5-9]|[6-9]\\d)" in x or "probe(5[7-9]|[6-9]\\d)" in x
              for x in (c55, c56, c57)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "warm-untimed": ("fontc",
                             "    if (s_blit_probe) s_blit_warm_us += esp_timer_get_time() - w0;\n",
                             ""),
            "warm-in-row": ("fontc",
                            "    BLIT_ROW_ADD();\n\n    ++s_draw_call_depth;\n"
                            "    const int64_t w0 = s_blit_probe ? esp_timer_get_time() : 0;\n"
                            "    warm_runs(pixel_height, text);\n",
                            "    const int64_t w0 = s_blit_probe ? esp_timer_get_time() : 0;\n"
                            "    warm_runs(pixel_height, text);\n    BLIT_ROW_ADD();\n"
                            "    ++s_draw_call_depth;\n"),
            "fio-draw-missing": ("book",
                                 '    ESP_LOGI(TAG, "ttf_font: fio: draw sd=%lldus calls=%u hit=%u miss=%u bytes=%u (draw)",\n',
                                 ""),
            "depth-gate-bypass": ("fontc",
                                  "#define BLIT_DRAW_ON (s_blit_probe && s_draw_call_depth > 0)",
                                  "#define BLIT_DRAW_ON (s_blit_probe)"),
            "row-other-no-sub": ("book",
                                 "s_frame_ph.row_other_us = s_frame_ph.row_us - blit.warm_us;",
                                 "s_frame_ph.row_other_us = s_frame_ph.row_us;"),
            "miss-untimed": ("fontc", "        s_blit_raster_n++;\n", ""),
            "gd-missing": ("book", " gd=%lld display=", " display="),
            "ver-stale": ("cmake", "0.3.9-pico26.12.16-probe58", "0.3.9-pico26.12.16-probe57"),
            "id-collide": ("cmake", "0.3.9-pico26.12.16-probe58", "0.3.9-pico26.12.15-probe58"),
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
    print("\nJUDGEMENT: 58 %d checks, %d failed%s" %
          (len(results), len(bad), (" (mutate=%s)" % args.mutate) if args.mutate else ""))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
