/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 63 批：单通道 baseline JPEG 编码器。
 * 用途是把已解码的灰度页/封面写成一个**能被 esp_jpeg 硬解**的副本，使「删掉解码
 * 缓存后重开同一本书」不必再走 1.8 s 的渐进式软解。这是中间产物，不是用户资产，
 * 所以质量固定 75、不做参数化。
 *
 * Batch 63: single-channel baseline JPEG encoder. It turns an already-decoded gray
 * page/cover into a copy that esp_jpeg can hardware-decode, so deleting the decode cache
 * no longer forces the 1.8 s progressive software path. This is an intermediate artifact,
 * not a user asset, so quality is pinned at 75 with no dial.
 */

#include "jpeg_gray_encode.h"

#include <math.h>
#include <stdbool.h>
#include <string.h>

/* 质量 95：scale = 200 - 2*95 = 10，量化值 = (base*10 + 50) / 100，多数落到 1–2。
 *
 * 为什么不是 75：63A 的自测判据是 PSNR ≥40 dB 且最大误差 ≤8/255。主机侧对三类样本
 * （文字页 / 照片 / 扫描件噪声）实测：
 *   Q75 → PSNR 33–34 dB，maxdiff 25–37
 *   Q90 → PSNR 37–40 dB，maxdiff 10–19
 *   Q95 → PSNR 43 dB，   maxdiff 8–9
 * 只有 Q95 能过判据。代价是体积（612×816 约 170 KB，176×240 封面约 15 KB）；副本按
 * **版心尺寸**编码，上限固定在 612×816，不会失控，且是一次写、多次读。
 * 面板只有 16 级灰，Q90 的 4-bit 量化后误差其实已经 ≤1 级；但判据按 8/255 卡，
 * 就按判据选档——不拿「反正看不出来」给自己放松。
 *
 * Quality 95: scale = 200 - 2*95 = 10, most quantised steps land on 1-2. Q75 gives
 * PSNR 33-34 dB and maxdiff 25-37 on host samples, Q90 gives 37-40 dB and 10-19, and
 * only Q95 reaches the 63A gate (PSNR >= 40 dB, max error <= 8/255) at 43 dB / 8-9.
 * The copies are encoded at the text-column size, so 612x816 is the ceiling (~170 KB)
 * and the cover is ~15 KB; written once, read many times. The panel has 16 gray levels
 * and Q90's 4-bit error is already <=1 level, but the gate is stated in 8/255, so the
 * quality follows the gate rather than talking itself into a looser one. */
#ifndef JPEG_QUALITY
#define JPEG_QUALITY 95
#endif

/* 标准亮度量化表（自然顺序，JPEG Annex K.1）。Standard luminance table, natural order. */
static const uint8_t kBaseLum[64] = {
    16, 11, 10, 16, 24, 40, 51, 61,
    12, 12, 14, 19, 26, 58, 60, 55,
    14, 13, 16, 24, 40, 57, 69, 56,
    14, 17, 22, 29, 51, 87, 80, 62,
    18, 22, 37, 56, 68, 109, 103, 77,
    24, 35, 55, 64, 81, 104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101,
    72, 92, 95, 98, 112, 100, 103, 99,
};

/* 之字形顺序：第 k 个位置对应的自然顺序下标。
 * Zigzag order: natural index of the k-th position. */
static const uint8_t kZigzag[64] = {
    0, 1, 8, 16, 9, 2, 3, 10,
    17, 24, 32, 25, 18, 11, 4, 5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63,
};

/* 标准霍夫曼表（Annex K.3.3.2），亮度 DC 与 AC。
 * Standard Huffman table (Annex K.3.3.2), luminance DC and AC. */
