#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""62 批 · 视口优先解码 + 增量推屏 + 封面页打包 的结构牙。

本批的排案原则写在批头：**这个 CPU 秒 / IO 秒花在用户正看着的那一屏上吗？**
四组判据各咬一件已经量过的事故：

  A  9 张串行解码 ~16 s，而「整组就绪才推屏」让这 16 s 屏幕一格不动
      → 单格门控 + 局部刷 + 视口队列 + 丢弃计数。
  B  热态 9 次 FAT 事务 → 一页一个打包文件，头校验不全即整页拒绝。
  C  撤回「开机预热 18 张」，只保留首页空闲把**已落卡**散件合成打包。
  D  失败格永久占位 / 死代码 / bootbb 988 行占串口。
  E  版本 probe62 / 身份码 140 不撞码。

变异每次只应精确红一条。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOK = ROOT / "main/apps/app_book.c"
COVER = ROOT / "main/book/book_cover.c"
COVERH = ROOT / "main/book/book_cover.h"
JOBS = ROOT / "main/book/book_cover_jobs.c"
JOBSH = ROOT / "main/book/book_cover_jobs.h"
BOOTBB = ROOT / "components/pico_heapdiag/pico_bootbb.c"
CONTENT = ROOT / "main/apps/app_content_open.h"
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
        "cover": COVER.read_text(encoding="utf-8"),
        "coverh": COVERH.read_text(encoding="utf-8"),
        "jobs": JOBS.read_text(encoding="utf-8"),
        "jobsh": JOBSH.read_text(encoding="utf-8"),
        "bootbb": BOOTBB.read_text(encoding="utf-8"),
        "content": CONTENT.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, cover, coverh, jobs, jobsh, bootbb, content, loop, cmake = (
        d["book"], d["cover"], d["coverh"], d["jobs"], d["jobsh"], d["bootbb"],
        d["content"], d["loop"], d["cmake"])
    ready = body(book, "static bool shelf_cover_row_ready(int row) {",
                 "static unsigned shelf_cover_ready_mask(void) {")
    reveal = body(book, "static unsigned shelf_cover_reveal_mask(void) {", "static void shelf_pack_identities")
    covs = body(book, "static void prepare_covers(app_ctx_t* ctx) {", "void app_book_pack_idle_tick(")
    batch = body(book, "static unsigned prepare_cover_batch(app_ctx_t *ctx,bool cache_only) {",
                 "// 62 B：一页 9 格的键与身份")
    packread = body(cover, "bool book_cover_pack_read(unsigned page, unsigned count,", "bool book_cover_pack_write")
    packwrite = body(cover, "bool book_cover_pack_write(unsigned page, unsigned count,", "static bool file_frame")
    worker = body(jobs, "static void worker(void *unused) {", "static void start_worker(void) {")
    idle = body(book, "void app_book_pack_idle_tick(int64_t now_ms, bool input_busy) {",
                "// 首帧短暂汇合TF缓存命中")

    # ---- A 视口解码 + 增量推屏 ----
    check("62A1", "门控拆成单格：row_ready 按格判 pending/缓存，整组门控不再存在",
          "static bool shelf_cover_row_ready(int row)" in ready and
          "if (s_cover_pending_mask & (1u << row)) return false;" in ready and
          "if (app_settings_main_fast_refresh()) return fast_cover_matches(row, shelf_cover_image(row));" in ready and
          "const bool artwork = shelf_cover_row_ready(row);" in book and
          "static bool shelf_cover_frame_ready(void)" not in book)
    check("62A2", "脏位只兑现已就绪的格：reveal_mask 与整页重绘都按 ready 掩码裁剪",
          "return s_cover_dirty_mask & shelf_cover_ready_mask();" in book and
          "static unsigned shelf_cover_ready_mask(void)" in book and
          "if (redraw==APP_REDRAW_PAGE || redraw==APP_REDRAW_FULL) s_cover_dirty_mask &= ~shelf_cover_ready_mask();" in book)
    check("62A3", "视口队列：换页先数丢弃再换代次，落 cover jobs: dropped N",
          "const unsigned dropped = book_cover_jobs_drop_queued();" in covs and
          'ESP_LOGI(TAG, "cover jobs: dropped %u", dropped);' in covs and
          "unsigned book_cover_jobs_drop_queued(void) {" in jobs and
          "if (s_jobs[i].state != QUEUED) continue;" in jobs)
    check("62A4", "仍单 worker、优先级 1、每张让 tick；没有第二个解码任务",
          jobs.count('xTaskCreate(worker,"covers",12288,NULL,1,&task)') == 1 and
          jobs.count('xTaskCreate(') == 1 and
          "free(job.result.pixels);free(job.automatic);++handled;vTaskDelay(1);" in worker)

    # ---- B 封面页打包 ----
    check("62B1", "热态一次读整页：pack_read 先试，命中即 9 格到位且落 hits=9",
          "if (s_pack_state == 0 && !shelf_pack_load(ctx->leaf * rows, rows)) s_pack_state = 3;" in covs and
          "if (!book_cover_pack_read((unsigned)(base / rows), (unsigned)rows, paths, titles, authors," in book and
          'ESP_LOGI(TAG, "shelf page pack: read bytes=%u hits=%d", bytes, rows);' in book and
          "    s_pack_state = 1;\n" in book)
    check("62B2", "打包缺失即重建：9 格全齐后写一次并落 rebuilt",
          "if (!s_cover_pending_mask && s_pack_state == 3 && s_view == SHELF) shelf_pack_save();" in book and
          "if (book_cover_pack_write((unsigned)(base / rows), (unsigned)rows, paths, titles, authors," in book and
          'ESP_LOGI(TAG, "shelf page pack: rebuilt bytes=%u hits=%d", bytes, rows);' in book)
    check("62B3", "整页身份校验：magic/schema/page/count/bytes/几何 + 逐行 memcmp + page_tag + 像素校验和",
          "head.magic == COVER_PACK_MAGIC && head.schema == COVER_PACK_SCHEMA &&" in packread and
          "head.page == page && head.count == count &&" in packread and
          "head.bytes == bytes && head.stride == stride && head.height == height;" in packread and
          "memcmp(&head.row[i], &rows[i], sizeof(fast_cover_header_t)) != 0" in packread and
          "good = good && tag == head.page_tag;" in packread and
          "fast_cover_checksum(bits, bytes) != head.row[i].checksum" in packread and
          "if (!slots[i].bits || rows[i].stride != stride || rows[i].height != height) return false;" in packwrite)

    # ---- C 首页空闲建包（撤回全局预热） ----
    check("62C1", "首页空闲 5 s 才建包，一格一拍，任意输入即取消",
          "void app_book_pack_idle_tick(int64_t now_ms, bool input_busy) {" in idle and
          "if (now_ms - s_pack_idle_since < 5000) return;" in idle and
          'ESP_LOGI(TAG, "shelf page pack: idle build page=%d rows=%d", s_pack_idle_page, rows);' in idle and
          'ESP_LOGI(TAG, "shelf page pack: idle build cancelled at slot=%d", s_pack_idle_row);' in idle and
          "app_book_pack_idle_tick(ctx.now_ms, pack_idle_busy);" in loop and
          "const bool pack_idle_busy = app_index_of(current) != 0 || ctx.pressed || ctx.released ||" in loop and
          "void app_book_pack_idle_tick(int64_t now_ms, bool input_busy);" in content)

    # ---- D 三项收口 ----
    check("62D1", "失败格带重试计数（同页最多 2 次），重投前复位槽位并落 retry 行",
          "if (s_cover_retry[row] >= 2) continue;" in covs and
          "book_cover_jobs_retry_slot((unsigned)row);" in covs and
          'ESP_LOGW(TAG, "cover retry slot=%d n=%u path=%s", row,' in covs and
          "void book_cover_jobs_retry_slot(unsigned slot) {" in jobs and
          "s_jobs[slot].state != RUNNING" in jobs)
    check("62D2", "死代码 load_shelf_cover_fast / save_shelf_cover_fast 已删，工程内零定义",
          "static bool load_shelf_cover_fast" not in book and
          "static void save_shelf_cover_fast" not in book)
    check("62D3", "bootbb 采样 60 s 封口并落 stopped 行，心跳随之静音",
          "if (esp_timer_get_time() - s_t0 >= PICO_BOOTBB_STOP_US) {" in bootbb and
          'ESP_LOGW(TAG, "bootbb: stopped at t=%u ms (%u pts, %u notes)",' in bootbb and
          "if (!s_stopped && now_ms - s_hb_ms >= PICO_BOOTBB_HB_MS) {" in bootbb)

    # ---- E 版本/身份码 ----
    check("62E1", "版本 probe62 或更新（62b 沿用本线）",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.\d+\.\d+-probe62b?"\)', cmake) is not None and
          "minor * 10 + patch" in loop)
    m = re.search(r'pico26\.(\d+)\.(\d+)-', cmake)
    ident = (int(m.group(1)) * 10 + int(m.group(2))) if m else 0
    check("62E2", "身份码 ≥140（12*10+20 起，不与 131–139 撞码）",
          ident >= 140 and ident not in range(131, 140))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "gate-revert": ("book",
                            "    return s_cover_dirty_mask & shelf_cover_ready_mask();\n",
                            "    return s_cover_pending_mask == 0 ? s_cover_dirty_mask : 0;\n"),
            "viewport-eager": ("book",
                               "        const unsigned dropped = book_cover_jobs_drop_queued();\n",
                               "        const unsigned dropped = 0;\n"),
            "pack-skip": ("book",
                          "    s_pack_state = 1;\n",
                          "    s_pack_state = 3;\n"),
            "pack-magic": ("cover",
                           "        head.magic == COVER_PACK_MAGIC && head.schema == COVER_PACK_SCHEMA &&\n",
                           "        true &&\n"),
            "retry-zero": ("book",
                           "            if (s_cover_retry[row] >= 2) continue;\n",
                           "            if (true) continue;\n"),
            "deadcode-restore": ("book",
                                 "static bool shelf_pack_load(int base, int rows);\n",
                                 "static bool load_shelf_cover_fast(int row,int index){return false;}\n"
                                 "static bool shelf_pack_load(int base, int rows);\n"),
            "ver-stale": ("cmake",
                          'set(PROJECT_VER "0.3.9-pico26.12.21-probe62b")',
                          'set(PROJECT_VER "0.3.9-pico26.12.20-probe61")'),
            "id-collide": ("cmake",
                           'set(PROJECT_VER "0.3.9-pico26.12.21-probe62b")',
                           'set(PROJECT_VER "0.3.9-pico26.12.18-probe62b")'),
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
    print("\nJUDGEMENT: 62 %d checks, %d failed%s" %
          (len(results), len(bad), (" (mutate=%s)" % args.mutate) if args.mutate else ""))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
