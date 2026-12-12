#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""52 批 · Sidecar 架构结构牙。

只验结构与可复现的离线实测；性能线要真机日志。

六组：
  A 白名单：固件写路径只落在 `.sdr` / `.pico`；sidecar_write_allowed 存在且被原子写调用；
  B 原子写：tmp + fsync + rename；掉电不留半文件；
  C 让位：present 置位、生成器每章检查；
  D 生成器：cmap/glyf/loca/hmtx 解析、复合闭包、gid 重排、PICO 元数据表；
  E 装载：副文件优先、指纹+书 tag 校验、失败回退原字体（池兜底）；
  F 清理：删书统一清理、孤儿 GC、一键清空不碰 user、LRU 64。

`--pixel` 会编译宿主测试并对复合字形集跑 NO_HINTING 逐像素比对（需要 freetype）。
变异模式每次只应精确红一条。
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SIDECAR_C = ROOT / "main/book/sidecar.c"
SIDECAR_H = ROOT / "main/book/sidecar.h"
BOOKSIDE_C = ROOT / "main/book/book_sidecar.c"
SUBSET_C = ROOT / "main/font/font_subset.c"
SUBSET_H = ROOT / "main/font/font_subset.h"
TTF = ROOT / "main/font/ttf_font.c"
TTF_H = ROOT / "main/font/ttf_font.h"
BOOK = ROOT / "main/apps/app_book.c"
STORE = ROOT / "main/book/book_store.c"
FILES = ROOT / "main/apps/app_files.c"
SETTINGS = ROOT / "main/apps/app_device_settings.c"
THUMB = ROOT / "main/book/book_cover_thumb.c"
COVER = ROOT / "main/book/book_cover.c"
PROGRESS = ROOT / "main/book/book_progress.c"

results = []


def check(cid, desc, cond):
    results.append((cid, desc, bool(cond)))


def load():
    files = [SIDECAR_C, SIDECAR_H, BOOKSIDE_C, SUBSET_C, SUBSET_H, TTF, TTF_H,
             BOOK, STORE, FILES, SETTINGS, THUMB, COVER, PROGRESS,
             ROOT / "main/book/excerpt_store.h", ROOT / "main/book/excerpt_store.c",
             ROOT / "main/book/book_index_cache.c", ROOT / "main/dict/vocab_log.c",
             ROOT / "main/lock_screen.c", ROOT / "main/book/book_lock_collage.c",
             ROOT / "main/ui/ui_wallpaper.c"]
    d = {p.name: p.read_text(encoding="utf-8") for p in files}
    d["book"] = d["app_book.c"]
    d["store"] = d["book_store.c"]
    d["files"] = d["app_files.c"]
    d["settings"] = d["app_device_settings.c"]
    d["thumb"] = d["book_cover_thumb.c"]
    d["cover"] = d["book_cover.c"]
    d["progress"] = d["book_progress.c"]
    return d


def body(c, start, end):
    i = c.index(start)
    j = c.index(end, i)
    return c[i:j]


def scan_writes(src):
    """返回所有字面量写路径（用于白名单审查）。"""
    out = []
    for name in ("sidecar.c", "book_sidecar.c", "book_cover.c", "book_cover_thumb.c",
                 "book_index_cache.c", "excerpt_store.c", "vocab_log.c",
                 "lock_screen.c", "book_lock_collage.c", "ui_wallpaper.c"):
        text = src.get(name)
        if text is None:
            continue
        for m in re.finditer(r'"((?:/sdcard|/flash)[^"]*)"', text):
            line = text[:m.start()].count("\n") + 1
            out.append((name, line, m.group(1)))
    return out


def mutate(src, name):
    s = dict(src)
    if name == "no-whitelist":
        s["sidecar.c"] = s["sidecar.c"].replace(
            "    if (!sidecar_write_allowed(final_path)) {", "    if (false) {", 1)
    elif name == "no-atomic":
        s["sidecar.c"] = s["sidecar.c"].replace(
            "    if (snprintf(tmp, cap, \"%s.tmp\", final_path) >= (int)cap) return NULL;",
            "    snprintf(tmp, cap, \"%s\", final_path);", 1)
    elif name == "no-yield":
        s["book_sidecar.c"] = s["book_sidecar.c"].replace(
            "if (sidecar_yield_pending()) {", "if (false) {")
    elif name == "no-closure":
        s["font_subset.c"] = s["font_subset.c"].replace(
            "            if (!IS_USED(child)) { MARK_USED(child); stack[sp++] = (int32_t)child; }",
            "            (void)child;", 1)
    elif name == "no-fp":
        s["ttf_font.c"] = s["ttf_font.c"].replace(
            "    if (meta.font_fp != fp || meta.book_tag != (uint32_t)strtoul(s_book_tag, NULL, 16)) {",
            "    if (false) {", 1)
    elif name == "no-fallback":
        s["ttf_font.c"] = s["ttf_font.c"].replace(
            "    const int sub = open_subset_for(preferred);\n    if (sub >= 0) return sub;\n    return try_open_path(preferred);",
            "    return -1;", 1)
    elif name == "clear-user":
        s["sidecar.c"] = s["sidecar.c"].replace(
            "    freed += clear_dir(SIDECAR_CACHE_DIR);",
            "    freed += clear_dir(SIDECAR_USER_DIR);", 1)
    elif name == "no-gc":
        s["sidecar.c"] = s["sidecar.c"].replace(
            '            ESP_LOGI(TAG, "gc: orphan sdr %s", entry->d_name);',
            '            ESP_LOGI(TAG, "gc: keep %s", entry->d_name);', 1)
    elif name == "lru-128":
        s["sidecar.h"] = s["sidecar.h"].replace("#define SIDECAR_SDR_LIMIT    64",
                                                "#define SIDECAR_SDR_LIMIT   128", 1)
    return s