static const uint8_t kDcBits[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t kDcVals[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t kAcBits[16] = {0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03,
                                    0x05, 0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7D};
static const uint8_t kAcVals[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06,
    0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xA1, 0x08,
    0x23, 0x42, 0xB1, 0xC1, 0x15, 0x52, 0xD1, 0xF0, 0x24, 0x33, 0x62, 0x72,
    0x82, 0x09, 0x0A, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2A, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A, 0x43, 0x44, 0x45,
    0x46, 0x47, 0x48, 0x49, 0x4A, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
    0x5A, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x73, 0x74, 0x75,
    0x76, 0x77, 0x78, 0x79, 0x7A, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8A, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0xA2, 0xA3,
    0xA4, 0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6,
    0xB7, 0xB8, 0xB9, 0xBA, 0xC2, 0xC3, 0xC4, 0xC5, 0xC6, 0xC7, 0xC8, 0xC9,
    0xCA, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7, 0xD8, 0xD9, 0xDA, 0xE1, 0xE2,
    0xE3, 0xE4, 0xE5, 0xE6, 0xE7, 0xE8, 0xE9, 0xEA, 0xF1, 0xF2, 0xF3, 0xF4,
    0xF5, 0xF6, 0xF7, 0xF8, 0xF9, 0xFA,
};

/* 位写入器：MSB 先行，0xFF 后补 0x00（JPEG 字节填充）。
 * Bit writer: MSB first, 0x00 stuffed after 0xFF (JPEG byte stuffing). */
typedef struct {
    uint8_t *p;
    size_t cap;
    size_t len;
    uint32_t acc;
    int bits;
    bool ok;
} bw_t;

static void bw_put(bw_t *w, uint8_t b) {
    if (!w->ok) return;
    if (w->len >= w->cap) { w->ok = false; return; }
    w->p[w->len++] = b;
}

static void bw_bits(bw_t *w, uint32_t v, int n) {
    if (!w->ok || n <= 0) return;
    for (int i = n - 1; i >= 0; --i) {
        w->acc = (w->acc << 1) | ((v >> i) & 1u);
        if (++w->bits == 8) {
            const uint8_t b = (uint8_t)w->acc;
            bw_put(w, b);
            if (b == 0xFF) bw_put(w, 0x00);
            w->acc = 0;
            w->bits = 0;
        }
    }
}

static void bw_flush(bw_t *w) {
    if (!w->ok || w->bits == 0) return;
    const int pad = 8 - w->bits;
    w->acc = (w->acc << pad) | ((1u << pad) - 1u);
    const uint8_t b = (uint8_t)w->acc;
    bw_put(w, b);
    if (b == 0xFF) bw_put(w, 0x00);
    w->acc = 0;
    w->bits = 0;
}

static void bw_marker(bw_t *w, uint8_t m) {
    bw_put(w, 0xFF);
    bw_put(w, m);
}

static void bw_len(bw_t *w, unsigned len) {
    bw_put(w, (uint8_t)(len >> 8));
    bw_put(w, (uint8_t)len);
}

typedef struct {
    uint16_t code[256];
    uint8_t size[256];
} huff_t;

static void huff_build(huff_t *h, const uint8_t *bits, const uint8_t *vals) {
    memset(h, 0, sizeof(*h));
    int code = 0, k = 0;
    for (int l = 1; l <= 16; ++l) {
        for (int i = 0; i < bits[l - 1]; ++i) {
            h->code[vals[k]] = (uint16_t)code;
            h->size[vals[k]] = (uint8_t)l;
            ++code;
            ++k;
        }
        code <<= 1;
    }
}

static void emit_huff(bw_t *w, const huff_t *h, uint8_t sym) {
    if (h->size[sym] == 0) { w->ok = false; return; } /* 表里没有该符号，宁可整段失败 */
    bw_bits(w, h->code[sym], h->size[sym]);
}

/* 幅值类别：把 |v| 写成所需位数。Magnitude category: bit length of |v|. */
static int bit_len(int v) {
    if (v < 0) v = -v;
    int n = 0;
    while (v) { ++n; v >>= 1; }
    return n;
}

/* 分离式 8×8 DCT-II，float 精度足够（量化后取整，误差远小于 1 个量化级）。
 * Separable 8x8 DCT-II; float precision is ample (rounds to the same quantised level). */
static float s_cos[8][8];
static bool s_cos_ready;

static void cos_table(void) {
    if (s_cos_ready) return;
    for (int u = 0; u < 8; ++u)
        for (int x = 0; x < 8; ++x)
            s_cos[u][x] = cosf((float)((2 * x + 1) * u) * 3.14159265358979f / 16.0f);
    s_cos_ready = true;
}

static void fdct(const float *in, float *out) {
    cos_table();
    float tmp[64];
    for (int y = 0; y < 8; ++y)
        for (int u = 0; u < 8; ++u) {
            float s = 0;
            for (int x = 0; x < 8; ++x) s += in[y * 8 + x] * s_cos[u][x];
            tmp[y * 8 + u] = s;
        }
    for (int u = 0; u < 8; ++u)
        for (int v = 0; v < 8; ++v) {
            float s = 0;
            for (int y = 0; y < 8; ++y) s += tmp[y * 8 + u] * s_cos[v][y];
            const float cu = u ? 1.0f : 0.70710678118654752f;
            const float cv = v ? 1.0f : 0.70710678118654752f;
            out[v * 8 + u] = 0.25f * cu * cv * s;
        }
}

size_t jpeg_gray_encode(const uint8_t *gray, unsigned w, unsigned h,
                        uint8_t *out, size_t out_cap) {
    if (!gray || !out || !w || !h || w > 4096 || h > 4096) return 0;
    if (out_cap < 1024) return 0;

    uint8_t qt[64];
    for (int i = 0; i < 64; ++i) {
        int v = ((int)kBaseLum[i] * (200 - 2 * JPEG_QUALITY) + 50) / 100;
        if (v < 1) v = 1;
        if (v > 255) v = 255;
        qt[i] = (uint8_t)v;
    }

    huff_t dc, ac;
    huff_build(&dc, kDcBits, kDcVals);
    huff_build(&ac, kAcBits, kAcVals);

    bw_t bw = {out, out_cap, 0, 0, 0, true};

    /* SOI + APP0(JFIF) */
    bw_marker(&bw, 0xD8);
    bw_marker(&bw, 0xE0);
    bw_len(&bw, 16);
    bw_put(&bw, 'J'); bw_put(&bw, 'F'); bw_put(&bw, 'I'); bw_put(&bw, 'F');
    bw_put(&bw, 0);
    bw_put(&bw, 1); bw_put(&bw, 1);  /* version 1.1 */
    bw_put(&bw, 0);                  /* units: none */
    bw_put(&bw, 0); bw_put(&bw, 1);  /* X density 1 */
    bw_put(&bw, 0); bw_put(&bw, 1);  /* Y density 1 */
    bw_put(&bw, 0); bw_put(&bw, 0);  /* no thumbnail */

    /* DQT：8 位精度，表号 0，按之字形写出。DQT: 8-bit, table 0, zigzag order. */
    bw_marker(&bw, 0xDB);
    bw_len(&bw, 2 + 1 + 64);
    bw_put(&bw, 0x00);
    for (int k = 0; k < 64; ++k) bw_put(&bw, qt[kZigzag[k]]);

    /* SOF0：baseline、8 位、单分量、采样 1x1（4:0:0 的自然表达）。 */
    bw_marker(&bw, 0xC0);
    bw_len(&bw, 2 + 6 + 3);
    bw_put(&bw, 8);
    bw_put(&bw, (uint8_t)(h >> 8)); bw_put(&bw, (uint8_t)h);
    bw_put(&bw, (uint8_t)(w >> 8)); bw_put(&bw, (uint8_t)w);
    bw_put(&bw, 1);      /* components */
    bw_put(&bw, 1);      /* id */
    bw_put(&bw, 0x11);   /* H=1, V=1 */
    bw_put(&bw, 0);      /* Tq=0 */

    /* DHT：DC 表 0 */
    bw_marker(&bw, 0xC4);
    bw_len(&bw, 2 + 1 + 16 + 12);
    bw_put(&bw, 0x00);
    for (int i = 0; i < 16; ++i) bw_put(&bw, kDcBits[i]);
    for (int i = 0; i < 12; ++i) bw_put(&bw, kDcVals[i]);

    /* DHT：AC 表 0 */
    bw_marker(&bw, 0xC4);
    bw_len(&bw, 2 + 1 + 16 + 162);
    bw_put(&bw, 0x10);
    for (int i = 0; i < 16; ++i) bw_put(&bw, kAcBits[i]);
    for (int i = 0; i < 162; ++i) bw_put(&bw, kAcVals[i]);

    /* SOS：单分量，DC/AC 都用表 0，频谱 0..63，逐位精度 0。 */
    bw_marker(&bw, 0xDA);
    bw_len(&bw, 2 + 1 + 2 + 3);
    bw_put(&bw, 1);
    bw_put(&bw, 1);
    bw_put(&bw, 0x00);
    bw_put(&bw, 0);
    bw_put(&bw, 63);
    bw_put(&bw, 0);

    int prev_dc = 0;
    for (unsigned by = 0; by < h; by += 8) {
        for (unsigned bx = 0; bx < w; bx += 8) {
            float blk[64];
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) {
                    const unsigned sy = by + (unsigned)y, sx = bx + (unsigned)x;
                    /* 边缘补 128（DCT 中性值），避免右/下边缘被拉黑。 */
                    blk[y * 8 + x] = (float)((sy < h && sx < w) ? gray[(size_t)sy * w + sx] : 128) - 128.0f;
                }
            float coef[64];
            fdct(blk, coef);
            int q[64];
            for (int k = 0; k < 64; ++k) q[k] = (int)lroundf(coef[k] / (float)qt[k]);

            const int diff = q[0] - prev_dc;
            prev_dc = q[0];
            const int dcat = bit_len(diff);
            emit_huff(&bw, &dc, (uint8_t)dcat);
            if (dcat) bw_bits(&bw, diff < 0 ? (uint32_t)(diff - 1) : (uint32_t)diff, dcat);

            int run = 0;
            for (int k = 1; k < 64; ++k) {
                const int v = q[kZigzag[k]];
                if (!v) {
                    if (++run == 16) { emit_huff(&bw, &ac, 0xF0); run = 0; }
                    continue;
                }
                const int cat = bit_len(v);
                emit_huff(&bw, &ac, (uint8_t)((run << 4) | cat));
                bw_bits(&bw, v < 0 ? (uint32_t)(v - 1) : (uint32_t)v, cat);
                run = 0;
            }
            if (run) emit_huff(&bw, &ac, 0x00); /* EOB */
            if (!bw.ok) return 0;
        }
    }

    bw_flush(&bw);
    bw_marker(&bw, 0xD9); /* EOI */
    if (!bw.ok) return 0;
    return bw.len;
}
