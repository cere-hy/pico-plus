#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""56 批 · probe（首屏五段 / 光栅口径 / bionic 英文书 / 纪律）的结构牙。

只验结构与可复现的静态行为；三问的数值要真机日志。四组：
  A 首屏五段：五段打点搬进 draw_reader，开书首屏与翻页同一口径；other 是显式残差；
  B 光栅口径：pts 只读 glyf 头、只做分母，且累计在 ft 窗口之外；
  C bionic 对表：开书行与 present 行仍带档位，seg 走英文段计数器；
  D 纪律：版本串、身份码不撞、55 的恒真判据已废止。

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
C55 = ROOT / "tools/check_55_probe.py"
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
        "c55": C55.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, fontc, fonth, cmake, c55, loop = (
        d["book"], d["fontc"], d["fonth"], d["cmake"], d["c55"], d["loop"])
    dr = body(book, "static void draw_reader(uint8_t *fb,size_t page,int64_t text_us)",
              "// 预渲染目标解析")
    fp = body(book, "static void frame_phases_log(void) {", "// 56 批：五段打点从")
    paint = body(book, "static app_redraw_t paint_reading", "/* ---- 文件与进度")
    wrap = body(fontc, "static glyph_entry_t* rasterize_glyph(uint32_t codepoint",
                "static const glyph_entry_t* get_glyph(")

    # ---- A 首屏五段 ----
    check("56A1", "解锁后打完整五行 layout:（锁内只填值，不碰 UART）",
          all(s in fp for s in ('"layout: text dt=%lldus"',
                                '"layout: measure dt=%lldus"',
                                '"layout: bionic dt=%lldus seg=%d"',
                                '"layout: ink dt=%lldus"',
                                '"layout: other dt=%lldus total=%lldus"')))
    check("56A2", "text 段由调用侧传入：首屏 0、翻页传真实值",
          "int64_t text_us" in dr and
          "draw_reader(fb, s_page, 0);" in book and
          "draw_reader(ctx->fb, s_page, text_done - started);" in paint)
    check("56A3", "计数器在绘制前清零，读取在落墨之后",
          dr.find("book_layout_phase_reset();") >= 0 and
          dr.find("book_layout_phase_reset();") < dr.find("book_layout_draw_page_from(") and
          dr.find("book_layout_phase_read(") > dr.find("boxsel_draw(fb);"))
    check("56A4", "other 是显式残差（total − measure − ink），total 含 text",
          "s_frame_ph.other_us = dr_us - ph_m - ph_i;" in dr and
          "text_us + (esp_timer_get_time() - dr0)" in dr)
    check("56A7", "UART 在解锁之后：draw_reader 只填值，翻页侧 print 落在 unlock 后",
          "layout:" not in dr and
          paint.find("unlock_draw();") < paint.find("frame_phases_log();"))
    check("56A5", "draw_reader 体内无提前 return（每个入口都结账）",
          "return;" not in dr)
    check("56A6", "五段只有一个出口：paint_reading 不再重复打印",
          '"layout: measure dt=%lldus"' not in paint and
          '"layout: other dt=%lldus total=%lldus"' not in paint)

    # ---- B 光栅口径 ----
    check("56B1", "统计结构里有轮廓点数字段",
          "uint32_t raster_pts;" in fonth)
    check("56B2", "点数只读 glyf 头，不调 stb 解析轮廓",
          "stbtt__GetGlyfOffset(info, gid)" in fontc and
          "endPtsOfContours" in fontc and
          "stbtt_GetGlyphShape" not in fontc)
    check("56B3", "点数累计在 ft 窗口之外（ft 已定型之后）",
          wrap.find("bench.raster_ft_us += ft;") >= 0 and
          wrap.find("bench.raster_ft_us += ft;") < wrap.find("bench.raster_pts +="))
    check("56B4", "rasterize 行带分母 pts=",
          '"rasterize=%lldus sd=%lldus ft=%lldus alloc=%lldus stroke=%lldus n=%u pts=%u (%s)"' in fontc)
    check("56B5", "复合字形递归有层数与组件上限",
          "depth > 4" in fontc and "k < 64" in fontc)

    # ---- C bionic 对表 ----
    check("56C1", "opened 行带 bionic 档位",
          "opened kind=%d chapters=%u pages=%u px=%d bionic=%d" in book)
    check("56C2", "present 行带 bionic 档位",
          "display=%lld join=%lld ms bionic=%d" in book)
    check("56C3", "seg 来自英文段计数器，不在中文页硬凑",
          "ttf_bionic_segments()" in book and
          "if (fresh) ++s_bionic_segments;" in fontc)

    # ---- D 纪律 ----
    check("56D1", "版本串仍在本条 probe 线（56 起逐批前移，不锁死批号）",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.12\.\d+-probe(5[5-9]|[6-9]\d)[a-z]?"\)', cmake) is not None)
    # 版本串不在本条 probe 线时，身份码一项交给 D1 单独判，避免一处变异红两条。
    # When the version is not on this probe line, let D1 own that failure alone.
    m = re.search(r'pico26\.(\d+)\.(\d+)-probe(5[5-9]|[6-9]\d)', cmake)
    ident = (int(m.group(1)) * 10 + int(m.group(2))) if m else 134
    check("56D2", "身份码 = minor*10+patch，从 134 起且不撞 131/132/133",
          ident >= 134 and ident not in (131, 132, 133) and
          "minor * 10 + patch" in loop)
    check("56D3", "55 的恒真判据已废止（A3 改成残差形态，并断言旧式不出现）",
          'dr_us - ph_m - ph_i' in c55 and
          '"paint_us - (text_done - started) - ph_measure_us" not in paint' in c55)
    check("56D4", "check_55 的 A 组已重新指向 draw_reader",
          'body(book, "static void draw_reader' in c55)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "screen-text-not-zero": ("book", "draw_reader(fb, s_page, 0);",
                                     "draw_reader(fb, s_page, 12345);"),
            "other-const": ("book", "dr_us - ph_m - ph_i;", "0;"),
            "pts-in-ft": ("fontc", "    bench.raster_ft_us += ft;",
                          "    bench.raster_pts += 1;\n    bench.raster_ft_us += ft;"),
            "pts-by-shape": ("fontc", "stbtt__GetGlyfOffset(info, gid)",
                             "stbtt_GetGlyphShape(info, gid, NULL)"),
            "no-reset": ("book", "    book_layout_phase_reset();\n", ""),
            "dup-exit": ("book", "    ESP_LOGI(TAG, \"paint cached=%d ms=%lld\", cached, paint_us / 1000);",
                         "    ESP_LOGI(TAG, \"paint cached=%d ms=%lld\", cached, paint_us / 1000);\n"
                         "    ESP_LOGI(TAG, \"layout: measure dt=%lldus\", 0LL);"),
            "ver-stale": ("cmake", "0.3.9-pico26.12.15-probe57", "0.3.9-pico26.12.15-probe54"),
            "id-collide": ("cmake", "0.3.9-pico26.12.15-probe57", "0.3.9-pico26.12.13-probe57"),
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
    print("\nJUDGEMENT: 56 %d checks, %d failed%s" %
          (len(results), len(bad), (" (mutate=%s)" % args.mutate) if args.mutate else ""))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
