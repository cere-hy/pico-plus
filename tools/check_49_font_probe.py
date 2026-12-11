#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""49 批 · 字体链路观测件结构牙。

只验证「观测点确实挂在正确的位置、且没有改变执行路径」：
  1. 四个桶（rasterize / fio / fault / cache）的字段与格式串齐全；
  2. 每个计数都落在 bench_on 窗口内（窗口外零开销）；
  3. prep / render / bionic 三向归因分开；
  4. 刷新模式取证在 display 的真实刷新出口上；
  5. 观测代码不含分配、不吞掉原有调用（零行为改动）。

变异模式用于证明判据有鉴别力：每次只应精确红一条。
用法：
  python3 tools/check_49_font_probe.py
  python3 tools/check_49_font_probe.py --mutate=drop-sd-bucket
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
HDR = ROOT / "main/font/ttf_font.h"
TTF = ROOT / "main/font/ttf_font.c"
BOOK = ROOT / "main/apps/app_book.c"
DISP = ROOT / "main/display.c"

results = []


def check(cid, desc, cond):
    results.append((cid, desc, bool(cond)))


def one_line(text):
    return re.sub(r"\s+", " ", text)


def load():
    return {
        "h": HDR.read_text(encoding="utf-8"),
        "c": TTF.read_text(encoding="utf-8"),
        "b": BOOK.read_text(encoding="utf-8"),
        "d": DISP.read_text(encoding="utf-8"),
    }


def mutate(src, name):
    """在内存里做定点破坏，落盘文件不动。"""
    c = src["c"]
    d = src["d"]
    if name == "drop-sd-bucket":
        c = c.replace("bench.raster_sd_us += sd;", "/* mutated */", 1)
    elif name == "drop-blk-hit":
        c = c.replace("if (bench_on) bench.blk_hit++;", "/* mutated */", 1)
    elif name == "drop-refresh-mode":
        d = d.replace('"refresh: mode=%s area=', '"mutated area=', 1)
    elif name == "merge-bionic-bucket":
        c = c.replace("if (s_bold_now) bench.raster_by_bionic++;", "/* mutated */", 1)
    else:
        raise SystemExit("unknown mutation: " + name)
    return {"h": src["h"], "c": c, "b": src["b"], "d": d}


