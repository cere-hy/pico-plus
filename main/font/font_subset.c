/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：固件内 TTF 子集生成器。纯逻辑，读回调 + 分配器由调用方注入。
 * English: In-firmware TrueType subsetter. Pure logic; read callback and allocator injected.
 */
#include "font_subset.h"

#include <stdlib.h>
#include <string.h>

#define SFNT_HEADER 12u
#define SFNT_RECORD 16u
#define MAX_TABLES 64

typedef struct {
    uint32_t off;
    uint32_t len;
} tbl_t;

typedef struct {
    const font_subset_io_t* io;
    uint32_t size;
    tbl_t cmap, glyf, head, hhea, hmtx, loca, maxp, name, post;
    int32_t num_glyphs;
    int32_t loca_long;
    int32_t nhm;
    uint32_t* loca_off;      ///< num_glyphs + 1 个偏移 / num_glyphs + 1 offsets
    uint8_t* cmap_data;
    uint32_t cmap_len;
    uint8_t* hmtx_data;
    uint32_t hmtx_len;
} sfnt_t;

static uint16_t be16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static void put_be16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put_be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}
static uint32_t align4(uint32_t v) { return (v + 3u) & ~3u; }

static void* io_alloc(const font_subset_io_t* io, size_t n) {
    return io->alloc ? io->alloc(n) : NULL;
}
static void io_free(const font_subset_io_t* io, void* p) {
    if (p && io->free) io->free(p);
}

void font_subset_set(uint8_t bmp[FONT_SUBSET_BMP_BYTES], uint32_t cp) {
    if (cp >= 0x10000u) return;
    bmp[cp >> 3] |= (uint8_t)(1u << (cp & 7u));
}

bool font_subset_test(const uint8_t bmp[FONT_SUBSET_BMP_BYTES], uint32_t cp) {
    if (cp >= 0x10000u) return false;
    return (bmp[cp >> 3] & (uint8_t)(1u << (cp & 7u))) != 0;
}

uint32_t font_subset_hash(const uint8_t bmp[FONT_SUBSET_BMP_BYTES]) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < FONT_SUBSET_BMP_BYTES; ++i) {
        h ^= bmp[i];
        h *= 16777619u;
    }
    return h;
}

uint32_t font_subset_count(const uint8_t bmp[FONT_SUBSET_BMP_BYTES]) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < FONT_SUBSET_BMP_BYTES; ++i) {
        uint8_t v = bmp[i];
        while (v) { v &= (uint8_t)(v - 1); ++n; }
    }
    return n;
}

uint32_t font_subset_book_tag(const char* stem) {
    uint32_t h = 2166136261u;
    if (!stem) return h;
    for (const unsigned char* q = (const unsigned char*)stem; *q; ++q) {
        h ^= (uint32_t)*q;
        h *= 16777619u;
    }
    return h;
}

static bool find_table(const uint8_t* dir, int count, const char* tag, tbl_t* out) {
    for (int i = 0; i < count; ++i) {
        const uint8_t* rec = dir + SFNT_HEADER + (size_t)i * SFNT_RECORD;
        if (memcmp(rec, tag, 4) == 0) {
            out->off = be32(rec + 8);
            out->len = be32(rec + 12);
            return out->off <= 0x7fffffffu && out->len <= 0x7fffffffu;
        }
    }
    return false;
}

/* ---- cmap ---- */

typedef struct {
    uint32_t fmt4;   ///< 子表在 cmap_data 内的偏移，0 表示无 / offset inside cmap_data, 0 = none
    uint32_t fmt12;
} cmap_index_t;

static void cmap_index(const uint8_t* data, uint32_t len, cmap_index_t* idx) {
    idx->fmt4 = idx->fmt12 = 0;
    if (len < 4) return;
    uint16_t n = be16(data + 2);
    for (uint16_t i = 0; i < n; ++i) {
        const uint8_t* rec = data + 4 + (size_t)i * 8;
        if ((uint32_t)(rec - data) + 8 > len) break;
        uint32_t off = be32(rec + 4);
        if (off + 2 > len) continue;
        uint16_t fmt = be16(data + off);
        uint16_t platform = be16(rec);
        uint16_t encoding = be16(rec + 2);
        if (fmt == 4 && idx->fmt4 == 0 &&
            (platform == 3 ? encoding == 1 : platform == 0)) idx->fmt4 = off;
        if (fmt == 12 && idx->fmt12 == 0 &&
            (platform == 3 ? encoding == 10 : platform == 0)) idx->fmt12 = off;
    }
}

static uint32_t cmap_fmt4_lookup(const uint8_t* data, uint32_t len, uint32_t off, uint32_t cp) {
    if (cp > 0xffffu || off + 16 > len) return 0;
    const uint8_t* t = data + off;
    uint16_t seg2 = be16(t + 6);
    uint16_t seg = (uint16_t)(seg2 / 2);
    if (seg == 0) return 0;
    uint32_t end_base = off + 14;
    uint32_t start_base = off + 16 + (uint32_t)seg * 2;
    uint32_t delta_base = off + 16 + (uint32_t)seg * 4;
    uint32_t range_base = off + 16 + (uint32_t)seg * 6;
    if (range_base + (uint32_t)seg * 2 > len) return 0;
    for (uint16_t i = 0; i < seg; ++i) {
        uint16_t end = be16(data + end_base + (uint32_t)i * 2);
        if (cp > end) continue;
        uint16_t start = be16(data + start_base + (uint32_t)i * 2);
        if (cp < start) return 0;
        uint16_t delta = be16(data + delta_base + (uint32_t)i * 2);
        uint16_t ro = be16(data + range_base + (uint32_t)i * 2);
        if (ro == 0) return (uint32_t)((cp + delta) & 0xffffu);
        uint32_t addr = range_base + (uint32_t)i * 2 + ro + (cp - start) * 2u;
        if (addr + 2 > len) return 0;
        uint16_t g = be16(data + addr);
        return g == 0 ? 0 : (uint32_t)((g + delta) & 0xffffu);
    }
    return 0;
}

