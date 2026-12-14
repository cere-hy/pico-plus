#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""59 批 · probe（open 四刀 + 图片立桶 + 取字收口 + shelf_exit + 书籍字体记忆）的结构牙。

五组判据，各咬一件已经发生过的事故：
  A  open 1.84 s 无账        → 四刀必须闭合，四行必须都在。
  B  首屏 359 ms 只在 other  → 图片必须有自己的 decode/paint 桶与 px。
  C  33/71 帧 glyph=0        → glyph 改为与 gd 同一时刻快照；present 尾部清零必须消失。
  D  事件发生了旗子没了      → 旗子挂退出动作，disarm 不许清。
  E  每本书重复切字体        → 记忆进 .sdr 且带书 tag，文件缺失回退内置。

变异模式每次只应精确红一条。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOK = ROOT / "main/apps/app_book.c"
FONT_CTX_C = ROOT / "main/font/app_font_context.c"
SIDECAR_H = ROOT / "main/book/sidecar.h"
DISPLAY = ROOT / "main/display.c"
LOOP = ROOT / "main/app/app_loop.c"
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
        "fontctx": FONT_CTX_C.read_text(encoding="utf-8"),
        "sidecar": SIDECAR_H.read_text(encoding="utf-8"),
        "display": DISPLAY.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, fontctx, sidecar, display, loop, cmake = (
        d["book"], d["fontctx"], d["sidecar"], d["display"], d["loop"], d["cmake"])
    ow = body(book, "static bool open_book_impl(app_ctx_t* ctx, const char* path) {",
              "static bool open_book(app_ctx_t *ctx, const char *path)")
    if not ow:
        ow = body(book, "static bool open_book_impl(app_ctx_t* ctx, const char* path) {",
                  "static bool open_book(")
    present = body(book, "static bool present(app_ctx_t* ctx, app_redraw_t redraw) {",
                   "static app_redraw_t paint_reading(")
    dr = body(book, "static void draw_reader(uint8_t *fb,size_t page,int64_t text_us)",
              "// 预渲染目标解析")
    dimg = body(book, "static void draw_reader_images(uint8_t *fb, size_t page, EpdRect body) {",
                "// 正文块必须与当前显示方向同代")
    pimg = body(book, "static void prepare_inline_image_impl(void) {",
                "static void prepare_inline_image(void) {")
    pwrap = body(book, "static void prepare_inline_image(void) {",
                 "// 标题匹配要宽松")
    memo = body(book, "static bool book_font_memo_file", "static void book_font_memo_write")
    memow = body(book, "static void book_font_memo_write", "static void open_book_impl")
    disarm = body(display, "void display_main_transition_disarm(void) {",
                  "void display_main_transition_cancel(void)")
    mbegin = body(display, "static bool main_begin(EpdiyHighlevelState* hl, enum EpdDrawError* result) {",
                  "static enum EpdDrawError main_recover")

    # ---- A open 四刀 ----
    check("59A1", "四刀四行齐：open: p1..p4 各自成行",
          all(('"open: p%d %s dt=%%lldus"' % (n, name)) in ow
              for n, name in ((1, "parse"), (2, "font "), (3, "chap "), (4, "img  "))))
    check("59A2", "四刀之和可对账：sum 行带 rest/total/cover",
          '"open: sum dt=%lldus rest=%lldus total=%lldus cover=%.1f%%"' in ow and
          "const int64_t p1 = (op1 - op0) - op_font_us;" in ow and
          "const int64_t p3 = (op3 - op1) - op_p4;" in ow and
          "const int64_t rest = op_end - op3;" in ow)
    check("59A3", "时间戳落在真实阶段边界上（入口/book_open 返回/装章完/解码完）",
          "const int64_t op0 = esp_timer_get_time();" in ow and
          "const int64_t op1 = esp_timer_get_time();   /* 59 A：p1 终点（解析完） */" in ow and
          "const int64_t op3 = esp_timer_get_time();" in ow and
          "const int64_t op_p4 = s_img_dec_us;" in ow and
          "op_font_us = esp_timer_get_time() - f0;" in ow)

    # ---- B 图片立桶 ----
    check("59B1", "paint 桶：dt/px/slots/us-per-px，且 px 由实际绘制的位图累加",
          '"img: paint dt=%lldus px=%u slots=%d us/px=%.3f (probe)"' in dimg and
          "painted_px += (size_t)image->width * (size_t)image->height;" in dimg and
          "if (painted)" in dimg)
    check("59B2", "dec 桶：src/dst/px/shrink 全落行，且计时包在 impl 外",
          ('"img: dec dt=%lldus page=%u slots=%d got=%d src=%ux%u dst=%ux%u px=%u bpp=8 shrink=%d"' in pwrap or
           '"img: dec dt=%lldus page=%u slots=%d got=%d src=%ux%u dst=%ux%u px=%u bpp=8 shrink=%d thumb=%d"' in pwrap) and
          "s_img_dec.src_w = source_w;" in pimg and
          "s_img_dec.dst_w = (unsigned)width;" in pimg and
          "s_img_dec.px += pixels;" in pimg and
          "if (pixels != (size_t)want_px) s_img_dec.shrink = true;" in pimg and
          "prepare_inline_image_impl();\n    const int64_t dt = esp_timer_get_time() - t0;" in pwrap)

    # ---- C 取字收口 ----
    check("59C1", "glyph 与 gd 同一时刻取（glyph = pre + gd），present 尾部清零已去掉",
          "const bool drew = s_frame_seq != seq_before;" in present and
          "int64_t glyph_us = drew ? (s_frame_ph.glyph_dr_us + s_frame_ph.pre_glyph_us) : -1;" in present and
          "ttf_probe_glyph_reset();" not in book)
    check("59C2", "未重绘的拍不再打残留读数（gd/pre 报 -1），重绘计数只在 draw_reader 自增",
          "const int64_t gd_ms = drew ? s_frame_ph.glyph_dr_us / 1000 : -1;" in present and
          "const int64_t pre_ms = drew ? s_frame_ph.pre_glyph_us / 1000 : -1;" in present and
          "++s_frame_seq;" in dr and
          present.count("seq_before") == 2)

    # ---- D shelf_exit ----
    check("59D1", "旗子挂退出动作：disarm 不清 + 事件处落行 + 消费帧落行",
          "s_main_shelf_exit = false;" not in disarm and
          'ESP_LOGI(TAG, "shelf exit: shelf_exit=1");' in mbegin and
          'if (shelf_source) ESP_LOGI(TAG, "shelf exit: shelf_exit=1");' in loop)
    check("59D2", "版本 probe59、身份码 137（minor*10+patch）",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.\d+\.\d+-probe(?:59|6\d)[bc]?"\)', cmake) is not None and
          "minor * 10 + patch" in loop)
    m = re.search(r'pico26\.(\d+)\.(\d+)-probe(?:59|6\d)', cmake)
    ident = (int(m.group(1)) * 10 + int(m.group(2))) if m else 0
    check("59D3", "身份码 = 137，不撞 131–136",
          ident >= 137 and ident not in (131, 132, 133, 134, 135, 136))

    # ---- E 书籍字体记忆 ----
    check("59E1", "记忆进书旁 .sdr 且带书 tag（代际不对即作废，不另起存储）",
          'SIDECAR_FONT_MEMO    "font.id"' in sidecar and
          'snprintf(out, cap, "%s/%s", dir, SIDECAR_FONT_MEMO);' in memo and
          "book_stem_tag(book_path, want, sizeof(want));" in memo and
          "if (strcmp(tag, want) != 0) {" in memo and
          "sidecar_atomic_begin(file, tmp, sizeof(tmp))" in memow and
          "sidecar_write_allowed(file)" in memow)
    check("59E2", "回退链：文件缺失回退内置 + 提示一次 + 不改全局设置 + 选择处落记忆",
          "const bool usable = path != NULL && path[0] != 0 &&" in fontctx and
          "const char *want = usable ? path : TTF_FONT_BUILTIN;" in fontctx and
          "font_fallback = !app_font_activate_reading_path(font_memo[0] ? font_memo : TTF_FONT_BUILTIN);" in ow and
          "字体文件已失效，已用内置字体" in ow and
          "book_font_memo_write(s_path" in book and
          book.count("book_font_memo_write(s_path") >= 2)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "open-knife-missing": ("book",
                                   '        ESP_LOGI(TAG, "open: p3 chap  dt=%lldus", (long long)(p3 > 0 ? p3 : 0));\n',
                                   ""),
            "img-bucket-missing": ("book",
                                   '        const int64_t p1 = esp_timer_get_time();\n'
                                   '        if (painted)\n'
                                   '            ESP_LOGI(TAG, "img: paint dt=%lldus px=%u slots=%d us/px=%.3f (probe)",\n'
                                   '                     (long long)(p1 - p0), (unsigned)painted_px, painted,\n'
                                   '                     painted_px ? (double)(p1 - p0) / (double)painted_px : 0.0);\n',
                                   '        (void)p0;\n'),
            "glyph-present-reset": ("book",
                                    "    /* 59 C: the reset at the end of present is gone. Clearing now happens only in the next\n"
                                    "     * ttf_blit_probe_reset(), so `pre` hands the whole out-of-window share to that frame. */\n",
                                    "    /* 59 C: the reset at the end of present is gone. Clearing now happens only in the next\n"
                                    "     * ttf_blit_probe_reset(), so `pre` hands the whole out-of-window share to that frame. */\n"
                                    "    ttf_probe_glyph_reset();\n"),
            "shelf-flag-dead": ("loop",
                                '    if (shelf_source) ESP_LOGI(TAG, "shelf exit: shelf_exit=1");\n',
                                ""),
            "font-sidecar-rogue": ("book",
                                   '    const int n = snprintf(out, cap, "%s/%s", dir, SIDECAR_FONT_MEMO);',
                                   '    const int n = snprintf(out, cap, "/sdcard/.pico/%s", SIDECAR_FONT_MEMO);'),
            "font-fallback-crash": ("fontctx",
                                    "    const bool usable = path != NULL && path[0] != 0 &&\n"
                                    "                        (ttf_font_path_is_builtin(path) || font_file(path, &st));",
                                    "    const bool usable = path != NULL && path[0] != 0;"),
        }
        if args.mutate in m:
            k, old, new = m[args.mutate]
            n = d[k].count(old)
            if n != 1:
                print("MUTATION TARGET %s: %d hits (need exactly 1)" % (args.mutate, n))
                return 2
            d[k] = d[k].replace(old, new, 1)

    run_all(d)
    bad = [r for r in results if not r[2]]
    for cid, desc, ok in results:
        print(("%s %s %s" % ("PASS" if ok else "FAIL", cid, desc)))
    print("\nJUDGEMENT: 59 %d checks, %d failed%s" %
          (len(results), len(bad), (" (mutate=%s)" % args.mutate) if args.mutate else ""))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