def run(src):
    h, c, b, d = src["h"], src["c"], src["b"], src["d"]
    hc = one_line(h)
    cc = one_line(c)
    bc = one_line(b)
    dc = one_line(d)

    # ── 1. 字段齐全 ────────────────────────────────────────────────
    fields = [
        "raster_calls", "raster_sd_us", "raster_ft_us", "raster_alloc_us",
        "raster_stroke_us", "fio_calls", "fio_map_calls", "fio_sd_calls",
        "fio_bytes", "fio_sd_bytes", "fio_sd_us", "fio_mem_us",
        "blk_hit", "blk_miss", "cache_store", "cache_evict", "cache_drop",
        "fault_gid0", "fault_arena", "fault_raster",
        "raster_by_prep", "raster_by_render", "raster_by_bionic",
        "mem_internal_min_kb", "mem_psram_largest_kb",
    ]
    missing = [f for f in fields if f not in hc]
    check("49a", "统计结构含四桶 25 个观测字段", not missing)

    # ── 2. 三段计时真的拆开（不是只加一个总数）────────────────────
    check("49b", "rasterize 三桶拆分：sd 来自 fio 增量、ft 扣掉 sd/分配/描边",
          "bench.raster_sd_us += sd;" in cc
          and "bench.raster_ft_us += ft;" in cc
          and "int64_t ft = dt - sd - s_probe_alloc_us - s_probe_stroke_us;" in cc)
    check("49b2", "rasterize 总时长取样在包装层、原函数改名为 _body（控制流不变）",
          "rasterize_glyph_body" in cc
          and "if (!bench_on) return rasterize_glyph_body(codepoint, pixel_height);" in cc)

    # ── 3. fio 拆分：SD 与 memcpy 分账 ────────────────────────────
    check("49c", "fio 拆分：SD read 与 map/blk memcpy 分账",
          "bench.fio_sd_us += dt;" in cc and "bench.fio_mem_us += esp_timer_get_time() - t0;" in cc)
    check("49c2", "块命中/未命中分别计数（4KB 槽）",
          "if (bench_on) bench.blk_hit++;" in cc and "bench.blk_miss++;" in cc)
    check("49c3", "每次文件读入口都计数（含命中的调用次数）",
          "bench.fio_calls++;" in cc)

    # ── 4. 归因：face/arena/raster + prep/render/bionic ───────────
    check("49d", "归因桶：face(gid0)/arena/raster 三路",
          "bench.fault_arena++;" in cc and "bench.fault_raster++;" in cc
          and "if (entry == NULL) bench.fault_gid0++;" in cc)
    check("49d2", "prep / render 分相位，bionic 单独一桶",
          "TTF_PROBE_PHASE_PREP" in cc
          and "if (s_probe_phase == TTF_PROBE_PHASE_PREP) bench.raster_by_prep++;" in cc
          and "if (s_bold_now) bench.raster_by_bionic++;" in cc)
    check("49d3", "bionic 标记在查表前逐字落下（三处绘制循环）",
          cc.count("probe_note_bold(bold);") == 3)

    # ── 5. 缓存健康 ──────────────────────────────────────────────
    check("49e", "缓存健康：store/evict/drop 三处计数 + 占用率读数",
          "bench.cache_store++;" in cc and "bench.cache_evict++;" in cc
          and "bench.cache_drop += (uint32_t)n;" in cc
          and "occ=%uK/%uK" in cc)

    # ── 6. 输出格式串（strings 内证的对象）───────────────────────
    for cid, token in [
        ("49f", "rasterize=%lldus sd=%lldus ft=%lldus"),
        ("49f2", "fio: map=%lldus sd=%lldus calls=%u sd_calls=%u"),
        ("49f3", "fault: face=%u arena=%u raster=%u; by=prep:%u/render:%u/bionic:%u"),
        ("49f4", "cache: store=%u hit=%u evict=%u drop=%u occ=%uK/%uK"),
    ]:
        check(cid, "输出格式串在位：" + token.split("=")[0], token in cc)

    # ── 7. 刷新模式取证挂在真实刷新出口 ──────────────────────────
    check("49g", "display 四个刷新出口都打 mode/area/ms（GC16/GL16/DU 可判）",
          dc.count("refresh_log(") >= 5
          and "refresh: mode=%s area=%d,%d,%d,%d full=%d ms=%lld seq=%u" in dc
          and '"GC16"' in dc and '"GL16"' in dc and '"DU"' in dc)

    # ── 8. 接线：阅读路径两相位 ──────────────────────────────────
    check("49h", "书页前台绘制开窗（RENDER）并在锁外打印",
          "ttf_probe_begin(TTF_PROBE_PHASE_RENDER);" in bc
          and 'ttf_probe_log(&probe, "paint");' in bc)
    check("49h2", "预排线程单独开窗（PREP），prep/render 不混账",
          "ttf_probe_begin(TTF_PROBE_PHASE_PREP);" in bc
          and 'ttf_probe_log(&prep_probe, "prep");' in bc)

    # ── 9. 零行为改动：不新增分配、原有调用不丢 ─────────────────
    probe_fn = cc[cc.index("void ttf_probe_log("):cc.index("void ttf_probe_dump(")]
    check("49i", "观测输出函数不含分配（零内存行为改动）",
          "malloc(" not in probe_fn and "calloc(" not in probe_fn and "heap_caps" not in probe_fn)
    check("49i2", "原有栅格化调用仍在（MakeGlyphBitmap / GetGlyphBitmapBox 各一次）",
          cc.count("stbtt_MakeGlyphBitmap(") == 1 and cc.count("stbtt_GetGlyphBitmapBox(") == 1)
    check("49i3", "内存哨兵只在目标平台采样（host 编译零新增依赖）",
          "#ifdef ESP_PLATFORM" in cc and "heap_caps_get_minimum_free_size" in cc)

    # ── 10. 静默：空闲窗口不刷屏 ────────────────────────────────
    check("49j", "空窗口自动静默（无取字且无缓存动作时直接关窗）",
          "bench.raster_calls == 0 && bench.fio_calls == 0 && bench.cache_drop == 0" in cc)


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
        print("JUDGEMENT: 49 %d checks, %d failed (mutation=%s)"
              % (len(results), len(fails), args.mutate))
    else:
        print("JUDGEMENT: 49 %d checks, %d failed" % (len(results), len(fails)))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