static uint32_t cmap_fmt12_lookup(const uint8_t* data, uint32_t len, uint32_t off, uint32_t cp) {
    if (off + 16 > len) return 0;
    const uint8_t* t = data + off;
    uint32_t groups = be32(t + 12);
    if (groups > 4096) return 0;
    uint32_t base = off + 16;
    if (base + groups * 12u > len) return 0;
    uint32_t lo = 0, hi = groups;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint32_t p = base + mid * 12u;
        uint32_t start = be32(data + p);
        uint32_t end = be32(data + p + 4);
        if (cp < start) hi = mid;
        else if (cp > end) lo = mid + 1;
        else return be32(data + p + 8) + (cp - start);
    }
    return 0;
}

static uint32_t sfnt_gid(const sfnt_t* s, const cmap_index_t* idx, uint32_t cp) {
    if (idx->fmt4) {
        uint32_t g = cmap_fmt4_lookup(s->cmap_data, s->cmap_len, idx->fmt4, cp);
        if (g) return g;
    }
    if (idx->fmt12) return cmap_fmt12_lookup(s->cmap_data, s->cmap_len, idx->fmt12, cp);
    return 0;
}

/* ---- 字形读取 / 复合闭包 ---- */

static uint32_t glyph_len(const sfnt_t* s, int32_t gid) {
    if (gid < 0 || gid >= s->num_glyphs) return 0;
    uint32_t a = s->loca_off[gid];
    uint32_t b = s->loca_off[gid + 1];
    return b > a ? b - a : 0;
}

static bool read_glyph(const sfnt_t* s, int32_t gid, uint8_t* buf, uint32_t cap, uint32_t* out_len) {
    uint32_t len = glyph_len(s, gid);
    *out_len = 0;
    if (len == 0) return true;
    if (len > cap) return false;
    if (s->io->read(s->io->ctx, s->glyf.off + s->loca_off[gid], buf, len) != 0) return false;
    *out_len = len;
    return true;
}

/// 走一遍复合字形组件。new_of_old 为 NULL 时只读；非 NULL 时就地改写 glyphIndex。
/// Walk composite components; with new_of_old it rewrites glyphIndex in place.
static bool walk_composite(uint8_t* g, uint32_t len, const uint16_t* new_of_old,
                           int32_t num_glyphs, uint32_t* child_count) {
    if (len < 10) return false;
    uint32_t p = 10;
    uint16_t flags = 0;
    for (;;) {
        if (p + 4 > len) return false;
        flags = be16(g + p);
        uint16_t child = be16(g + p + 2);
        p += 4;
        if (child >= num_glyphs) return false;
        if (new_of_old) {
            if (new_of_old[child] == 0xffffu) return false;
            put_be16(g + p - 2, new_of_old[child]);
        }
        p += (flags & 0x0001u) ? 4u : 2u;
        if (flags & 0x0008u) p += 2;
        else if (flags & 0x0040u) p += 4;
        else if (flags & 0x0080u) p += 8;
        if (p > len) return false;
        ++*child_count;
        if (!(flags & 0x0020u)) break;
    }
    if (flags & 0x0100u) {           // WE_HAVE_INSTRUCTIONS
        if (p + 2 > len) return false;
        uint32_t n = be16(g + p);
        p += 2 + n;
        if (p > len) return false;
    }
    return true;
}

/* ---- 输出构建 ---- */

typedef struct {
    char tag[4];
    uint8_t* data;
    uint32_t len;
} out_table_t;

static uint32_t table_checksum(const uint8_t* data, uint32_t len) {
    uint32_t sum = 0;
    for (uint32_t i = 0; i < len; i += 4) {
        uint32_t v = 0;
        for (uint32_t k = 0; k < 4; ++k) v = (v << 8) | (i + k < len ? data[i + k] : 0);
        sum += v;
    }
    return sum;
}

static int tag_cmp(const void* a, const void* b) {
    return memcmp(((const out_table_t*)a)->tag, ((const out_table_t*)b)->tag, 4);
}

/* 生成 cmap format 4。返回写入 out 的字节数，0 表示失败。
 * Build cmap format 4; returns bytes written, 0 on failure. */
