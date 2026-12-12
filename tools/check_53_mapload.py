#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""53 批 · Sidecar 瓶颈三件（真机验证件）的结构牙。

只验结构与可复现的离线行为；性能线（M1–M4）要真机日志。

四组：
  A 生成器：容量按 PSRAM 实况、每 200 字形让位、失败可诊断、任务栈在 PSRAM；
  B 映射装载：延迟分配、首屏后分片读、完成才生效、卸载前等任务退出；
  C 指纹兜底：PICO v2 样本、装载前抽验、失配弃子集；
  D 回归：副文件失败仍回落原字体，关书停生成与定时器。

变异模式每次只应精确红一条。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SUBSET_C = ROOT / "main/font/font_subset.c"
SUBSET_H = ROOT / "main/font/font_subset.h"
TTF = ROOT / "main/font/ttf_font.c"
TTF_H = ROOT / "main/font/ttf_font.h"
BOOKSIDE = ROOT / "main/book/book_sidecar.c"
BOOK = ROOT / "main/apps/app_book.c"

results = []


def check(cid, desc, cond):
    results.append((cid, desc, bool(cond)))


def load():
    return {
        "subset": SUBSET_C.read_text(encoding="utf-8"),
        "subset_h": SUBSET_H.read_text(encoding="utf-8"),
        "ttf": TTF.read_text(encoding="utf-8"),
        "ttf_h": TTF_H.read_text(encoding="utf-8"),
        "side": BOOKSIDE.read_text(encoding="utf-8"),
        "book": BOOK.read_text(encoding="utf-8"),
    }


def mutate(s, name):
    if name == "cap-guess":
        s["side"] = s["side"].replace(
            "uint32_t cap = (uint32_t)(largest / 4u * 3u);",
            "uint32_t cap = chars * 520u + 192u * 1024u;")
    elif name == "no-defer":
        s["ttf"] = s["ttf"].replace("            s_sidecar_loaded\n        );", "            false\n        );")
    elif name == "no-ready":
        s["ttf"] = s["ttf"].replace(
            "if (glyf_ready && glyf_ram != NULL && off >= glyf_ram_off", 
            "if (glyf_ram != NULL && off >= glyf_ram_off", 1)
    elif name == "no-samples":
        s["ttf"] = s["ttf"].replace("        || !sidecar_samples_ok(preferred)) {", "        ) {")
    elif name == "no-stale":
        s["ttf"] = s["ttf"].replace(
            'ESP_LOGW(TAG, "subset: fingerprint stale (%d/%d samples mismatched)", bad, n);',
            "(void)bad; (void)n;")
    elif name == "no-wait":
        s["ttf"] = s["ttf"].replace(
            "    // 装载任务正在写 glyf_ram，先让它退出再释放。\n    ttf_font_mapload_wait();\n", "")
    elif name == "no-loadpath":
        s["ttf"] = s["ttf"].replace("open(slot->f_load_path, O_RDONLY)",
                                    "open(slot->f_path, O_RDONLY)")
    elif name == "no-slice":
        s["subset"] = s["subset"].replace("if (yield != NULL && ++in_slice >= 200u) {",
                                          "if (false && yield != NULL) {")
    return s