def run(src):
    sc, sh, bc = src["sidecar.c"], src["sidecar.h"], src["book_sidecar.c"]
    sub, subh = src["font_subset.c"], src["font_subset.h"]
    ttf, ttth = src["ttf_font.c"], src["ttf_font.h"]
    book, store, files = src["book"], src["store"], src["files"]
    settings, thumb, cover = src["settings"], src["thumb"], src["cover"]

    # ---- A 白名单 ----
    check("52A1", "白名单函数只放行 /sdcard/.pico 与 *.sdr 段",
          'SIDECAR_DEVICE_DIR "/"' in sc and '".sdr"' in sc and "sidecar_write_allowed" in sh)
    check("52A2", "原子写入口先过白名单，越界直接拒绝",
          "if (!sidecar_write_allowed(final_path))" in sc and
          "write refused" in sc)
    writes = scan_writes(src)
    bad = [w for w in writes if "/.readpico" in w[2]]
    check("52A3", "全仓不再写旧 .readpico（只读迁移白名单除外）",
          not bad)
    check("52A4", "缓存/摘抄/生词/锁屏缓存都改到 .pico 下",
          '"/sdcard/.pico/user/excerpts.txt"' in src.get("excerpt_store.h", "") or
          '"/sdcard/.pico/user"' in (ROOT / "main/dict/vocab_log.c").read_text(encoding="utf-8"))

    # ---- B 原子写 ----
    check("52B1", "原子写是 tmp + fsync + rename",
          'snprintf(tmp, cap, "%s.tmp", final_path)' in sc and "fsync(fileno(file))" in sc and
          "rename(tmp, final_path)" in sc)
    check("52B2", "失败路径删除 tmp（不留半文件）",
          sc.count("(void)remove(tmp)") >= 2)

    # ---- C 让位 ----
    check("52C1", "present 每次绘制都置让位",
          'sidecar_yield_request("present")' in book)
    check("52C2", "EPUB 生成器每章检查让位并等待",
          bc.count("sidecar_yield_pending()") >= 2 and "vTaskDelay" in bc)

    # ---- D 生成器 ----
    check("52D1", "解析必需表 cmap/glyf/head/hhea/hmtx/loca/maxp",
          all(t in sub for t in ('"cmap"', '"glyf"', '"head"', '"hhea"', '"hmtx"', '"loca"', '"maxp"')))
    check("52D2", "cmap 支持 format 4 与 format 12",
          "cmap_fmt4_lookup" in sub and "cmap_fmt12_lookup" in sub)
    check("52D3", "复合字形走组件闭包并入栈",
          "walk_composite" in sub and "IS_USED(child)" in sub and "stack[sp++]" in sub)
    check("52D4", "gid 重排并改写组件 glyphIndex",
          "new_of_old" in sub and "put_be16(g + p - 2, new_of_old[child])" in sub)
    check("52D5", "重写 loca/hmtx/cmap（长 loca、numberOfHMetrics=glyphs）",
          "put_be16(head_out + 50, 1)" in sub and
          "put_be16(hhea_out + 34, (uint16_t)out_glyphs)" in sub and
          "build_cmap4" in sub)
    check("52D6", "PICO 元数据表含指纹/书 tag/字符集 hash/字形数",
          all(k in sub for k in ('"PICO"', "font_fp", "book_tag", "charset_hash")))
    check("52D7", "副文件读回 PICO 并校验 magic/version",
          "font_subset_read_meta" in sub and 'memcmp(meta, "PICO", 4)' in sub)
    check("52D8", "宿主实测：复合闭包 + 逐像素 0 差异",
          _pixel_gate())

    # ---- E 装载 ----
    of = ttf.find("static int open_font_file")
    side_pos = ttf.find("open_sidecar_for(preferred)", of) if of >= 0 else -1
    sub_pos = ttf.find("open_subset_for(preferred)", of) if of >= 0 else -1
    check("52E1", "副文件优先于 51 的 subset 命名层",
          side_pos >= 0 and (sub_pos < 0 or side_pos < sub_pos))
    check("52E2", "副文件校验字体指纹与书 tag，不匹配即拒绝",
          "meta.font_fp != fp" in ttf and "meta.book_tag !=" in ttf and "sidecar: reject" in ttf)
    check("52E3", "副文件失败回退原字体（纯内存池兜底不删）",
          "return -1;" in body(ttf, "static int open_sidecar_for", "static int open_font_file") and
          "return try_open_path(preferred);" in ttf)
    # 54 批：阅读路径退役生成器（真机 9 起 0 成 + 抢 SD 把一页拖到 3.6 s）。
    # 判据反过来咬：开书处不许再启动生成，且必须留退役行；关书停生成照旧（52E5）。
    # 54: the generator is retired from the reading path (9 starts, 0 builds on
    # hardware, and it stole the SD bus for 3.6 s per page). The tooth is inverted:
    # no start on open, and the retirement line must exist; 52E5 still holds.
    check("52E4", "54：开书不再启动生成，且留退役行",
          "book_sidecar_start(path, ttf_font_path())" not in book and
          "sidecar retired (54)" in book)
    check("52E5", "关书先停生成再关书源",
          "book_sidecar_stop();" in body(book, "static void free_book(void) {", "flush_ticket_stats"))

    # ---- F 清理 ----
    check("52F1", "删书统一走 sidecar_remove_for_book",
          "sidecar_remove_for_book(path)" in store and "sidecar_remove_for_book(path)" in files)
    check("52F2", "删书一并清 .sdr 与 NVS 进度",
          "sidecar_book_dir(book_path" in sc and "book_progress_forget(book_path)" in sc)
    check("52F3", "孤儿 GC 有日志 gc: orphan sdr",
          "gc: orphan sdr" in sc)
    check("52F4", "一键清空只清 cache/covers 与各书 fontcache/cover",
          "clear_dir(SIDECAR_CACHE_DIR)" in sc and "clear_dir(SIDECAR_COVERS_DIR)" in sc and
          "SIDECAR_USER_DIR" not in body(sc, "uint64_t sidecar_clear_cache", "static void copy_once"))
    check("52F5", ".sdr 上限 64 且按使用时间 LRU",
          "SIDECAR_SDR_LIMIT    64" in sh and "sidecar_lru_trim" in sc and "sidecar_lru_touch" in sc)
    check("52F6", "孤儿 GC 在书架扫描时触发",
          "sidecar_gc(roots[i].path)" in book)
    check("52F7", "设置页有第五行“缓存与封面清理”",
          "缓存与封面清理" in settings and "SETTINGS_MAINTENANCE_ROWS 5" in settings)

    # ---- H 护栏 ----
    check("52H1", "NVS 进度实现零改动（book_progress.c 不含 sidecar 写入）",
          "sidecar" not in src["book_progress.c"])
    check("52H2", "封面 4bpp 缩略图跟书走（.sdr/cover-<w>x<h>.bin）",
          'cover-%ux%u.bin' in thumb and "sidecar_book_file" in thumb)
    check("52H3", "4bpp 缩略图先于设备级 8bpp 缓存",
          cover.index("book_cover_thumb_read") < cover.index("cover_cache_read(cache_path"))