static uint32_t build_cmap4(const sfnt_t* s, const cmap_index_t* idx, const uint8_t* bmp,
                            const uint16_t* new_of_old, uint8_t* out, uint32_t cap,
                            uint32_t* mapped) {
    // 先数段数与映射数。/ Count segments and mapped code points first.
    uint32_t segs = 0, glyphs = 0, cp = 0;
    while (cp < 0xffffu) {
        uint32_t g = font_subset_test(bmp, cp) ? sfnt_gid(s, idx, cp) : 0;
        if (g == 0 || new_of_old[g] == 0xffffu) { ++cp; continue; }
        ++segs;
        uint32_t run = cp;
        while (run < 0xffffu) {
            uint32_t gg = font_subset_test(bmp, run) ? sfnt_gid(s, idx, run) : 0;
            if (gg == 0 || new_of_old[gg] == 0xffffu) break;
            ++glyphs;
            ++run;
        }
        cp = run;
    }
    const uint32_t seg = segs + 1;           // 含哨兵 / including the sentinel
    const uint32_t total = 16 + seg * 8 + glyphs * 2;
    if (total > cap || total > 0xffffu) return 0;

    uint8_t* t = out;
    memset(t, 0, total);
    put_be16(t + 0, 4);
    put_be16(t + 2, (uint16_t)total);
    put_be16(t + 4, 0);
    put_be16(t + 6, (uint16_t)(seg * 2));
    uint32_t pow2 = 1, log2 = 0;
    while (pow2 * 2 <= seg) { pow2 *= 2; ++log2; }
    put_be16(t + 8, (uint16_t)(pow2 * 2));
    put_be16(t + 10, (uint16_t)log2);
    put_be16(t + 12, (uint16_t)(seg * 2 - pow2 * 2));

    uint32_t end_base = 14;
    uint32_t start_base = 16 + seg * 2;
    uint32_t delta_base = 16 + seg * 4;
    uint32_t range_base = 16 + seg * 6;
    uint32_t array_base = 16 + seg * 8;

    uint32_t si = 0, ai = 0;
    cp = 0;
    while (cp < 0xffffu) {
        uint32_t g = font_subset_test(bmp, cp) ? sfnt_gid(s, idx, cp) : 0;
        if (g == 0 || new_of_old[g] == 0xffffu) { ++cp; continue; }
        uint32_t start = cp;
        uint32_t array_at = ai;
        while (cp < 0xffffu) {
            uint32_t gg = font_subset_test(bmp, cp) ? sfnt_gid(s, idx, cp) : 0;
            if (gg == 0 || new_of_old[gg] == 0xffffu) break;
            put_be16(t + array_base + ai * 2, new_of_old[gg]);
            ++ai;
            ++cp;
        }
        uint32_t end = cp - 1;
        put_be16(t + end_base + si * 2, (uint16_t)end);
        put_be16(t + start_base + si * 2, (uint16_t)start);
        put_be16(t + delta_base + si * 2, 0);
        put_be16(t + range_base + si * 2, (uint16_t)(2 * (seg - si + array_at)));
        ++si;
    }
    // 哨兵段 / sentinel segment
    put_be16(t + end_base + si * 2, 0xffff);
    put_be16(t + start_base + si * 2, 0xffff);
    put_be16(t + delta_base + si * 2, 1);
    put_be16(t + range_base + si * 2, 0);

    if (mapped) *mapped = glyphs;
    return total;
}

bool font_subset_build(const font_subset_io_t* io, uint32_t source_bytes,
                       uint32_t book_tag, uint32_t font_fp,
                       const uint8_t charset_bmp[FONT_SUBSET_BMP_BYTES],
                       uint8_t* out, uint32_t out_cap, uint32_t* out_len,
                       font_subset_stats_t* stats) {
    return font_subset_build_ex(io, source_bytes, book_tag, font_fp, charset_bmp,
                                out, out_cap, out_len, stats, NULL, NULL);
}

