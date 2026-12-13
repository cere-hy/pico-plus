#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""55 批 · probe（黑区三段 / bulk_io 持有 / 账面收口）的结构牙。

只验结构与可复现的静态行为；三问的数值要真机日志。四组：
  A 黑区拆解：paint 窗内有 text 段留痕，measure/bionic/ink/other 四段在 draw_reader，
    other 是显式残差；
  B bulk_io：开书只挂标志，开表/关表都在首帧 present 内，free_book 碰不到；
  C bionic 重采：开书行与 present 行仍带档位（冷缓存重采靠这两行对表）；
  D 账面：版本串、JPEG 单条可读日志、库噪声被压且恢复。

56 修订（按 56 令第五条）：原 55A3 断言「paint − text − measure − ink」，
但 other 本身就这么定义，等式恒真、没有判别力，已废止；改为判残差的表达式
形态。原 55A2/55A4 的打点位置随 56 上移到 draw_reader，断言同步改指。

变异模式每次只应精确红一条。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOK = ROOT / "main/apps/app_book.c"
LAYOUT = ROOT / "main/book/book_layout.c"
COVER = ROOT / "main/book/book_cover.c"
CMAKE = ROOT / "CMakeLists.txt"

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
        "layout": LAYOUT.read_text(encoding="utf-8"),
        "cover": COVER.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, layout, cover, cmake = d["book"], d["layout"], d["cover"], d["cmake"]
    paint = body(book, "static app_redraw_t paint_reading", "/* ---- 文件与进度")
    dr = body(book, "static void draw_reader(uint8_t *fb,size_t page,int64_t text_us)",
              "// 预渲染目标解析")

    # ---- A 黑区三段 ----
    check("55A1", "paint 窗里有 text begin/end 两行",
          '"layout: text begin"' in paint and '"layout: text end dt=%lldus"' in paint)
    fp = body(book, "static void frame_phases_log(void) {", "// 56 批：五段打点从")
    check("55A2", "measure / bionic / ink / other 四段各一行（56 起在解锁后的统一出口）",
          '"layout: measure dt=%lldus"' in fp and '"layout: bionic dt=%lldus seg=%d"' in fp and
          '"layout: ink dt=%lldus"' in fp and '"layout: other dt=%lldus total=%lldus"' in fp)
    check("55A3", "other 是显式残差（total − measure − ink），不写成和式恒真",
          "s_frame_ph.other_us = dr_us - ph_m - ph_i;" in dr and
          "paint_us - (text_done - started) - ph_measure_us" not in paint)
    check("55A4", "页内计数器在绘制前清零、落墨后读取",
          dr.find("book_layout_phase_reset();") >= 0 and
          dr.find("book_layout_phase_reset();") < dr.find("book_layout_draw_page_from(") and
          dr.find("book_layout_phase_read(") > dr.find("boxsel_draw(fb);"))
    check("55A5", "measure 在断行失败/行高不足的提前返回前也结账",
          layout.count("s_ph_measure_us += esp_timer_get_time() - ph_m0;") >= 3)
    check("55A6", "bionic 只统计 bionic=on 的落墨段（子集，不重复计）",
          "const bool ph_bionic = app_settings_bionic();" in layout and
          "if (ph_bionic) s_ph_bionic_us += ph_i1 - ph_i0;" in layout)
    check("55A7", "ink 单独成段，空行几何不落进 ink",
          "s_ph_ink_us += ph_i1 - ph_i0;" in layout and
          "// 空行不落墨，几何时间不能丢进 ink。" in layout)

    # ---- B bulk_io 持有 ----
    ob = body(book, "static bool open_book(app_ctx_t *ctx, const char *path)", "static bool open_requested_book")
    check("55B1", "open_book 不再直接开表（54 的 12 ms 窗口就是这么没的）",
          "bulk_io_hold(true);" not in ob)
    check("55B2", "open_book 成功后只挂首帧标志",
          "if (ok) s_bulk_io_first_frame = true;" in ob)
    check("55B3", "present 消费标志并在帧起点开表",
          book.index("if (s_bulk_io_first_frame) {") < book.index("int64_t start = esp_timer_get_time();"))
    # 59：锚点从 present 尾部的 ttf_probe_glyph_reset() 挪到 present 读数行——那次清零
    # 已被 59C 删除，判据要咬「关表仍在刷新返回之后」，不是咬某一行还在不在。
    check("55B4", "关表仍在刷新返回后的同一处（首帧 display 之后）",
          "bulk_io_hold(false);" in body(book, 'ESP_LOGI(TAG, "present draw=', "guard_draw_result(ctx->hl, err);"))
    check("55B5", "free_book 只作废标志，不释放别处的持有",
          "s_bulk_io_first_frame = false;" in body(book, "static void free_book(void) {", "flush_ticket_stats"))
    check("55B6", "开关仍幂等（重复调用不打重复行）",
          "if (s_bulk_io_held == on) return;" in book)

    # ---- C bionic 重采可对表 ----
    check("55C1", "present 行带 bionic 档位",
          "display=%lld join=%lld ms bionic=%d" in book and "app_settings_bionic() ? 1 : 0" in book)
    check("55C2", "开书行带 bionic 档位",
          "opened kind=%d chapters=%u pages=%u px=%d bionic=%d" in book)

    # ---- D 账面 ----
    check("55D1", "版本串仍在本条 probe 线（55 起逐批前移，不锁死批号）",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.12\.\d+-probe(5[5-9]|[6-9]\d)[a-z]?"\)', cmake) is not None)
    check("55D2", "JPEG 失败只有一条可读日志（书名+尺寸+耗时+大块前后）",
          '"jpeg: decode failed book=\\"%s\\"' in cover and "plarge %uK->%uK dt=%lldms" in cover and
          "esp_jpeg loop exhausted" not in cover)
    check("55D3", "库内 Error 噪声被压掉且在失败后恢复原级别",
          'esp_log_level_set("JPEG", ESP_LOG_NONE);' in cover and
          'esp_log_level_set("JPEG", jpeg_level);' in cover)
    check("55D4", "书名由打开侧挂上（只用于日志）",
          "void book_cover_diag_book(const char *book)" in cover and
          "book_cover_diag_book(s_book_title[0] ? s_book_title : s_title);" in book)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "no-text-log": ("book", '"layout: text begin"', '"layout: text"'),
            "no-reset": ("book", "    book_layout_phase_reset();\n", ""),
            "bionic-always": ("layout", "if (ph_bionic) s_ph_bionic_us", "if (1) s_ph_bionic_us"),
            "bulk-on-open": ("book", "    bool ok = open_book_impl(ctx, path);",
                             "    bulk_io_hold(true);\n    bool ok = open_book_impl(ctx, path);"),
            "no-flag-arm": ("book", "if (ok) s_bulk_io_first_frame = true;", "if (ok) { }"),
            "no-free-clear": ("book", "    s_bulk_io_first_frame = false;\n    bulk_io_hold(false);",
                              "    bulk_io_hold(false);"),
            "jpeg-noisy": ("cover", 'esp_log_level_set("JPEG", ESP_LOG_NONE);', ""),
            "ver-stale": ("cmake", "probe56", "probe54"),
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
    print("\nJUDGEMENT: 55 %d checks, %d failed%s" %
          (len(results), len(bad), (" (mutate=%s)" % args.mutate) if args.mutate else ""))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