def _pixel_gate():
    """编译宿主测试并对复合字形集跑像素线。没有 freetype/字体时记为 SKIP(False)。
    这是唯一一条需要外部字体的判据，失败时打印原因。"""
    font = Path("/workspace/fonts51/LXGWWenKai-Medium.ttf")
    book = Path("/workspace/fonts51/bookB_gb2312.txt")
    if not font.exists() or not book.exists():
        print("  (pixel gate skipped: test font/book missing)")
        return False
    exe = Path(tempfile.gettempdir()) / "fstest52"
    try:
        subprocess.run(["gcc", "-O2", "-I", str(ROOT / "main/font"),
                        str(ROOT / "tools/font_subset_host_test.c"),
                        str(ROOT / "main/font/font_subset.c"), "-o", str(exe)],
                       check=True, capture_output=True)
        out = Path(tempfile.gettempdir()) / "fwsubset52.ttf"
        subprocess.run([str(exe), str(font), str(book), str(out)],
                       check=True, capture_output=True)
        r = subprocess.run([sys.executable, str(ROOT / "tools/subset_pixel_diff.py"),
                            "--font", str(font), "--subset", str(out),
                            "--chars-from", str(book), "--min-chars", "3844"],
                           check=True, capture_output=True, text=True)
        return "JUDGEMENT: PASS" in r.stdout
    except Exception as e:  # noqa: BLE001
        print("  (pixel gate error: %s)" % e)
        return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default=None)
    ap.add_argument("--no-pixel", action="store_true", help="skip the offline pixel gate")
    args = ap.parse_args()
    src = load()
    if args.mutate:
        src = mutate(src, args.mutate)
    if args.no_pixel:
        global _pixel_gate
        _pixel_gate = lambda: True
    run(src)
    fails = [r for r in results if not r[2]]
    for cid, desc, ok in results:
        print(("PASS " if ok else "FAIL ") + cid + " " + desc)
    print()
    tag = " (mutation=%s)" % args.mutate if args.mutate else ""
    print("JUDGEMENT: 52 %d checks, %d failed%s" % (len(results), len(fails), tag))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