bool font_subset_build_ex(const font_subset_io_t* io, uint32_t source_bytes,
                          uint32_t book_tag, uint32_t font_fp,
                          const uint8_t charset_bmp[FONT_SUBSET_BMP_BYTES],
                          uint8_t* out, uint32_t out_cap, uint32_t* out_len,
                          font_subset_stats_t* stats,
                          bool (*yield)(void* ctx), void* yield_ctx) {
    if (!io || !io->read || !charset_bmp || !out || !out_len || !stats) return false;
    memset(stats, 0, sizeof(*stats));
    *out_len = 0;
    stats->source_bytes = source_bytes;
    stats->cap_bytes = out_cap;
    stats->charset_hash = font_subset_hash(charset_bmp);
    stats->error = "start";

    sfnt_t s;
    memset(&s, 0, sizeof(s));
    s.io = io;
    s.size = source_bytes;

    uint8_t hdr[SFNT_HEADER];
    if (io->read(io->ctx, 0, hdr, sizeof(hdr)) != 0) { stats->error = "header read"; return false; }
    if (memcmp(hdr, "\x00\x01\x00\x00", 4) != 0 && memcmp(hdr, "true", 4) != 0) {
        // OTTO/CFF 没有 glyf/loca，本生成器不支持。/ OTTO/CFF has no glyf/loca.
        stats->error = "not truetype";
        return false;
    }
    uint16_t num_tables = be16(hdr + 4);
    if (num_tables == 0 || num_tables > MAX_TABLES) { stats->error = "table count"; return false; }
    uint8_t dir[SFNT_HEADER + MAX_TABLES * SFNT_RECORD];
    const uint32_t dir_len = SFNT_HEADER + (uint32_t)num_tables * SFNT_RECORD;
    if (io->read(io->ctx, 0, dir, dir_len) != 0) { stats->error = "dir read"; return false; }

    if (!find_table(dir, num_tables, "cmap", &s.cmap) ||
        !find_table(dir, num_tables, "glyf", &s.glyf) ||
        !find_table(dir, num_tables, "head", &s.head) ||
        !find_table(dir, num_tables, "hhea", &s.hhea) ||
        !find_table(dir, num_tables, "hmtx", &s.hmtx) ||
        !find_table(dir, num_tables, "loca", &s.loca) ||
        !find_table(dir, num_tables, "maxp", &s.maxp)) {
        stats->error = "required table";
        return false;
    }
    if (s.head.len < 54 || s.hhea.len < 36 || s.maxp.len < 6 ||
        s.cmap.off + s.cmap.len > source_bytes || s.glyf.off + s.glyf.len > source_bytes ||
        s.loca.off + s.loca.len > source_bytes || s.hmtx.off + s.hmtx.len > source_bytes) {
        stats->error = "table bounds";
        return false;
    }
    bool has_name = find_table(dir, num_tables, "name", &s.name);
    // 可变字体（gvar）的轮廓随字重变化；子集若丢 gvar，字重调节会静默失效。
    // 52 批只对静态字体生成副文件，变量字体保持原路径（不劣化）。
    // A variable face (gvar) changes outlines with weight; dropping gvar would silently
    // break weight adjustment, so the sidecar is only built for static faces.
    tbl_t gvar_probe;
    if (find_table(dir, num_tables, "gvar", &gvar_probe) && gvar_probe.len > 0) {
        stats->error = "variable font";
        io_free(io, s.loca_off);
        return false;
    }

    uint8_t head[54], hhea[36], maxp[32];
    if (io->read(io->ctx, s.head.off, head, 54) != 0 ||
        io->read(io->ctx, s.hhea.off, hhea, 36) != 0) {
        stats->error = "head read";
        return false;
    }
    memset(maxp, 0, sizeof(maxp));
    uint32_t maxp_len = s.maxp.len < 32 ? s.maxp.len : 32;
    if (io->read(io->ctx, s.maxp.off, maxp, maxp_len) != 0) { stats->error = "maxp read"; return false; }

    s.num_glyphs = be16(maxp + 4);
    s.loca_long = be16(head + 50) != 0 ? 1 : 0;
    s.nhm = be16(hhea + 34);
    if (s.num_glyphs <= 0 || s.num_glyphs > 0xfffe || s.nhm == 0 || s.nhm > s.num_glyphs) {
        stats->error = "glyph count";
        return false;
    }
    // loca 表长度必须覆盖 num_glyphs + 1 项。/ loca must cover num_glyphs + 1 entries.
    const uint32_t loca_need = ((uint32_t)s.num_glyphs + 1u) * (s.loca_long ? 4u : 2u);
    if (s.loca.len < loca_need) { stats->error = "loca short"; return false; }

    s.loca_off = io_alloc(io, ((uint32_t)s.num_glyphs + 1u) * sizeof(uint32_t));
    if (!s.loca_off) { stats->error = "loca alloc"; return false; }
    uint8_t* loca_raw = io_alloc(io, loca_need);
    if (!loca_raw) { stats->error = "loca raw alloc"; io_free(io, s.loca_off); return false; }
    if (io->read(io->ctx, s.loca.off, loca_raw, loca_need) != 0) {
        stats->error = "loca read";
        io_free(io, loca_raw); io_free(io, s.loca_off);
        return false;
    }
    for (uint32_t i = 0; i <= (uint32_t)s.num_glyphs; ++i) {
        s.loca_off[i] = s.loca_long ? be32(loca_raw + i * 4) : (uint32_t)be16(loca_raw + i * 2) * 2u;
        if (s.loca_off[i] > s.glyf.len) s.loca_off[i] = s.glyf.len;
    }
    io_free(io, loca_raw);
    if (s.loca_off[s.num_glyphs] == 0 && s.glyf.len > 0) s.loca_off[s.num_glyphs] = s.glyf.len;

    s.cmap_data = io_alloc(io, s.cmap.len ? s.cmap.len : 1);
    s.hmtx_data = io_alloc(io, s.hmtx.len ? s.hmtx.len : 1);
    if (!s.cmap_data || !s.hmtx_data) { stats->error = "table alloc"; }
    if (s.cmap_data) {
        if (io->read(io->ctx, s.cmap.off, s.cmap_data, s.cmap.len) != 0) stats->error = "cmap read";
        else s.cmap_len = s.cmap.len;
    }
    if (s.hmtx_data) {
        if (io->read(io->ctx, s.hmtx.off, s.hmtx_data, s.hmtx.len) != 0) stats->error = "hmtx read";
        else s.hmtx_len = s.hmtx.len;
    }
    if (!s.cmap_data || !s.hmtx_data || s.cmap_len == 0 || s.hmtx_len == 0) {
        if (!stats->error || !strcmp(stats->error, "start")) stats->error = "table alloc";
        io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }

    cmap_index_t cmap_idx;
    cmap_index(s.cmap_data, s.cmap_len, &cmap_idx);
    if (cmap_idx.fmt4 == 0 && cmap_idx.fmt12 == 0) {
        stats->error = "no cmap";
        io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }

    // ---- 1) 码位 -> gid，标 used ---- //
    uint8_t* used = io_alloc(io, ((uint32_t)s.num_glyphs + 7u) / 8u);
    if (!used) {
        stats->error = "used alloc";
        io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }
    memset(used, 0, ((uint32_t)s.num_glyphs + 7u) / 8u);
    #define MARK_USED(g) (used[(g) >> 3] |= (uint8_t)(1u << ((g) & 7u)))
    #define IS_USED(g) ((used[(g) >> 3] & (uint8_t)(1u << ((g) & 7u))) != 0)
    MARK_USED(0);                                  // .notdef 必须保留 / keep .notdef
    // 栈只存 gid（<= 65534），用 uint16 省一半；37136 字形时约 74 KB。
    uint16_t* stack = io_alloc(io, ((uint32_t)s.num_glyphs + 16u) * sizeof(uint16_t));
    if (!stack) {
        stats->error = "stack alloc";
        io_free(io, used); io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }
    int32_t sp = 0;
    uint32_t mapped = 0, missing = 0;
    for (uint32_t cp = 0; cp < 0xffffu; ++cp) {
        if (!font_subset_test(charset_bmp, cp)) continue;
        uint32_t g = sfnt_gid(&s, &cmap_idx, cp);
        if (g == 0 || g >= (uint32_t)s.num_glyphs) { ++missing; continue; }
        if (!IS_USED(g)) { MARK_USED(g); stack[sp++] = (uint16_t)g; }
        ++mapped;
    }
    stats->mapped = mapped;
    stats->missing = missing;

    // ---- 2) 复合闭包 ---- //
    uint8_t* gbuf = io_alloc(io, 65536);
    if (!gbuf) {
        stats->error = "glyph buf";
        io_free(io, stack); io_free(io, used); io_free(io, s.cmap_data);
        io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }
    bool closed = true;
    while (sp > 0) {
        int32_t gid = (int32_t)stack[--sp];
        uint32_t len = 0;
        if (!read_glyph(&s, gid, gbuf, 65536, &len)) { closed = false; break; }
        if (len < 2 || (int16_t)be16(gbuf) >= 0) continue;   // 简单字形 / simple glyph
        uint32_t children = 0;
        if (!walk_composite(gbuf, len, NULL, s.num_glyphs, &children)) { closed = false; break; }
        ++stats->composite;
        // 第二遍按 child 顺序标记并入栈。/ Second pass: mark and push in child order.
        uint32_t p = 10;
        for (uint32_t c = 0; c < children; ++c) {
            uint16_t flags = be16(gbuf + p);
            uint16_t child = be16(gbuf + p + 2);
            p += 4 + ((flags & 0x0001u) ? 4u : 2u) +
                 ((flags & 0x0008u) ? 2u : (flags & 0x0040u) ? 4u : (flags & 0x0080u) ? 8u : 0u);
            if (!IS_USED(child)) { MARK_USED(child); stack[sp++] = child; }
        }
    }
    stats->composite_closed = closed;
    if (!closed) {
        stats->error = "composite closure";
        io_free(io, gbuf); io_free(io, stack); io_free(io, used);
        io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }

    // ---- 3) 重排 gid ---- //
    uint16_t* new_of_old = io_alloc(io, ((uint32_t)s.num_glyphs) * sizeof(uint16_t));
    if (!new_of_old) {
        stats->error = "map alloc";
        io_free(io, gbuf); io_free(io, stack); io_free(io, used);
        io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }
    for (uint32_t i = 0; i < (uint32_t)s.num_glyphs; ++i) new_of_old[i] = 0xffffu;
    new_of_old[0] = 0;
    uint16_t next = 1;
    for (uint32_t i = 1; i < (uint32_t)s.num_glyphs; ++i) {
        if (IS_USED(i)) new_of_old[i] = next++;
    }
    const uint32_t out_glyphs = next;
    stats->glyphs = out_glyphs;

    // ---- 4) 先量 glyf（两遍扫描的第一遍），再建 cmap ---- //
    // 不复制第二份 glyf：长度先算清，数据稍后直接写进输出缓冲。
    // Measure glyf first, then write it straight into the output buffer.
    uint32_t* new_loca = io_alloc(io, ((uint32_t)out_glyphs + 1u) * sizeof(uint32_t));
    if (!new_loca) {
        stats->error = "new loca";
        io_free(io, new_of_old); io_free(io, gbuf); io_free(io, stack); io_free(io, used);
        io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }
    memset(new_loca, 0, ((uint32_t)out_glyphs + 1u) * sizeof(uint32_t));
    uint32_t glyf_len = 0;
    bool glyf_ok = true;
    /* 53 批：每 200 个字形让一次位，并把“样本”钉在源字体的真实偏移上。
     * 200 glyphs per slice so the builder never holds the SD bus for long, and the
     * content samples are taken from the source loca while it is already parsed. */
    font_subset_sample_t samp[FONT_SUBSET_SAMPLES];
    memset(samp, 0, sizeof(samp));
    int nsamp = 0;
    uint32_t used_i = 0;
    uint32_t samp_step = out_glyphs / FONT_SUBSET_SAMPLES;
    if (samp_step == 0) samp_step = 1;
    uint32_t in_slice = 0;
    for (uint32_t old = 0; old < (uint32_t)s.num_glyphs; ++old) {
        uint16_t ng = new_of_old[old];
        if (ng == 0xffffu) continue;
        new_loca[ng] = glyf_len;
        uint32_t len = glyph_len(&s, (int32_t)old);
        if (len > 65535u || glyf_len > out_cap || len > out_cap - glyf_len) {
            stats->last_gid = (uint32_t)old;
            glyf_ok = false;
            break;
        }
        if (nsamp < FONT_SUBSET_SAMPLES && (used_i % samp_step) == 0) {
            samp[nsamp].old_gid = (uint16_t)old;
            samp[nsamp].offset = s.loca_off[old];
            samp[nsamp].len = (uint16_t)len;
            ++nsamp;
        }
        ++used_i;
        glyf_len = align4(glyf_len + len);
        if (yield != NULL && ++in_slice >= 200u) {
            in_slice = 0;
            if (!yield(yield_ctx)) {
                stats->error = "aborted";
                glyf_ok = false;
                break;
            }
        }
    }
    stats->glyf_bytes = glyf_len;
    new_loca[out_glyphs] = glyf_len;
    if (!glyf_ok) {
        stats->error = "glyf size";
        io_free(io, new_loca); io_free(io, new_of_old); io_free(io, gbuf); io_free(io, stack);
        io_free(io, used); io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }

    uint8_t* cmap_out = io_alloc(io, 70000);
    if (!cmap_out) {
        stats->error = "cmap out";
        io_free(io, new_loca); io_free(io, new_of_old); io_free(io, gbuf); io_free(io, stack);
        io_free(io, used); io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }
    uint32_t cmap_body = build_cmap4(&s, &cmap_idx, charset_bmp, new_of_old,
                                     cmap_out + 12, 70000 - 12, NULL);
    if (cmap_body == 0) {
        stats->error = "cmap build";
        io_free(io, cmap_out); io_free(io, new_loca); io_free(io, new_of_old); io_free(io, gbuf);
        io_free(io, stack); io_free(io, used); io_free(io, s.cmap_data); io_free(io, s.hmtx_data);
        io_free(io, s.loca_off);
        return false;
    }
    // cmap 包装：一个 (3,1) 子表。/ One (3,1) encoding record.
    memset(cmap_out, 0, 12);
    put_be16(cmap_out + 2, 1);
    put_be16(cmap_out + 4, 3);
    put_be16(cmap_out + 6, 1);
    put_be32(cmap_out + 8, 12);
    const uint32_t cmap_len = 12 + cmap_body;
    stats->composite = stats->composite;  // 已累计 / already accumulated

    // ---- 5) hmtx / head / hhea / maxp / name / post / PICO ---- //
    uint32_t hmtx_len = out_glyphs * 4u;
    uint8_t* hmtx_out = io_alloc(io, hmtx_len ? hmtx_len : 1);
    if (!hmtx_out) {
        stats->error = "hmtx out";
        io_free(io, new_loca); io_free(io, cmap_out); io_free(io, new_of_old); io_free(io, gbuf);
        io_free(io, stack); io_free(io, used); io_free(io, s.cmap_data); io_free(io, s.hmtx_data);
        io_free(io, s.loca_off);
        return false;
    }
    const uint32_t last_adv = s.hmtx_len >= (uint32_t)s.nhm * 4u
        ? be16(s.hmtx_data + ((uint32_t)s.nhm - 1u) * 4u) : 0;
    for (uint32_t old = 0; old < (uint32_t)s.num_glyphs; ++old) {
        uint16_t ng = new_of_old[old];
        if (ng == 0xffffu) continue;
        uint16_t adv, lsb;
        if ((int32_t)old < s.nhm && (uint32_t)(old * 4 + 4) <= s.hmtx_len) {
            adv = be16(s.hmtx_data + old * 4);
            lsb = be16(s.hmtx_data + old * 4 + 2);
        } else {
            adv = (uint16_t)last_adv;
            uint32_t at = (uint32_t)s.nhm * 4u + (old - (uint32_t)s.nhm) * 2u;
            lsb = at + 2 <= s.hmtx_len ? be16(s.hmtx_data + at) : 0;
        }
        put_be16(hmtx_out + ng * 4, adv);
        put_be16(hmtx_out + ng * 4 + 2, lsb);
    }

    uint8_t* loca_out = io_alloc(io, ((uint32_t)out_glyphs + 1u) * 4u);
    if (!loca_out) {
        stats->error = "loca out";
        io_free(io, hmtx_out); io_free(io, new_loca); io_free(io, cmap_out); io_free(io, new_of_old);
        io_free(io, gbuf); io_free(io, stack); io_free(io, used); io_free(io, s.cmap_data);
        io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }
    for (uint32_t i = 0; i <= out_glyphs; ++i) put_be32(loca_out + i * 4, new_loca[i]);
    // 大端 loca 已独立，源偏移表可以还回去；后面写 glyf 只按顺序累加。
    io_free(io, new_loca);
    new_loca = NULL;

    uint8_t head_out[54];
    memcpy(head_out, head, 54);
    put_be32(head_out + 8, 0);                 // checkSumAdjustment
    put_be16(head_out + 50, 1);                // long loca

    uint8_t hhea_out[36];
    memcpy(hhea_out, hhea, 36);
    put_be16(hhea_out + 34, (uint16_t)out_glyphs);

    uint8_t maxp_out[32];
    memset(maxp_out, 0, sizeof(maxp_out));
    memcpy(maxp_out, maxp, maxp_len);
    put_be16(maxp_out + 4, (uint16_t)out_glyphs);

    uint8_t post_out[32];
    memset(post_out, 0, sizeof(post_out));
    put_be32(post_out, 0x00030000u);           // format 3.0，无字形名 / no glyph names

    uint8_t meta[FONT_SUBSET_META_V2_LEN];
    memset(meta, 0, sizeof(meta));
    memcpy(meta, "PICO", 4);
    put_be16(meta + 4, 2);
    put_be16(meta + 6, FONT_SUBSET_META_V2_LEN);
    put_be32(meta + 8, font_fp);
    put_be32(meta + 12, book_tag);
    put_be32(meta + 16, stats->charset_hash);
    put_be16(meta + 20, (uint16_t)out_glyphs);
    put_be16(meta + 22, 1);
    put_be32(meta + 24, source_bytes);
    put_be16(meta + 28, (uint16_t)nsamp);
    for (int i = 0; i < nsamp; ++i) {
        uint8_t* q = meta + FONT_SUBSET_META_LEN + (size_t)i * 8u;
        put_be16(q, samp[i].old_gid);
        put_be16(q + 2, samp[i].len);
        put_be32(q + 4, samp[i].offset);
    }

    out_table_t tables[10];
    int nt = 0;
    #define ADD_TABLE(T, P, L) do { \
        memcpy(tables[nt].tag, (T), 4); tables[nt].data = (P); tables[nt].len = (L); ++nt; \
    } while (0)
    ADD_TABLE("PICO", meta, FONT_SUBSET_META_V2_LEN);
    ADD_TABLE("cmap", cmap_out, cmap_len);
    ADD_TABLE("glyf", NULL, glyf_len);
    ADD_TABLE("head", head_out, 54);
    ADD_TABLE("hhea", hhea_out, 36);
    ADD_TABLE("hmtx", hmtx_out, hmtx_len);
    ADD_TABLE("loca", loca_out, ((uint32_t)out_glyphs + 1u) * 4u);
    ADD_TABLE("maxp", maxp_out, 32);
    if (has_name) ADD_TABLE("name", (uint8_t*)dir /* placeholder, replaced below */, 0);
    ADD_TABLE("post", post_out, 32);
    #undef ADD_TABLE

    // name 表直接读源，长度已知；单独分配。/ Read name from the source.
    uint8_t* name_data = NULL;
    if (has_name) {
        if (s.name.len > 0 && s.name.len < 65535) {
            name_data = io_alloc(io, s.name.len);
            if (name_data && io->read(io->ctx, s.name.off, name_data, s.name.len) == 0) {
                for (int i = 0; i < nt; ++i) {
                    if (memcmp(tables[i].tag, "name", 4) == 0) {
                        tables[i].data = name_data;
                        tables[i].len = s.name.len;
                    }
                }
            } else {
                // name 读失败不致命：去掉该表，stb 不依赖它。/ name is optional for stb.
                io_free(io, name_data);
                name_data = NULL;
                for (int i = 0; i < nt; ++i) {
                    if (memcmp(tables[i].tag, "name", 4) == 0) {
                        memmove(&tables[i], &tables[i + 1], (size_t)(nt - i - 1) * sizeof(out_table_t));
                        --nt;
                        break;
                    }
                }
            }
        }
    }
    qsort(tables, (size_t)nt, sizeof(out_table_t), tag_cmp);

    uint32_t cursor = SFNT_HEADER + (uint32_t)nt * SFNT_RECORD;
    uint32_t offsets[10];
    for (int i = 0; i < nt; ++i) {
        offsets[i] = cursor;
        cursor = align4(cursor + tables[i].len);
    }
    if (cursor > out_cap) {
        stats->error = "out capacity";
        io_free(io, name_data); io_free(io, loca_out); io_free(io, hmtx_out); io_free(io, new_loca);
        io_free(io, cmap_out); io_free(io, new_of_old); io_free(io, gbuf); io_free(io, stack);
        io_free(io, used); io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
        return false;
    }

    memset(out, 0, cursor);
    int glyf_index = -1;
    for (int i = 0; i < nt; ++i) {
        if (memcmp(tables[i].tag, "glyf", 4) == 0) { glyf_index = i; break; }
    }
    // 先写小表；glyf 数据稍后按新 gid 顺序直接写进目标位置。
    for (int i = 0; i < nt; ++i) {
        if (i == glyf_index || !tables[i].data) continue;
        memcpy(out + offsets[i], tables[i].data, tables[i].len);
    }
    if (glyf_index >= 0) {
        uint32_t gp = 0;
        in_slice = 0;
        for (uint32_t old = 0; old < (uint32_t)s.num_glyphs; ++old) {
            uint16_t ng = new_of_old[old];
            if (ng == 0xffffu) continue;
            uint32_t len = 0;
            if (!read_glyph(&s, (int32_t)old, gbuf, 65536, &len)) { glyf_ok = false; break; }
            if (len >= 10 && (int16_t)be16(gbuf) < 0) {
                uint32_t children = 0;
                if (!walk_composite(gbuf, len, new_of_old, s.num_glyphs, &children)) {
                    glyf_ok = false;
                    break;
                }
            }
            if (gp + len > tables[glyf_index].len) {
                stats->last_gid = (uint32_t)old;
                glyf_ok = false;
                break;
            }
            memcpy(out + offsets[glyf_index] + gp, gbuf, len);
            gp = align4(gp + len);
            if (yield != NULL && ++in_slice >= 200u) {
                in_slice = 0;
                if (!yield(yield_ctx)) {
                    stats->error = "aborted";
                    glyf_ok = false;
                    break;
                }
            }
        }
        if (!glyf_ok) {
            stats->error = "glyf write";
            io_free(io, name_data); io_free(io, loca_out); io_free(io, hmtx_out); io_free(io, new_loca);
            io_free(io, cmap_out); io_free(io, new_of_old); io_free(io, gbuf); io_free(io, stack);
            io_free(io, used); io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
            return false;
        }
    }

    // 目录最后写：此时每个表的字节都已就位，checksum 才是真值。
    put_be32(out, 0x00010000u);
    put_be16(out + 4, (uint16_t)nt);
    // searchRange / entrySelector / rangeShift：按规范算一遍。
    uint32_t p2 = 1, lg = 0;
    while (p2 * 2 <= (uint32_t)nt) { p2 *= 2; ++lg; }
    put_be16(out + 6, (uint16_t)(p2 * 16));
    put_be16(out + 8, (uint16_t)lg);
    put_be16(out + 10, (uint16_t)(nt * 16 - p2 * 16));
    for (int i = 0; i < nt; ++i) {
        uint8_t* rec = out + SFNT_HEADER + (size_t)i * SFNT_RECORD;
        memcpy(rec, tables[i].tag, 4);
        put_be32(rec + 4, table_checksum(out + offsets[i], tables[i].len));
        put_be32(rec + 8, offsets[i]);
        put_be32(rec + 12, tables[i].len);
    }
    // 整文件校验和回填到 head。head 位于 tables[] 中的偏移。/ Fix up head.checkSumAdjustment.
    for (int i = 0; i < nt; ++i) {
        if (memcmp(tables[i].tag, "head", 4) != 0) continue;
        uint32_t sum = table_checksum(out, cursor);
        put_be32(out + offsets[i] + 8, 0xb1b0afbAu - sum);
        break;
    }

    *out_len = cursor;
    stats->output_bytes = cursor;
    stats->error = NULL;

    io_free(io, name_data); io_free(io, loca_out); io_free(io, hmtx_out); io_free(io, new_loca);
    io_free(io, cmap_out); io_free(io, new_of_old); io_free(io, gbuf); io_free(io, stack);
    io_free(io, used); io_free(io, s.cmap_data); io_free(io, s.hmtx_data); io_free(io, s.loca_off);
    return true;
}

