/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：封面 4bpp 缩略图。见 book_cover_thumb.h。
 * English: 4bpp cover thumbnails; see book_cover_thumb.h.
 */
#include "book_cover_thumb.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "sidecar.h"

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint64_t file_size;
    int64_t modified;
    uint64_t path_hash;
    uint64_t text_hash;
    uint32_t packed_bytes;
    uint32_t reserved;
} thumb_header_t;

#define THUMB_VERSION 1u

static bool thumb_path(const char* book, unsigned w, unsigned h, char* out, size_t cap) {
    char name[40];
    if (snprintf(name, sizeof(name), "cover-%ux%u.bin", w, h) >= (int)sizeof(name)) return false;
    return sidecar_book_file(book, name, out, cap);
}

bool book_cover_thumb_read(const char* book_path, unsigned width, unsigned height,
                           uint64_t file_size, int64_t modified,
                           uint64_t path_hash, uint64_t text_hash, uint8_t* out) {
    if (!book_path || !out || !width || !height) return false;
    char path[224];
    if (!thumb_path(book_path, width, height, path, sizeof(path))) return false;
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    thumb_header_t h;
    const uint32_t packed = (width * height + 1u) / 2u;
    bool ok = fread(&h, 1, sizeof(h), f) == sizeof(h) &&
        h.magic == BOOK_THUMB_MAGIC && h.version == THUMB_VERSION &&
        h.width == width && h.height == height &&
        h.file_size == file_size && h.modified == modified &&
        h.path_hash == path_hash && h.text_hash == text_hash &&
        h.packed_bytes == packed;
    if (ok) {
        uint8_t* buf = out;
        size_t left = packed;
        while (left) {
            const size_t n = fread(buf, 1, left, f);
            if (n == 0) { ok = false; break; }
            buf += n;
            left -= n;
        }
    }
    fclose(f);
    if (!ok) return false;
    // 解包为 8bpp（nibble*17）；高半字节是偶数像素。倒序展开，避免覆盖未读的 nibble。
    const uint8_t* src = out;
    // 原始 packed 数据已读进 out 的前 packed 字节；从尾部倒序展开，避免覆盖未读的 nibble。
    for (int i = (int)(width * height) - 1; i >= 0; --i) {
        const uint8_t byte = src[i >> 1];
        const uint8_t nib = (i & 1) ? (byte & 0x0f) : (byte >> 4);
        out[i] = (uint8_t)(nib * 17u);
    }
    return true;
}

bool book_cover_thumb_write(const char* book_path, unsigned width, unsigned height,
                            uint64_t file_size, int64_t modified,
                            uint64_t path_hash, uint64_t text_hash, const uint8_t* gray) {
    if (!book_path || !gray || !width || !height) return false;
    char path[224], tmp[240];
    if (!thumb_path(book_path, width, height, path, sizeof(path))) return false;
    FILE* f = sidecar_atomic_begin(path, tmp, sizeof(tmp));
    if (!f) return false;
    const thumb_header_t h = {
        .magic = BOOK_THUMB_MAGIC, .version = THUMB_VERSION,
        .width = width, .height = height,
        .file_size = file_size, .modified = modified,
        .path_hash = path_hash, .text_hash = text_hash,
        .packed_bytes = (width * height + 1u) / 2u,
    };
    bool ok = fwrite(&h, 1, sizeof(h), f) == sizeof(h);
    uint8_t pair[2];
    for (uint32_t i = 0; ok && i < width * height; i += 2) {
        pair[0] = (uint8_t)(gray[i] >> 4);
        if (i + 1 < width * height) {
            pair[1] = (uint8_t)(gray[i + 1] >> 4);
            ok = fwrite(pair, 1, 2, f) == 2;
        } else {
            ok = fwrite(pair, 1, 1, f) == 1;
        }
    }
    if (!ok || !sidecar_atomic_commit(f, path, tmp)) {
        if (!ok) sidecar_atomic_abort(f, tmp);
        return false;
    }
    return true;
}
