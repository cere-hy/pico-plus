#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""63c 批 · 正文引擎缺字回退 + USB 冷启动 NO_MEM 让渡 的结构牙。

两件事同批出件：

  A  62c 在 boot 早期**永久**预占 4096 B MALLOC_CAP_DMA（无释放路径）。USB 读卡
     另起一条 sdmmc host，TinyUSB/MSC 也要同一片内部 DMA；31496.jpg 的冷启动
     `ESP_ERR_NO_MEM` 就是这块预占不还。修法是让渡：进 USB 前 release、退出后
     restore，62c 的 229 条 err=0x101 不许回归（预占本体一个字不改）。
  B  USB 启动链不许黑盒：三段式内存行（internal free/largest、dma largest）≥3 处，
     失败步必须落「函数 + ret + 可知的申请量」。
  C  USB 独占期挂起封面派发（只关闸门，队列与代次不动），退出即恢复。
  D  正文（book_layout）只走 ttf_draw_text_px*，没有翻译页的逐字回退；英文字体开
     中文书整页 tofu。引擎层常驻 builtin 回退 face，取字形 / 量宽 / advance 三处
     同源，中文走矢量（不糊），翻译页 `ui_text_reader` 一行不改。
  E  probe63c / 身份码 145。

变异 11 条各红一条。A3（dma floor ≥8192、err=0x101=0、9 张封面）与 B2/C1 的
上机语义由现场日志实证，本脚本钉死它们成立所必需的结构前提。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SD = ROOT / "components/read_pico/read_pico_sd.c"
SDH = ROOT / "components/read_pico/include/read_pico_sd.h"
USB = ROOT / "main/apps/usb_storage.c"
JOBS = ROOT / "main/book/book_cover_jobs.c"
JOBSH = ROOT / "main/book/book_cover_jobs.h"
TTF = ROOT / "main/font/ttf_font.c"
TTFH = ROOT / "main/font/ttf_font.h"
MAIN = ROOT / "main/app_main.c"
BOOK = ROOT / "main/apps/app_book.c"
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
        "sd": SD.read_text(encoding="utf-8"),
        "sdh": SDH.read_text(encoding="utf-8"),
        "usb": USB.read_text(encoding="utf-8"),
        "jobs": JOBS.read_text(encoding="utf-8"),
        "jobsh": JOBSH.read_text(encoding="utf-8"),
        "ttf": TTF.read_text(encoding="utf-8"),
        "ttfh": TTFH.read_text(encoding="utf-8"),
        "main": MAIN.read_text(encoding="utf-8"),
        "book": BOOK.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
    }