bool font_subset_read_meta(const font_subset_io_t* io, font_subset_meta_t* out) {
    if (!io || !io->read || !out) return false;
    uint8_t hdr[SFNT_HEADER];
    if (io->read(io->ctx, 0, hdr, 4) != 0) return false;
    if (memcmp(hdr, "\x00\x01\x00\x00", 4) != 0) return false;
    if (io->read(io->ctx, 0, hdr, sizeof(hdr)) != 0) return false;
    uint16_t n = be16(hdr + 4);
    if (n == 0 || n > MAX_TABLES) return false;
    uint8_t dir[SFNT_HEADER + MAX_TABLES * SFNT_RECORD];
    if (io->read(io->ctx, 0, dir, SFNT_HEADER + (uint32_t)n * SFNT_RECORD) != 0) return false;
    tbl_t t;
    if (!find_table(dir, n, "PICO", &t) || t.len < FONT_SUBSET_META_LEN) return false;
    uint8_t meta[FONT_SUBSET_META_LEN];
    if (io->read(io->ctx, t.off, meta, sizeof(meta)) != 0) return false;
    const uint16_t ver = be16(meta + 4);
    if (memcmp(meta, "PICO", 4) != 0 || (ver != 1 && ver != 2)) return false;
    out->font_fp = be32(meta + 8);
    out->book_tag = be32(meta + 12);
    out->charset_hash = be32(meta + 16);
    out->glyphs = be16(meta + 20);
    out->flags = be16(meta + 22);
    out->source_bytes = be32(meta + 24);
    return true;
}

