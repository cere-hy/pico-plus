/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 宿主测试：把固件内的子集生成器编译成普通程序，产物交给 subset_pixel_diff.py
 * 做 NO_HINTING 逐像素比对。这是 52 批结构牙「副文件 vs 原字体 0 差异」的真跑件。
 *
 * Host test: build the firmware subsetter as a plain program; its output goes through
 * subset_pixel_diff.py for the NO_HINTING pixel gate.
 *
 *   gcc -O2 -I main/font tools/font_subset_host_test.c main/font/font_subset.c -o /tmp/fstest
 *   /tmp/fstest SRC.ttf BOOK.txt OUT.ttf
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font_subset.h"

typedef struct {
    uint8_t* data;
    uint32_t len;
} mem_t;

static int mem_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
    mem_t* m = (mem_t*)ctx;
    if ((uint64_t)off + len > m->len) return -1;
    memcpy(dst, m->data + off, len);
    return 0;
}
static void* mem_alloc(size_t n) { return malloc(n); }
static void mem_free(void* p) { free(p); }

static void set_utf8(uint8_t bmp[FONT_SUBSET_BMP_BYTES], const char* text) {
    const unsigned char* p = (const unsigned char*)text;
    while (*p) {
        uint32_t cp;
        if (p[0] < 0x80) { cp = p[0]; p += 1; }
        else if ((p[0] & 0xe0) == 0xc0 && p[1]) { cp = ((uint32_t)(p[0] & 0x1f) << 6) | (p[1] & 0x3f); p += 2; }
        else if ((p[0] & 0xf0) == 0xe0 && p[1] && p[2]) {
            cp = ((uint32_t)(p[0] & 0x0f) << 12) | ((uint32_t)(p[1] & 0x3f) << 6) | (p[2] & 0x3f);
            p += 3;
        } else if ((p[0] & 0xf8) == 0xf0 && p[1] && p[2] && p[3]) {
            cp = ((uint32_t)(p[0] & 0x07) << 18) | ((uint32_t)(p[1] & 0x3f) << 12) |
                 ((uint32_t)(p[2] & 0x3f) << 6) | (p[3] & 0x3f);
            p += 4;
        } else { p += 1; continue; }
        font_subset_set(bmp, cp);
    }
}

static uint32_t fnv(const char* s) {
    uint32_t h = 2166136261u;
    for (const unsigned char* q = (const unsigned char*)s; *q; ++q) { h ^= *q; h *= 16777619u; }
    return h;
}

int main(int argc, char** argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: %s SRC.ttf BOOK.txt OUT.ttf\n", argv[0]);
        return 2;
    }
    FILE* f = fopen(argv[1], "rb");
    if (!f) { perror("src"); return 2; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    mem_t src = { .data = malloc((size_t)n), .len = (uint32_t)n };
    if (!src.data || fread(src.data, 1, (size_t)n, f) != (size_t)n) { perror("read"); return 2; }
    fclose(f);

    f = fopen(argv[2], "rb");
    if (!f) { perror("book"); return 2; }
    fseek(f, 0, SEEK_END);
    long bn = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* book = malloc((size_t)bn + 1);
    if (!book || fread(book, 1, (size_t)bn, f) != (size_t)bn) { perror("book read"); return 2; }
    fclose(f);
    book[bn] = 0;

    uint8_t bmp[FONT_SUBSET_BMP_BYTES] = {0};
    set_utf8(bmp, book);
    printf("charset: %u BMP code points\n", font_subset_count(bmp));

    size_t cap = (size_t)src.len + (1u << 20);
    uint8_t* out = malloc(cap);
    if (!out) return 2;
    const font_subset_io_t io = { mem_read, mem_alloc, mem_free, &src };
    font_subset_stats_t st;
    uint32_t out_len = 0;
    const uint32_t tag = font_subset_book_tag("book");
    bool ok = font_subset_build(&io, src.len, tag, fnv(argv[1]), bmp, out, (uint32_t)cap, &out_len, &st);
    printf("build: %s glyphs=%u mapped=%u missing=%u composite=%u out=%u error=%s\n",
           ok ? "ok" : "FAIL", (unsigned)st.glyphs, (unsigned)st.mapped,
           (unsigned)st.missing, (unsigned)st.composite, (unsigned)out_len,
           st.error ? st.error : "-");
    if (!ok) return 1;

    font_subset_meta_t meta;
    const font_subset_io_t out_io = { mem_read, mem_alloc, mem_free, &(mem_t){ out, out_len } };
    if (!font_subset_read_meta(&out_io, &meta)) {
        fprintf(stderr, "meta: FAIL\n");
        return 1;
    }
    printf("meta: fp=%08x tag=%08x charset=%08x glyphs=%u src=%u\n",
           (unsigned)meta.font_fp, (unsigned)meta.book_tag, (unsigned)meta.charset_hash,
           (unsigned)meta.glyphs, (unsigned)meta.source_bytes);

    f = fopen(argv[3], "wb");
    if (!f || fwrite(out, 1, out_len, f) != out_len) { perror("write"); return 2; }
    fclose(f);
    printf("wrote %s (%u bytes)\n", argv[3], (unsigned)out_len);
    return 0;
}