def run_all(d):
    sd, sdh, usb = d["sd"], d["sdh"], d["usb"]
    jobs, jobsh = d["jobs"], d["jobsh"]
    ttf, ttfh = d["ttf"], d["ttfh"]
    main, book, loop, cmake = d["main"], d["book"], d["loop"], d["cmake"]

    release = body(sd, "bool read_pico_sd_release_dma(void) {", "bool read_pico_sd_restore_dma(void) {")
    restore = body(sd, "bool read_pico_sd_restore_dma(void) {", "// 26.9.23 S24：urge")
    reserve = body(sd, "void read_pico_sd_reserve_dma(void) {", "/* ---- 63c A")
    mount = body(sd, "static esp_err_t mount_card(bool format_if_failed) {", "uint32_t read_pico_sd_mount_epoch(void) {")
    restore_local = body(usb, "static void restore_local(void) {", "esp_err_t usb_storage_start(void) {")
    start = body(usb, "esp_err_t usb_storage_start(void) {", "esp_err_t usb_storage_stop(void) {")
    worker = body(jobs, "static void worker(void *unused) {", "static void start_worker(void) {")
    spawn = body(jobs, "static void start_worker(void) {", "void book_cover_jobs_usb_hold(bool on) {")
    hold = body(jobs, "void book_cover_jobs_usb_hold(bool on) {", "unsigned book_cover_jobs_begin(void) {")
    raster = body(ttf, "static glyph_entry_t* rasterize_glyph_body(uint32_t codepoint, int pixel_height) {", "static const glyph_entry_t* get_glyph(")
    measure = body(ttf, "static int measure_width(int pixel_height, const char* text) {", "// 单码位前进宽度")
    advance = body(ttf, "int ttf_codepoint_advance_px(int pixel_height, uint32_t codepoint) {", "/* ---- 63 批：缺字短路集")
    kern = body(ttf, "int ttf_kern_px(int pixel_height, uint32_t left_cp, uint32_t right_cp) {", "static int measure_width(")
    covered = body(ttf, "bool ttf_codepoint_covered(uint32_t codepoint) {", "// 这两个查询问的是")

    # ---- A：DMA 预占让渡 ----
    check("63cA1", "release/restore 导出，成功/失败日志齐（yield ok / restore ok|failed）",
          "bool read_pico_sd_release_dma(void);" in sdh and
          "bool read_pico_sd_restore_dma(void);" in sdh and
          '"dma yield: ok bytes=%u dma_largest=%u"' in release and
          '"dma yield: refused (card still mounted)"' in release and
          '"dma restore: ok bytes=%u dma_largest=%u"' in restore and
          '"dma restore: failed largest=%u"' in restore)

    check("63cA2", "USB 进入：release 在 sync 之后、host_init 之前；退出：restore 在 remount 之前；释放置空、挂载仍接管",
          "read_pico_sd_sync()" in start and
          "read_pico_sd_release_dma();" in start and
          start.find("read_pico_sd_sync()") < start.find("read_pico_sd_release_dma();") <
          start.find('usb_step("sdmmc_host_init"') and
          "free(s_dma_reserve);" in release and "s_dma_reserve = NULL;" in release and
          "heap_caps_aligned_alloc(64, SD_DMA_RESERVE_BYTES, MALLOC_CAP_DMA)" in restore and
          "host.dma_aligned_buffer = s_dma_reserve;" in mount and
          restore_local.find("read_pico_sd_restore_dma();") < restore_local.find("read_pico_sd_remount();"))

    check("63cA3", "62c 主场不回归：4096/64 对齐预占本体、boot 早期时机、worker 8192 栈均未改",
          "#define SD_DMA_RESERVE_BYTES 4096u" in sd and
          "heap_caps_aligned_alloc(64, SD_DMA_RESERVE_BYTES, MALLOC_CAP_DMA)" in reserve and
          '"dma reserve: ok bytes=%u ptr=%p"' in reserve and
          "read_pico_sd_reserve_dma();" in main and
          main.find("read_pico_sd_reserve_dma();") < main.find("read_pico_init(&hw)") and
          'xTaskCreate(worker,"covers",8192' in jobs)

    check("63cA4", "restore 失败不阻塞：无重试循环，调用点只调一次、不吞启动",
          "read_pico_sd_restore_dma();" in restore_local and
          "while" not in restore_local and "for (" not in restore_local and
          "while" not in restore and "for (" not in restore)

    # ---- B：USB 启动链逐行 ----
    check("63cB1", "三段式内存行 ≥3 处（internal free/largest + dma largest）",
          '"mem[%s]: internal free=%u largest=%u dma largest=%u"' in usb and
          usb.count('usb_mem("') >= 3 and
          "heap_caps_get_largest_free_block(MALLOC_CAP_DMA)" in usb)

    check("63cB2", "失败步精确到函数与 ret 码（need 可知则带字节数），六步全部入闸",
          '"usb init: failed step=%s ret=0x%x need=%u"' in usb and
          '"usb init: failed step=%s ret=0x%x need=?"' in usb and
          all(('usb_step("%s"' % s) in start for s in (
              "sdmmc_host_init", "sdmmc_host_init_slot", "card_alloc",
              "sdmmc_card_init", "msc_driver", "msc_storage", "tusb_install")) and
          "usb_step(\"card_alloc\", ESP_ERR_NO_MEM, (unsigned)sizeof(*s_card))" in start)

    # ---- C：封面任务挂起/恢复 ----
    check("63cC1", "USB 独占期挂起派发、退出恢复（suspend/resume 各一行，worker 重新拉起）",
          "void book_cover_jobs_usb_hold(bool on);" in jobsh and
          '"usb suspend: covers"' in hold and '"usb resume: covers"' in hold and
          "start_worker();" in hold and
          "!s_usb_hold" in spawn and worker.count("!s_usb_hold") >= 2 and
          "book_cover_jobs_usb_hold(true);" in start and
          start.find("book_cover_jobs_usb_hold(true);") < start.find("read_pico_sd_sync()") and
          "book_cover_jobs_usb_hold(false);" in restore_local and
          restore_local.find("read_pico_sd_remount();") < restore_local.find("book_cover_jobs_usb_hold(false);"))

    # ---- D：正文引擎缺字回退 ----
    check("63cD1", "回退 face 常驻，且栅格化/量宽/左 bearing 三处都走 face_pick",
          "font fallback face ready" in ttf and
          "static face_pick_t face_pick(uint32_t codepoint) {" in ttf and
          "face_pick(codepoint)" in raster and "face_pick(cp)" in measure and
          "face_pick(cp)" in body(ttf, "int ttf_text_left_bearing_px(", "// 线性抗锯齿的中间灰"))

    check("63cD2", "回退字形 advance 非零且与量宽同源；advance API 的 0 契约原样保留（翻译页）",
          "stbtt_GetGlyphHMetrics(face, gid, &advance, &lsb);" in raster and
          "entry->advance_x = (int16_t)lroundf(advance * scale);" in raster and
          "face_scale(pick.face, pixel_height)" in measure and
          "if (gid == 0) return 0; // .notdef：视为未覆盖" in advance and
          "face_pick" not in advance)

    check("63cD3", "kern 只认当前 face 的 gid（回退字形 gid=0 → 0 字距），不用回退 face 查表",
          "stbtt_FindGlyphIndex(&font_info, (int)left_cp)" in kern and
          "stbtt_FindGlyphIndex(&font_info, (int)right_cp)" in kern and
          "face_pick" not in kern and "s_fb_" not in kern)

    check("63cD4", "回退走 builtin 矢量轮廓，不进点阵（rasterize 无 ui_font/ui_hanzi，回退跳过工作字形区）",
          "ui_font" not in raster and "ui_hanzi" not in raster and
          "if (pick.fallback) {" in raster and
          "} else if (!pack_glyph_tree(gid)) {" in raster and
          "stbtt_MakeGlyphBitmap(\n            face," in raster)

    check("63cD5", "缺字集只记当前 face，回退不污染 absent（covered 不用 face_pick）",
          "stbtt_FindGlyphIndex(&font_info, (int)codepoint) != 0) return true;" in covered and
          "absent_mark(codepoint);" in covered and
          "face_pick" not in covered and "s_fb_" not in covered)

    # ---- E：版本/身份码 ----
    check("63cE1", "版本后缀 probe63c（fw_tag 注释跟进 25 → 145）",
          "probe63c" in loop and "probe64" in cmake and "25" in loop and "145" in loop)
    m = re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.(\d+)\.(\d+)-probe\w*"\)', cmake)
    tag = (int(m.group(1)) * 10 + int(m.group(2))) if m else -1
    check("63cE2", "身份码 146（12*10+26），不撞 131–145", tag == 146)

    # 回退日志落到每页汇总（判读可直接看 fallback=N）
    check("63cD6", "每页汇总带 fallback 计数（font fallback glyphs=N (page)）",
          "ttf_fallback_flush" in ttfh and "ttf_fallback_flush()" in book and
          "font fallback glyphs=%u (page)" in book)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", choices=[
        "yield-skip", "restore-hang", "log-drop", "err-mask", "resume-miss",
        "single-bypass", "advance-zero", "kern-keep", "fallback-bitmap",
        "absent-fallback-miss", "ver-stale", "id-collide",
    ])
    args = ap.parse_args()
    d = load()
    if args.mutate:
        m = {
            # A：不释放预占 → USB 仍会饿死（A2 的顺序断言红）
            "yield-skip": ("usb", "    read_pico_sd_release_dma();\n", ""),
            # A：restore 失败就阻塞 → A4 红
            "restore-hang": ("usb", "    read_pico_sd_restore_dma();",
                             "    while (!read_pico_sd_restore_dma()) { }"),
            # B：三段式行的 DMA 段被删 → B1 红
            "log-drop": ("usb", ' internal free=%u largest=%u dma largest=%u"', ' internal free=%u largest=%u"'),
            # B：失败点退化成通用错误 → B2 红
            "err-mask": ("usb",
                         'ESP_LOGE(TAG, "usb init: failed step=%s ret=0x%x need=%u", name, err, need_bytes);',
                         'ESP_LOGE(TAG, "usb init: failed");'),
            # C：退出不恢复 → C1 红
            "resume-miss": ("usb",
                            "    book_cover_jobs_usb_hold(false);\n}\n\nesp_err_t usb_storage_start",
                            "    /* resume removed */\n}\n\nesp_err_t usb_storage_start"),
            # D1：量宽绕过 face_pick → 三处同源断链
            "single-bypass": ("ttf",
                              "            const face_pick_t pick = face_pick(cp);\n            int advance = 0, lsb = 0;",
                              "            const face_pick_t pick = { &font_info, stbtt_FindGlyphIndex(&font_info, (int)cp), false };\n            int advance = 0, lsb = 0;"),
            # D2：回退字形的 advance 归零 → 断行与落墨脱节
            "advance-zero": ("ttf", "entry->advance_x = (int16_t)lroundf(advance * scale);",
                             "entry->advance_x = 0;"),
            # D3：拿回退 face 的 gid 查内置 kern 表 → 凭空字距
            "kern-keep": ("ttf", "const int left_gid = stbtt_FindGlyphIndex(&font_info, (int)left_cp);",
                          "const int left_gid = stbtt_FindGlyphIndex(face_pick(left_cp).face, (int)left_cp);"),
            # D4：回退落到点阵 → 中文重新变锯齿
            "fallback-bitmap": ("ttf", "        ++s_fb_glyphs;",
                                "        ++s_fb_glyphs; (void)ui_hanzi_get(codepoint, NULL);"),
            # D5：covered 也认回退 → 翻译页被改道、absent 记账串槽
            "absent-fallback-miss": ("ttf",
                                     "if (stbtt_FindGlyphIndex(&font_info, (int)codepoint) != 0) return true;",
                                     "if (face_pick(codepoint).gid != 0) return true;"),
            # E：后缀错、日期不动 → 只红 E1
            "ver-stale": ("cmake", 'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe63")'),
            # E：日期退到 25 → 只红 E2
            "id-collide": ("cmake", 'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                           'set(PROJECT_VER "0.3.9-pico26.12.25-probe64")'),
        }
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
    print("\nJUDGEMENT: 63c %d checks, %d failed%s" %
          (len(results), len(bad), "" if not bad else " -> " + ", ".join(r[0] for r in bad)))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