def run(s):
    sub, subh, ttf, ttth, side, book = (s["subset"], s["subset_h"], s["ttf"],
                                        s["ttf_h"], s["side"], s["book"])

    # --- A 生成器 ---
    check("53A1", "容量不再按 chars×常数估算",
          "chars * 520u" not in side)
    check("53A2", "cap 以 PSRAM 最大连续块为基准",
          "heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM" in side)
    check("53A3", "cap 上限 5 MB、下限 1 MB",
          "cap > 5u * 1024u * 1024u" in side and "cap < 1024u * 1024u" in side)
    check("53A4", "生成器每 200 字形让位",
          "in_slice >= 200u" in sub and sub.count("in_slice >= 200u") >= 2)
    check("53A5", "让位可中止（s_stop 返回 false）",
          "if (s_stop) return false;" in side and "static bool gen_yield" in side)
    check("53A6", "失败日志带 glyphs/glyf/cap/gid",
          re.search(r'gen fail: %s \(glyphs=%u glyf=%u KB cap=%u KB gid=%u\)', side) is not None)
    check("53A7", "生成任务栈在 PSRAM",
          "xTaskCreateWithCaps(build_task" in side and "MALLOC_CAP_SPIRAM" in side
          and "vTaskDeleteWithCaps(NULL)" in side)

    check("53A8", "M4 重建标记 begin/end/fail 齐全",
          "subset rebuild begin" in side and "subset rebuild end" in side
          and "subset rebuild fail" in side)

    # --- B 映射装载 ---
    check("53B1", "映射有 defer 分支：只分配不读",
          "map: defer" in ttf and "if (defer_read)" in ttf)
    check("53B2", "副文件装载走 defer",
          re.search(r'glyf",\s*\n\s*s_sidecar_loaded\s*\n\s*\);', ttf) is not None)
    check("53B3", "io_from_map 与 covers 都只在 ready 后命中",
          ttf.count("if (glyf_ready && glyf_ram != NULL") >= 2)
    check("53B4", "装载分片 64 KB",
          "n > 65536u" in ttf or "65536" in ttf)
    check("53B5", "每片让出（vTaskDelay）",
          ttf.count("vTaskDelay(1)") >= 2)
    check("53B6", "首屏后 1.8 s 才启动装载",
          "1800 * 1000" in book and "arm_mapload(path)" in book)
    check("53B7", "卸载前等装载任务退出",
          "static void io_unmap(void) {\n    // 装载任务正在写 glyf_ram" in ttf
          and "ttf_font_mapload_wait();" in ttf)
    check("53B9", "mapload 读实际打开的文件（副文件），不是 font_path",
          "open(slot->f_load_path, O_RDONLY)" in ttf
          and "strlcpy(s_cur->f_load_path, path" in ttf)
    check("53B8", "完成才置 ready，并有 begin/end 日志",
          "slot->f_glyf_ready = true;" in ttf
          and "mapload begin" in ttf and "mapload end" in ttf)

    # --- C 指纹 ---
    check("53C1", "PICO v2 写 16 组字形样本",
          "FONT_SUBSET_META_V2_LEN" in subh and "put_be16(meta + 4, 2)" in sub
          and "FONT_SUBSET_SAMPLES" in sub)
    check("53C2", "read_samples 实现存在",
          "int font_subset_read_samples" in sub and "font_subset_read_samples" in subh)
    check("53C3", "装载前调样本抽验",
          "sidecar_samples_ok(preferred)" in ttf)
    check("53C4", "失配打 stale 并拒绝",
          "subset: fingerprint stale" in ttf
          and re.search(r'if \(!ok \|\| bad\) \{', ttf) is not None)
    check("53C5", "v1 副文件无样本时放行",
          "if (n <= 0) return true;" in ttf)

    # --- D 回归 ---
    check("53D1", "副文件失败仍回落 subset / 原字体",
          "open_sidecar_for(preferred)" in ttf and "open_subset_for(preferred)" in ttf
          and "try_open_path(preferred)" in ttf)
    check("53D2", "关书停生成并停装载定时器",
          "book_sidecar_stop();" in book and "esp_timer_stop(s_mapload_timer)" in book
          and "ttf_font_mapload_wait();" in book)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default=None)
    args = ap.parse_args()
    s = load()
    if args.mutate:
        s = mutate(s, args.mutate)
    run(s)
    fails = [r for r in results if not r[2]]
    for cid, desc, ok in results:
        print(("PASS " if ok else "FAIL ") + cid + " " + desc)
    print()
    tag = " (mutation=%s)" % args.mutate if args.mutate else ""
    print("JUDGEMENT: 53 %d checks, %d failed%s" % (len(results), len(fails), tag))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
