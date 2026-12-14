#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""63 批 · 封面预转 baseline + AI/词典页字级回退链（EEGO 移植）的结构牙。

63 批审计推翻了批令的一条定性：「tier 排序错误」不成立（ui_font.c:139 本来就是
矢量优先、位图垫底）。照片上「同一行有的字平滑有的字粗」只能由**逐字判定**产生，
而逐字判定的依据是 builtin.ttf 的覆盖率——旧字库只有 1,260 个码点，AI 自由文本里的
「警、素、谨、慎」必然缺字。所以本批 B 项的核心不是排序，是覆盖率和伽马：

  A  首个整幅解码完成后，把灰度预转成 baseline JPEG 副本（书旁 .sdr/bl-<tag8>.jpg）；
     之后即使解码缓存被删，也走 esp_jpeg 硬解，不再付 1.75 s 的渐进式软解。
     码流写坏是静默灾难 —— 编码后立刻解码自测（PSNR ≥40 dB、最大误差 ≤8/255），
     不过就不落盘。
  B-1 builtin.ttf 并入 GB2312 一级（3,755 字）→ 码点 ≥3,800，中文全走矢量。
  B-2 ui_font.c 的 s_cover 改用 ui_gray_lut_map()，与 TTF 同一条伽马（0.5）。
  B-3 AI 三个入口剥离装饰 emoji（只剥无字形区，CJK 与全角标点不动）。
  B-4 缺字短路集（按槽 8 KB BMP 位图），每页一行 `glyph miss short-circuit`。
  B-5 字体代次，装载/卸载/换字重递增，build 行带 `font gen=`。
  B-6 measure_width 在 run 切槽后重算 scale 并把 prev_cp 归零（量宽与绘制同尺）。
  C  probe63 / 身份码 143。

变异各红一条。A2 的「f2 ≤400 ms」、B1 的「照片复验」、B4 的「翻页不线性」是上机
判据，本脚本只钉死它们成立所必需的结构前提。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
COVER = ROOT / "main/book/book_cover.c"
COVERH = ROOT / "main/book/book_cover.h"
ENC = ROOT / "main/book/jpeg_gray_encode.c"
ENCH = ROOT / "main/book/jpeg_gray_encode.h"
BOOK = ROOT / "main/apps/app_book.c"
AI = ROOT / "main/apps/ai_reader.c"
TTF = ROOT / "main/font/ttf_font.c"
TTFH = ROOT / "main/font/ttf_font.h"
UIFONT = ROOT / "main/font/ui_font.c"
LOOP = ROOT / "main/app/app_loop.c"
CMAKE = ROOT / "CMakeLists.txt"
GENFONT = ROOT / "tools/gen_builtin_font.py"
BUILTIN = ROOT / "main/assets/builtin.ttf"
HANZI = ROOT / "main/assets/ui-hanzi.bin"

MIN_CODEPOINTS = 3800

results = []


def check(cid, desc, cond):
    results.append((cid, desc, bool(cond)))


def body(text, start, end):
    i = text.find(start)
    if i < 0:
        return ""
    j = text.find(end, i + len(start))
    return text[i:j if j >= 0 else len(text)]


def count(text, needle):
    return text.count(needle)


def builtin_codepoints():
    try:
        from fontTools.ttLib import TTFont
    except Exception:
        return None
    try:
        f = TTFont(str(BUILTIN))
        n = len(f.getBestCmap())
        f.close()
        return n
    except Exception:
        return None


def load():
    return {
        "cover": COVER.read_text(encoding="utf-8"),
        "coverh": COVERH.read_text(encoding="utf-8"),
        "enc": ENC.read_text(encoding="utf-8"),
        "ench": ENCH.read_text(encoding="utf-8"),
        "book": BOOK.read_text(encoding="utf-8"),
        "ai": AI.read_text(encoding="utf-8"),
        "ttf": TTF.read_text(encoding="utf-8"),
        "ttfh": TTFH.read_text(encoding="utf-8"),
        "uifont": UIFONT.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
        "genfont": GENFONT.read_text(encoding="utf-8"),
    }


