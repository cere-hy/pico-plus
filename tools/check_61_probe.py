#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""61 批 · probe（ensure_dir 根因修复 + 目录回正字体 + thumb 静默收口）的结构牙。

五组判据，各咬一件已经发生过的事故：
  A  52 批埋雷：挂载点 mkdir 判 EINVAL → 所有 .sdr/.pico 写入静默失败
      → stat 兜底 + 失败留 errno + env 三目录确认 + 缓存重建。
  B  目录→正文被全局字体重排 → 本书字体连"期望值"一起被抹掉
      → 优先 s_font_path，空才回落全局。
  C  thumb 写入失败无声 → begin/io 两行 + 成功字节数。
  D  版本 probe61 / 身份码 139 不撞码。
  E  60E4 解锁：记忆优先、选择器不写全局、设置页全局入口仍在。

变异每次只应精确红一条。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOK = ROOT / "main/apps/app_book.c"
SIDECAR_C = ROOT / "main/book/sidecar.c"
SIDECAR_H = ROOT / "main/book/sidecar.h"
SETTINGS = ROOT / "main/apps/app_device_settings.c"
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
        "sidecar": SIDECAR_C.read_text(encoding="utf-8"),
        "sidecarh": SIDECAR_H.read_text(encoding="utf-8"),
        "settings": SETTINGS.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, sidecar, sidecarh, settings, loop, cmake = (
        d["book"], d["sidecar"], d["sidecarh"], d["settings"], d["loop"], d["cmake"])
    ens = body(sidecar, "static bool dir_exists(const char* path) {",
               "static bool ensure_parent(const char* path) {")
    envr = body(sidecar, "void sidecar_env_ready(void) {", "FILE* sidecar_atomic_begin")
    thumb = body(book, "#define INLINE_THUMB_MAGIC", "static void prepare_inline_image_impl(void) {")
    pimg = body(book, "static void prepare_inline_image_impl(void) {",
                "static void prepare_inline_image(void) {")
    pwrap = body(book, "static void prepare_inline_image(void) {",
                 "// 标题匹配要宽松")
    memow = body(book, "static void book_font_memo_write", "static void open_book_impl")
    ow = body(book, "static bool open_book_impl(app_ctx_t* ctx, const char* path) {",
              "static bool open_book(app_ctx_t *ctx, const char *path)")
    srv = body(book, "static void set_reader_view(book_view_t view) {", "/* ---- 阅读工具层")
    sel_item = body(book, "static app_redraw_t select_reading_font_item", "static int slider_index")

    # ---- A ensure_dir 根因 ----
    check("61A1", "挂载点不再误判：stat 判存在 + 失败留 errno，memo 成功行保留",
          "static bool dir_exists(const char* path)" in ens and
          "return stat(path, &st) == 0 && S_ISDIR(st.st_mode);" in ens and
          "if (!dir_exists(buf) && mkdir(buf, 0777) != 0 && errno != EEXIST) {" in ens and
          "if (dir_exists(buf)) return true;" in ens and
          ens.count('ESP_LOGE(TAG, "mkdir %s errno=%d", buf, errno);') == 2 and
          'ESP_LOGI(TAG, "font memo: tag=%s path=%s", tag, font && font[0] ? font : "(builtin)");' in memow)
    check("61A2", "缩图命中跳过整条解码链，img: dec 的 thumb 位来自 s_thumb_hit",
          'SIDECAR_INLINE_THUMB "thumb.bin"' in sidecarh and
          "static bool inline_thumb_read" in thumb and
          "if (inline_thumb_read((unsigned)s_page, thumb_tag, &cached, &cw, &ch)) {" in pimg and
          '"shelf: thumb hit=1 page=%u %ux%u dt=%lldus"' in pimg and
          "s_thumb_hit = true;" in pimg and
          "(unsigned)s_img_dec.px, (int)s_img_dec.shrink, (int)s_thumb_hit);" in pwrap)
    check("61A3", "env 三目录各建一次并按成功数落行（变化才打）",
          "ok += ensure_dir(SIDECAR_CACHE_DIR) ? 1 : 0;" in envr and
          "ok += ensure_dir(SIDECAR_COVERS_DIR) ? 1 : 0;" in envr and
          "ok += ensure_dir(SIDECAR_USER_DIR) ? 1 : 0;" in envr and
          '"sidecar env: ready dirs=%d"' in envr and
          "static int s_env_ok = -1;" in envr and
          "if (ok != s_env_ok) {" in envr)
    check("61A4", "缓存可重建：解码成功即写回，删文件后走原路径再写",
          "inline_thumb_write((unsigned)s_page, thumb_tag, gray, width, height);" in pimg and
          "if (count == 1 && i == 0)" in pimg and
          "static void inline_thumb_write" in thumb and
          "sidecar_atomic_begin(file, tmp, sizeof(tmp))" in thumb)

    # ---- B 目录回正字体 ----
    check("61B1", "set_reader_view(READING) 优先本书字体，不再无条件顶全局",
          "if (s_font_path[0]) (void)app_font_activate_reading_path(s_font_path);" in srv and
          "if (view == READING) app_font_activate_reading();" not in srv and
          "app_font_activate_reading_path" in ow)
    check("61B2", "无记忆书仍回落全局：s_font_path 为空走 app_font_activate_reading",
          "else app_font_activate_reading();" in srv and
          "app_font_activate_system();" in srv)

    # ---- C thumb 静默收口 ----
    check("61C1", "thumb 写入三态可辨：begin 失败 / io 失败 / 成功字节数",
          'ESP_LOGW(TAG, "thumb write fail: begin file=%.120s", file);' in thumb and
          'ESP_LOGW(TAG, "thumb write fail: io file=%.120s", file);' in thumb and
          '"thumb written bytes=%u page=%u %dx%d"' in thumb)

    # ---- D 版本/身份码 ----
    check("61D1", "版本 probe61 或更新（62 起沿用本线）",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.\d+\.\d+-probe(?:6[1-3][bc]?|64)"\)', cmake) is not None and
          "minor * 10 + patch" in loop)
    m = re.search(r'pico26\.(\d+)\.(\d+)-', cmake)
    ident = (int(m.group(1)) * 10 + int(m.group(2))) if m else 0
    check("61D2", "身份码 ≥139（不与 131–138 撞码）",
          ident >= 139 and ident not in range(131, 139))

    # ---- E 60E4 解锁 ----
    check("61E1", "记忆优先、选择器不写全局、设置页全局入口仍在",
          "const bool have_font_memo = book_font_memo_read(path, font_memo, sizeof(font_memo));" in ow and
          "app_font_activate_reading_path(font_memo[0] ? font_memo : TTF_FONT_BUILTIN)" in ow and
          "app_settings_set_font_path(" not in sel_item and
          "book_font_memo_write(s_path, ttf_font_path());" in sel_item and
          "app_settings_set_font_path(" in settings)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "mkdir-eval-back": ("sidecar",
                                "        if (!dir_exists(buf) && mkdir(buf, 0777) != 0 && errno != EEXIST) {\n",
                                "        if (mkdir(buf, 0777) != 0 && errno != EEXIST) {\n"),
            "thumb-miss-fake": ("book",
                                "        if (inline_thumb_read((unsigned)s_page, thumb_tag, &cached, &cw, &ch)) {\n",
                                "        if (false) {\n"),
            "view-global-revert": ("book",
                                   "        if (s_font_path[0]) (void)app_font_activate_reading_path(s_font_path);\n",
                                   "        if (false) (void)app_font_activate_reading_path(s_font_path);\n"),
            "thumb-fail-silent": ("book",
                                  '        ESP_LOGW(TAG, "thumb write fail: begin file=%.120s", file);\n',
                                  ""),
            "ver-stale": ("cmake",
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                          'set(PROJECT_VER "0.3.9-pico26.12.19-probe60")'),
            "id-collide": ("cmake",
                           'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                           'set(PROJECT_VER "0.3.9-pico26.12.18-probe64")'),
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
    print("\nJUDGEMENT: 61 %d checks, %d failed%s" %
          (len(results), len(bad), (" (mutate=%s)" % args.mutate) if args.mutate else ""))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
