#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""60 批 · probe（图片解码分段 + 缩图缓存 + 字体记忆修复 + 选择器打点 + shelf_exit 多链 + rest 归因）的结构牙。

五组判据，各咬一件已经发生过的事故：
  A  1.84 s 解码黑箱      → f1/f2/f3 三段闭合 + 缩图缓存命中/重建 + rest 可归因。
  D  返回键回架旗子丢了  → go_back 与 switch_to 两条链都落行，且不再依赖 main_page_visible。
  E  记忆从未落盘 + 全局污染 → fail 日志定位 + 删全局写 + memo 取实际字体 + 回退链。
  F  13 款全量挂载 2.1 s  → 每款实挂载打点，重复经过同款不再 load。

变异每次只应精确红一条。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOK = ROOT / "main/apps/app_book.c"
COVER_C = ROOT / "main/book/book_cover.c"
COVER_H = ROOT / "main/book/book_cover.h"
FONT_CTX_C = ROOT / "main/font/app_font_context.c"
FONT_PICK = ROOT / "main/apps/app_font_pick.c"
SIDECAR_H = ROOT / "main/book/sidecar.h"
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
        "coverc": COVER_C.read_text(encoding="utf-8"),
        "coverh": COVER_H.read_text(encoding="utf-8"),
        "fontctx": FONT_CTX_C.read_text(encoding="utf-8"),
        "pick": FONT_PICK.read_text(encoding="utf-8"),
        "sidecar": SIDECAR_H.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, coverc, coverh, fontctx, pick, sidecar, loop, cmake = (
        d["book"], d["coverc"], d["coverh"], d["fontctx"], d["pick"], d["sidecar"], d["loop"], d["cmake"])
    ow = body(book, "static bool open_book_impl(app_ctx_t* ctx, const char* path) {",
              "static bool open_book(app_ctx_t *ctx, const char *path)")
    pimg = body(book, "static void prepare_inline_image_impl(void) {",
                "static void prepare_inline_image(void) {")
    pwrap = body(book, "static void prepare_inline_image(void) {",
                 "// 标题匹配要宽松")
    thumb = body(book, "#define INLINE_THUMB_MAGIC", "static void prepare_inline_image_impl(void) {")
    memow = body(book, "static void book_font_memo_write", "static void open_book_impl")
    sel_item = body(book, "static app_redraw_t select_reading_font_item", "static int slider_index")
    sel_font = body(book, "static app_redraw_t select_reading_font(app_ctx_t* ctx, int style)",
                    "static app_redraw_t toggle_shelf")
    pickfn = body(pick, "static app_redraw_t pick(int index)", "static void render(app_ctx_t* ctx")

    # ---- A 图片解码分段 + 缩图缓存 + rest ----
    check("60A1", "解码三段闭合：f1/f2/f3 各自成行，且 f1=dt-f2-f3",
          all(('"img: dec-f%d %s dt=%%lldus"' % (n, name)) in pwrap
              for n, name in ((1, "load"), (2, "jpeg"), (3, "gray"))) and
          "int64_t f1 = dt - f2 - f3; if (f1 < 0) f1 = 0;" in pwrap and
          "book_cover_img_probe_begin();" in pwrap and
          "book_cover_img_probe_read(&f2, &f3);" in pwrap and
          "void book_cover_img_probe_begin(void)" in coverc and
          "IMG_F2_ADD(esp_timer_get_time() - dec_t0);" in coverc and
          "IMG_F3_ADD(esp_timer_get_time() - gray_t0);" in coverc)
    check("60A2", "缩图缓存命中跳过整条解码链：读命中即 return 并打 shelf: thumb hit",
          'SIDECAR_INLINE_THUMB "thumb.bin"' in sidecar and
          "static bool inline_thumb_read" in thumb and
          "if (inline_thumb_read((unsigned)s_page, thumb_tag, &cached, &cw, &ch)) {" in pimg and
          '"shelf: thumb hit=1 page=%u %ux%u dt=%lldus"' in pimg and
          "s_thumb_hit = true;" in pimg)
    check("60A3", "缓存缺失/校验失败回退原路径并重建：decode 成功后 inline_thumb_write",
          "hd.magic == INLINE_THUMB_MAGIC && hd.tag == tag && hd.page == page" in thumb and
          "inline_thumb_write((unsigned)s_page, thumb_tag, gray, width, height);" in pimg and
          "static void inline_thumb_write" in thumb and
          "sidecar_atomic_begin(file, tmp, sizeof(tmp))" in thumb)
    check("60A4", "rest>20ms 追加 detail，指向具名事件",
          "int64_t t_pending = 0, t_progress = 0, t_hidden = 0;" in ow and
          "if (rest > 20000)" in ow and
          '"open: rest detail pending=%lldus save_progress=%lldus shelf_hidden=%lldus unaccounted=%lldus"' in ow)
    check("60A5", "PSRAM 红线：缩图读回缓冲走 PSRAM，不在 SD DMA 路径新增内部堆",
          "heap_caps_malloc(hd.bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)" in thumb and
          "sidecar_atomic_begin(file, tmp, sizeof(tmp))" in thumb)

    # ---- D shelf_exit 多链 ----
    check("60D1", "返回键链与 switch_to 链都落行，且 shelf_source 不再依赖 main_page_visible",
          loop.count('if (shelf_source) ESP_LOGI(TAG, "shelf exit: shelf_exit=1");') == 2 and
          'bool shelf_source = app_index_of(current) == 1;' in loop and
          'bool shelf_source = app_index_of(*current) == 1;' in loop and
          "bool shelf_source = main_source && app_index_of" not in loop)

    # ---- E 字体记忆修复 ----
    check("60D4", "显示层消费帧独立行保留（main_begin 的第二份证据没被删）",
          (ROOT / "main/display.c").read_text(encoding="utf-8").count(
              'if (shelf_left) ESP_LOGI(TAG, "shelf exit: shelf_exit=1");') == 1)
    check("60E1", "写入失败可定位：三个 return 点各有 font memo fail 日志，成功有 font memo: 行",
          'ESP_LOGW(TAG, "font memo fail: empty path");' in memow and
          'font memo fail: sidecar_book_dir rejected' in memow and
          'font memo fail: write not allowed' in memow and
          'font memo fail: atomic_begin failed' in memow and
          '"font memo: tag=%s path=%s"' in memow)
    check("60E2", "全局污染切断：两处阅读字体切换都无 app_settings_set_font_path 调用，memo 取实际字体",
          "app_settings_set_font_path(" not in sel_item and
          "app_settings_set_font_path(" not in sel_font and
          sel_item.count("book_font_memo_write(s_path, ttf_font_path());") == 1 and
          "book_font_memo_write(s_path, ttf_font_path());" in sel_font and
          "const char* font = font_path;" in memow)
    check("60E3", "回退链保留：记忆字体失效回退内置 + 提示一次，不改全局设置",
          "const char *want = usable ? path : TTF_FONT_BUILTIN;" in fontctx and
          "font_fallback = !app_font_activate_reading_path(font_memo[0] ? font_memo : TTF_FONT_BUILTIN);" in ow and
          "字体文件已失效，已用内置字体" in ow)
    check("60E4", "全局边界：open 时记忆优先、无记忆才走全局（两种激活都在）",
          "const bool have_font_memo = book_font_memo_read(path, font_memo, sizeof(font_memo));" in ow and
          "app_font_activate_reading_path(font_memo[0] ? font_memo : TTF_FONT_BUILTIN)" in ow and
          "else\n            app_font_activate_reading();" in ow)

    # ---- F 选择器打点 ----
    check("60F1", "每款实挂载打点（选择器 + 阅读面板两处），重复同款短路不再 load",
          '"font pick: load path=%s dt=%lldus rc=%d"' in pickfn and
          '"font pick: load path=(builtin) dt=%lldus"' in pickfn and
          "if (font_is_current(index)) return APP_REDRAW_NONE;" in pickfn and
          "bool font_is_current(int index)" in pick and
          '"font pick: load path=%s dt=%lldus rc=%d"' in sel_item and
          "const int64_t fp0 = esp_timer_get_time();" in sel_item)

    # ---- 版本/身份码 ----
    check("60D2", "版本 probe60、身份码 138（minor*10+patch，不撞 131–137）",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.\d+\.\d+-probe60"\)', cmake) is not None and
          "minor * 10 + patch" in loop)
    m = re.search(r'pico26\.(\d+)\.(\d+)-probe60', cmake)
    ident = (int(m.group(1)) * 10 + int(m.group(2))) if m else 0
    check("60D3", "身份码 = 138",
          ident == 138 and ident not in range(131, 138))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "thumb-bypass": ("book",
                             "        if (inline_thumb_read((unsigned)s_page, thumb_tag, &cached, &cw, &ch)) {\n",
                             "        if (false) {\n"),
            "dec-fork-missing": ("book",
                                 '        ESP_LOGI(TAG, "img: dec-f2 jpeg dt=%lldus", (long long)f2);\n',
                                 ""),
            "memo-write-silent": ("book",
                                  '    if (!book_path || !book_path[0]) { ESP_LOGW(TAG, "font memo fail: empty path"); return; }\n',
                                  '    if (!book_path || !book_path[0]) return;\n'),
            "global-leak-back": ("book",
                                 '    book_font_memo_write(s_path, ttf_font_path());\n'
                                 '    copy_text(s_font_path, sizeof(s_font_path), item->path);',
                                 '    app_settings_set_font_path(item->path);\n'
                                 '    book_font_memo_write(s_path, ttf_font_path());\n'
                                 '    copy_text(s_font_path, sizeof(s_font_path), item->path);'),
            "shelf-flag-dead2": ("loop",
                                 '                if (shelf_source) ESP_LOGI(TAG, "shelf exit: shelf_exit=1");\n',
                                 ""),
            "preview-recache": ("pick",
                                "    if (font_is_current(index)) return APP_REDRAW_NONE;\n",
                                ""),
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
    print("\nJUDGEMENT: 60 %d checks, %d failed%s" %
          (len(results), len(bad), (" (mutate=%s)" % args.mutate) if args.mutate else ""))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