def run_all(d):
    cover, coverh = d["cover"], d["coverh"]
    enc, ench = d["enc"], d["ench"]
    book, ai = d["book"], d["ai"]
    ttf, ttfh, uifont = d["ttf"], d["ttfh"], d["uifont"]
    loop, cmake, genfont = d["loop"], d["cmake"], d["genfont"]

    write_fn = body(cover, "void book_baseline_write(", "void book_baseline_drop(")
    selftest = body(cover, "static bool baseline_selftest(", "bool book_baseline_read(")
    read_fn = body(cover, "bool book_baseline_read(", "void book_baseline_write(")
    inline = body(book, "char bl_key[96];", "if (dec_ok) {")
    strip_fn = body(ai, "static int strip_decorative(char* buf) {", "bool ai_reader_open(")
    measure = body(ttf, "static int measure_width(int pixel_height, const char* text) {", "\n// 单码位前进宽度")

    # ---- A 预转 baseline ----
    check("63A1", "编码器成对存在；写前判 SOF=0xC2；落行带 src=SOF=0xC2",
          "jpeg_gray_encode" in ench and "size_t jpeg_gray_encode(" in enc and
          "sof != 0xC2" in write_fn and
          '"baseline copy: written bytes=%u %ux%u src=SOF=0xC2"' in write_fn and
          "book_baseline_write(" in coverh and "book_baseline_write(" in book)

    check("63A2", "读路径双态：副本命中走硬解、缺失回落源；写点在首解成功之后",
          "book_baseline_read(" in coverh and "book_baseline_read(s_path, bl_key" in book and
          "book_image_grayscale(bl, bl_size, false" in book and
          "book_image_grayscale(encoded, size, png" in book and
          book.find("book_baseline_read(s_path, bl_key") < book.find("book_baseline_write(s_path") and
          "if (count == 1 && i == 0) {" in book and
          book.find("inline_thumb_write((unsigned)s_page") < book.find("book_baseline_write(s_path"))

    check("63A3", "副本坏了回落一次并删除，不再重试（与 62c 日志收敛同纪律）",
          '"baseline copy: fallback reason=decode"' in inline and
          "book_baseline_drop(s_path, bl_key);" in inline and
          inline.find('fallback reason=decode') < inline.find("book_image_grayscale(encoded") and
          "void book_baseline_drop(" in cover and "remove(path);" in body(cover, "void book_baseline_drop(", "\n}"))

    check("63A4", "编码→解码自测是判据：PSNR ≥40 且 maxdiff ≤8，不过就不落盘",
          "baseline_selftest(enc, n, gray, w, h)" in write_fn and
          "const bool pass = psnr >= 40.0 && maxdiff <= 8;" in selftest and
          '"baseline selftest: psnr=%.2f maxdiff=%d %s"' in selftest and
          "rejected by selftest, not cached" in write_fn and
          write_fn.find("baseline_selftest(") < write_fn.find("sidecar_atomic_begin("))

    # ---- B-1 覆盖率 ----
    cps = builtin_codepoints()
    size_ok = BUILTIN.is_file() and BUILTIN.stat().st_size >= 700 * 1024
    check("63B1", "builtin.ttf 码点 ≥%d（扩到 GB2312 一级），生成脚本并入一级字集" % MIN_CODEPOINTS,
          (cps is not None and cps >= MIN_CODEPOINTS or (cps is None and size_ok)) and
          "gb2312_level1()" in genfont and
          "parts.append(gb2312_level1())" in genfont and
          'options.drop_tables += ["GPOS", "GSUB"' in genfont)

    # ---- B-2 伽马统一 ----
    check("63B2", "ui_font 的覆盖率曲线改用 ui_gray_lut_map()，不再自带 powf(0.4)",
          '#include "ui_gray_lut.h"' in uifont and
          "s_cover[i] = ui_gray_lut_map((uint8_t)i);" in uifont and
          "powf((float)i / 255.f, 0.4f)" not in uifont)

    # ---- B-3 装饰符号 ----
    check("63B3", "strip_decorative 只剥装饰区（CJK/全角不动），两个入口共用",
          "static int strip_decorative(char* buf)" in ai and
          "0x1F000u && cp <= 0x1FAFFu" in strip_fn and
          "0x2600u && cp <= 0x27BFu" in strip_fn and
          "0xFE00u && cp <= 0xFE0Fu" in strip_fn and
          "0x3000u" not in strip_fn and "0x4E00u" not in strip_fn and
          count(ai, "strip_decorative(s_session.def)") == 2 and
          '"ai text: stripped %d decorative"' in ai)

    # ---- B-4 缺字短路 ----
    check("63B4", "按槽 absent 位图 + 命中短路 + 每页一行汇总",
          "#define TTF_ABSENT_BYTES 8192u" in ttf and
          "static uint8_t* s_absent[TTF_FONT_SLOTS];" in ttf and
          "if (absent_test(codepoint)) { ++s_absent_hits; return false; }" in ttf and
          "absent_mark(codepoint);" in body(ttf, "bool ttf_codepoint_covered(uint32_t codepoint) {", "\n}") and
          "unsigned ttf_absent_flush(void);" in ttfh and
          '"glyph miss short-circuit n=%u page=%d"' in ai)

    # ---- B-5 字体代次 ----
    check("63B5", "字体代次：装载/卸载/换字重递增，build 行输出 gen",
          "uint32_t ttf_font_generation(void)" in ttf and
          "static void generation_bump(void) {\n    ++s_generation;\n    absent_clear_all();\n}" in ttf and
          count(ttf, "generation_bump();") >= 3 and
          "if (changed) generation_bump();" in ttf and
          '"build: ver=%s elf=%s font gen=%u"' in loop and
          "ttf_font_generation()" in loop)

    # ---- B-6 measure/draw 同源 ----
    # 63c D：量宽改为逐字 face_pick（当前 face 缺字则回退 face），「谁的字形用谁的 scale」
    # 从「循环外算一次」升级成「每个字形各按自己的 face 算」——同尺子的要求不变，实现换了。
    # 断言随之跟进：不得再出现「换槽后仍用旧 face 的 scale」那种写法。
    # 63c D: measure now picks a face per codepoint, so "each glyph uses its own face's
    # scale" replaces the single-scale-outside-the-loop form. Same one-ruler invariant,
    # new implementation; the check follows it and forbids the old stale-scale pattern.
    check("63B6", "measure_width 逐字随 face 取 scale（回退字形也不借旧尺），切槽仍清 prev_cp",
          measure and
          "if (s_cur_index != prev_slot) {" in measure and
          "prev_cp = 0;" in measure and
          "face_scale(pick.face, pixel_height)" in measure and
          "stbtt_ScaleForPixelHeight(&font_info, (float)pixel_height)" not in measure)

    # ---- C 版本 ----
    # C1 只看后缀（哪一批），C2 只看身份码（日期算出来的号）——两条牙各咬一件事，
    # 变异才能一条对一条、不连带。
    # C1 checks the suffix (which batch), C2 checks the number derived from the date, so
    # each mutation trips exactly one of them.
    check("63C1", "版本串带 probe63 后缀",
          'set(PROJECT_VER "0.3.9-pico' in cmake and re.search(r'-probe(?:63[bc]?|64)"', cmake) is not None)

    m = re.search(r'set\(PROJECT_VER "0\.3\.9-pico(\d+)\.(\d+)\.(\d+)-probe\w*"\)', cmake)
    tag = (int(m.group(2)) * 10 + int(m.group(3))) if m else -1
    check("63C2", "身份码 ≥143（12*10+23 起，不撞 131–142）", tag >= 143)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            # A：写前把 progressive 判反 → 不许写副本
            "sof-c2-reject": ("cover",
                              "if (!book_jpeg_frame(src, src_size, &sof, &fw, &fh) || sof != 0xC2) return;",
                              "if (!book_jpeg_frame(src, src_size, &sof, &fw, &fh) || sof != 0xC0) return;"),
            # A：放宽自测阈值 → 坏码流也能落盘
            "selftest-off": ("cover",
                             "const bool pass = psnr >= 40.0 && maxdiff <= 8;",
                             "const bool pass = psnr >= 5.0 && maxdiff <= 255;"),
            # B-1：生成脚本不再并入 GB2312 一级
            "tier-swap": ("genfont",
                          "        parts.append(gb2312_level1())",
                          "        pass"),
            # B-2：伽马回到自带的 0.4
            "gamma-split": ("uifont",
                            "        s_cover[i] = ui_gray_lut_map((uint8_t)i);",
                            "        s_cover[i] = (uint8_t)lroundf(255.f * powf((float)i / 255.f, 0.4f));"),
            # B-3：释义页入口不再剥离
            "strip-off": ("ai",
                          "    const int stripped = strip_decorative(s_session.def);\n    if (stripped) ESP_LOGI(TAG, \"ai text: stripped %d decorative\", stripped);\n    s_session.def_len = strlen(s_session.def);\n    if (source) {",
                          "    s_session.def_len = strlen(s_session.def);\n    if (source) {"),
            # B-4：短路失效
            "absent-clear": ("ttf",
                             "    if (absent_test(codepoint)) { ++s_absent_hits; return false; }",
                             "    if (false) { ++s_absent_hits; return false; }"),
            # B-5：代次不再递增
            "gen-frozen": ("ttf",
                           "static void generation_bump(void) {\n    ++s_generation;\n    absent_clear_all();\n}",
                           "static void generation_bump(void) {\n}"),
            # B-6：scale 移回循环外（量宽与绘制分链）
            "chain-split": ("ttf",
                            "            width += (int)lroundf(advance * face_scale(pick.face, pixel_height));",
                            "            width += (int)lroundf(advance * stbtt_ScaleForPixelHeight(&font_info, (float)pixel_height));"),
            # C：后缀错，日期不动 → 只红 C1
            "ver-stale": ("cmake",
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe62c")'),
            # C：日期退到 22 → 只红 C2
            "id-collide": ("cmake",
                           'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                           'set(PROJECT_VER "0.3.9-pico26.12.22-probe64")'),
        }
        if args.mutate in m:
            k, old, new = m[args.mutate]
            n = d[k].count(old)
            if n != 1:
                print("MUTATION TARGET %s: %d hits (need exactly 1)" % (args.mutate, n))
                return 2
            d[k] = d[k].replace(old, new, 1)

    run_all(d)
    for cid, desc, ok in results:
        print(("%s %s %s" % ("PASS" if ok else "FAIL", cid, desc)))
    bad = [r for r in results if not r[2]]
    print("\nJUDGEMENT: 63 %d checks, %d failed%s" %
          (len(results), len(bad), "" if not bad else " -> " + ", ".join(r[0] for r in bad)))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