int font_subset_read_samples(const font_subset_io_t* io,
                             font_subset_sample_t out[FONT_SUBSET_SAMPLES]) {
    if (!io || !io->read || !out) return 0;
    uint8_t hdr[SFNT_HEADER];
    if (io->read(io->ctx, 0, hdr, sizeof(hdr)) != 0) return 0;
    if (memcmp(hdr, "\x00\x01\x00\x00", 4) != 0) return 0;
    uint16_t n = be16(hdr + 4);
    if (n == 0 || n > MAX_TABLES) return 0;
    uint8_t dir[SFNT_HEADER + MAX_TABLES * SFNT_RECORD];
    if (io->read(io->ctx, 0, dir, SFNT_HEADER + (uint32_t)n * SFNT_RECORD) != 0) return 0;
    tbl_t t;
    if (!find_table(dir, n, "PICO", &t) || t.len < FONT_SUBSET_META_V2_LEN) return 0;
    uint8_t meta[FONT_SUBSET_META_V2_LEN];
    if (io->read(io->ctx, t.off, meta, sizeof(meta)) != 0) return 0;
    if (memcmp(meta, "PICO", 4) != 0 || be16(meta + 4) != 2) return 0;
    int count = (int)be16(meta + 28);
    if (count > FONT_SUBSET_SAMPLES) count = FONT_SUBSET_SAMPLES;
    for (int i = 0; i < count; ++i) {
        const uint8_t* q = meta + FONT_SUBSET_META_LEN + (size_t)i * 8u;
        out[i].old_gid = be16(q);
        out[i].len = be16(q + 2);
        out[i].offset = be32(q + 4);
    }
    return count;
}
