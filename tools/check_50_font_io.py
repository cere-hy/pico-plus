#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""50 批 · 字形 IO 优化件结构牙。

只验证三件事，不验性能（性能要真机）：
  1. 量具按相位分账、只认开窗任务（49 批混样的根因已消除）；
  2. 块缓存 96 槽、只在 PSRAM 上分配、按最大连续块降档、绝不回落内部堆；
  3. 预热只排队缺块（已在块缓存的跳过），收集上限够覆盖一页。

变异模式用于证明判据有鉴别力：每次只应精确红一条。
用法：
  python3 tools/check_50_font_io.py
  python3 tools/check_50_font_io.py --mutate=shrink-slots
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TTF = ROOT / "main/font/ttf_font.c"
HDR = ROOT / "main/font/ttf_font.h"

results = []


def check(cid, desc, cond):
    results.append((cid, desc, bool(cond)))


def one_line(text):
    return re.sub(r"\s+", " ", text)


def load():
    return {"c": TTF.read_text(encoding="utf-8"), "h": HDR.read_text(encoding="utf-8")}


def mutate(src, name):
    c = src["c"]
    if name == "merge-phases":
        c = c.replace("static ttf_bench_stats_t s_bench[2];",
                      "static ttf_bench_stats_t s_bench[1];", 1)
        c = c.replace("#define bench (s_bench[probe_slot() == TTF_PROBE_PHASE_PREP ? TTF_PROBE_PHASE_PREP : TTF_PROBE_PHASE_RENDER])",
                      "#define bench (s_bench[0])", 1)
    elif name == "drop-owner":
        c = c.replace("if (s_phase_owner[TTF_PROBE_PHASE_RENDER] == me) return TTF_PROBE_PHASE_RENDER;",
                      "if (true) return TTF_PROBE_PHASE_RENDER;", 1)
    elif name == "shrink-slots":
        c = c.replace("#define TTF_IO_SLOTS 96", "#define TTF_IO_SLOTS 32", 1)
    elif name == "internal-fallback":
        c = c.replace("uint8_t* p = heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);",
                      "uint8_t* p = heap_caps_malloc(need, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);", 1)
    elif name == "drop-prewarm-probe":
        c = c.replace(
            "if (io_find(goff & ~(uint32_t)(TTF_IO_BLOCK - 1)) < 0) {",
            "if (true) {", 1)
    else:
        raise SystemExit("unknown mutation: " + name)
    return {"c": c, "h": src["h"]}


def run(src):
    c = one_line(src["c"])

    # ── 1. 量具：每相位一份 + 属主校验 ────────────────────────────
    check("50a", "bench 按相位两份（prep/paint 不再互相清零）",
          "static ttf_bench_stats_t s_bench[2];" in c
          and "s_bench[probe_slot() == TTF_PROBE_PHASE_PREP ? TTF_PROBE_PHASE_PREP : TTF_PROBE_PHASE_RENDER]" in c)
    check("50a2", "只有开窗任务能记账；相位按任务反查，不靠全局相位变量",
          "static TaskHandle_t s_phase_owner[2];" in c
          and "static inline int probe_slot(void)" in c
          and "#define bench_on (probe_slot() >= 0)" in c
          and c.count("s_phase_owner[TTF_PROBE_PHASE_") >= 2)
    check("50a3", "开窗/关窗成对置位与清位（owner 不残留）",
          "static void probe_open(int phase)" in c
          and "s_phase_owner[slot] = xTaskGetCurrentTaskHandle();" in c
          and c.count("s_phase_owner[slot] = NULL;") >= 2)

    # ── 2. 块缓存：96 槽、只在 PSRAM、按最大块降档 ────────────────
    check("50b", "块槽 96（32 装不下单页 20~90 字，49 批自淘汰的根因）",
          "#define TTF_IO_SLOTS 96" in c)
    check("50b2", "预取/收集上限同步放大（RUN 16 / PREFETCH 160 / GATHER 160）",
          "#define TTF_IO_RUN_MAX 16" in c
          and "#define TTF_PREFETCH_MAX 160" in c
          and "#define TTF_GATHER_MAX 160" in c)
    check("50c", "块缓存分配前查 PSRAM 最大连续块（留 256KB 余量）",
          "heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)" in c
          and "TTF_IO_PSRAM_RESERVE" in c
          and "largest < need + TTF_IO_PSRAM_RESERVE" in c)
    io_fn = c[c.index("static bool io_alloc_slots(int n)"):c.index("static bool io_ensure(void)")]
    check("50c2", "块缓存只从 PSRAM 分配，内部堆零触碰",
          "heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)" in io_fn
          and "MALLOC_CAP_INTERNAL" not in io_fn)
    check("50c3", "拿不到就 96→64→32 降档，不建也不借内部堆",
          "static const int steps[] = { TTF_IO_SLOTS, 64, 32 };" in c
          and "if (!ok) return false;" in c)
    check("50c4", "槽遍历用实际分配数（防越界写到未分配槽）",
          "int n = io_slots ? io_slots : TTF_IO_SLOTS;" in c
          and c.count("int n = io_slots ? io_slots : TTF_IO_SLOTS;") >= 2)

    # ── 3. 预热：只排缺块、覆盖整页 ──────────────────────────────
    check("50d", "预热前查块缓存，已驻留的块不进 touch 队列（队列不再被重复块占满）",
          "if (io_find(goff & ~(uint32_t)(TTF_IO_BLOCK - 1)) < 0) {" in c
          and "io_touch(goff, file_glyph_len(gid));" in c)
    check("50d2", "预热仍走 io_flush_touches 的排序合并（连续块一次读）",
          "qsort(touch_blocks, (size_t)touch_n" in c
          and "io_load_run(touch_blocks[i], j - i);" in c)

    # ── 4. 零行为改动：原有栅格化/绘制调用不动 ───────────────────
    check("50e", "栅格化与位图调用各一次（优化没改绘制路径）",
          c.count("stbtt_MakeGlyphBitmap(") == 1
          and c.count("stbtt_GetGlyphBitmapBox(") == 1)
    check("50e2", "块读仍走 file_read_at（未绕过既有 IO 层）",
          "static bool file_read_at(uint32_t offset, void* dst, size_t n)" in c)

    # ── 5. 逻辑自洽：窗口关闭后不再改写快照 ───────────────────────
    check("50f", "关窗即清 owner（不会留下能继续写的半开窗）",
          c.count("s_phase_owner[slot] = NULL;") >= 2)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default=None)
    args = ap.parse_args()

    src = load()
    if args.mutate:
        src = mutate(src, args.mutate)
    run(src)

    fails = [r for r in results if not r[2]]
    for cid, desc, ok in results:
        print(("PASS " if ok else "FAIL ") + cid + " " + desc)
    print()
    if args.mutate:
        print("JUDGEMENT: 50 %d checks, %d failed (mutation=%s)"
              % (len(results), len(fails), args.mutate))
    else:
        print("JUDGEMENT: 50 %d checks, %d failed" % (len(results), len(fails)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
