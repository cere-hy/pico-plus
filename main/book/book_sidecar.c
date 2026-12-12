/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：Sidecar 字体副文件的后台生成器。见 book_sidecar.h。
 * English: Background builder for the font sidecar; see book_sidecar.h.
 */
#include "book_sidecar.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "book_epub.h"
#include "font_subset.h"
#include "html_text.h"
#include "sidecar.h"
#include "ttf_font.h"
#include "book_title.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

static const char* TAG = "sidecar";

static TaskHandle_t s_task;
static volatile bool s_stop;
static char s_book[224];
static char s_font[160];
static uint8_t* s_bmp;
static volatile bool s_running;

static int fd_read(void* ctx, uint32_t off, void* dst, uint32_t len) {
    int fd = *(int*)ctx;
    if (lseek(fd, (off_t)off, SEEK_SET) < 0) return -1;
    uint8_t* p = (uint8_t*)dst;
    while (len) {
        ssize_t n = read(fd, p, len);
        if (n <= 0) return -1;
        p += n;
        len -= (uint32_t)n;
    }
    return 0;
}

static void* psram_alloc(size_t n) {
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

/* UTF-8 状态机：跨块边界不漏字，非法序列丢一个字节后重同步。
 * UTF-8 state machine: no code point lost at block boundaries; resync after bad bytes. */
typedef struct {
    uint32_t cp;
    int need;
    int have;
} utf8_state_t;

static void utf8_feed(utf8_state_t* st, const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const uint8_t b = p[i];
        if (st->need == 0) {
            if (b < 0x80) { font_subset_set(s_bmp, b); continue; }
            if ((b & 0xe0) == 0xc0) { st->cp = b & 0x1f; st->need = 1; }
            else if ((b & 0xf0) == 0xe0) { st->cp = b & 0x0f; st->need = 2; }
            else if ((b & 0xf8) == 0xf0) { st->cp = b & 0x07; st->need = 3; }
            else { st->need = 0; }
            st->have = 0;
            continue;
        }
        if ((b & 0xc0) != 0x80) { st->need = 0; st->have = 0; continue; }
        st->cp = (st->cp << 6) | (b & 0x3f);
        if (++st->have == st->need) {
            font_subset_set(s_bmp, st->cp);
            st->need = 0;
            st->have = 0;
        }
    }
}

/* 副文件不只要能排正文：阅读页的页码、书名、标点也走这套字。种子集把 UI 必需字符
 * 先放进去，避免“正文齐全但标题缺字”这种最显眼的缺口。
 * The sidecar must also draw page numbers, the title and punctuation; seed them first. */
static void seed_charset(const char* book) {
    for (uint32_t cp = 32; cp < 127; ++cp) font_subset_set(s_bmp, cp);
    static const char punct[] = "，。、；：？！“”‘’（）《》〈〉【】—…·「」『』";
    utf8_feed(&(utf8_state_t){0}, (const uint8_t*)punct, strlen(punct));
    static const char ui[] = "第页共章卷部册页";
    utf8_feed(&(utf8_state_t){0}, (const uint8_t*)ui, strlen(ui));
    char title[160];
    if (book_title_from_path(book, title, sizeof(title))) {
        utf8_feed(&(utf8_state_t){0}, (const uint8_t*)title, strlen(title));
    }
}

static bool scan_txt(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    uint8_t* buf = heap_caps_malloc(32768, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) { fclose(f); return false; }
    utf8_state_t st = {0};
    size_t n;
    while (!s_stop && (n = fread(buf, 1, 32768, f)) > 0) {
        utf8_feed(&st, buf, n);
        if (sidecar_yield_pending()) {
            sidecar_yield_finish();
            vTaskDelay(pdMS_TO_TICKS(120));
        }
    }
    heap_caps_free(buf);
    fclose(f);
    return true;
}

static bool scan_epub(const char* path) {
    book_epub_t* book = NULL;
    if (book_epub_open(path, &book) != ESP_OK || !book) return false;
    const size_t chapters = book_epub_chapter_count(book);
    size_t done = 0;
    for (size_t i = 0; i < chapters && !s_stop; ++i) {
        html_text_t text = {0};
        if (book_epub_load(book, i, &text) == ESP_OK && text.utf8 && text.len) {
            utf8_feed(&(utf8_state_t){0}, (const uint8_t*)text.utf8, text.len);
            ++done;
        }
        html_text_free(&text);
        if ((i & 7u) == 7u) {
            ESP_LOGI(TAG, "gen scan %u/%u chars=%u", (unsigned)(i + 1),
                     (unsigned)chapters, (unsigned)font_subset_count(s_bmp));
        }
        // 翻页请求到达即让位：SD 总线不能与绘制抢。
        if (sidecar_yield_pending()) {
            sidecar_yield_finish();
            vTaskDelay(pdMS_TO_TICKS(120));
        }
        if (i % 24u == 23u) vTaskDelay(1);   // 让 IDLE/UI 有窗口 / give the UI a slot
    }
    book_epub_close(book);
    ESP_LOGI(TAG, "gen scan done %u/%u chars=%u", (unsigned)done,
             (unsigned)chapters, (unsigned)font_subset_count(s_bmp));
    return done > 0;
}

static void book_stem(const char* path, char* out, size_t cap) {
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    strlcpy(out, base, cap);
    char* dot = strrchr(out, '.');
    if (dot) *dot = 0;
}

static bool sidecar_fresh(const char* book, const char* font) {
    char path[224];
    if (!sidecar_book_file(book, SIDECAR_FONTCACHE, path, sizeof(path))) return false;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    int fd_ctx = fd;
    const font_subset_io_t io = { fd_read, NULL, NULL, &fd_ctx };
    font_subset_meta_t meta;
    char stem[128];
    book_stem(book, stem, sizeof(stem));
    const bool ok = font_subset_read_meta(&io, &meta) &&
        meta.font_fp == sidecar_font_fp(font) &&
        meta.book_tag == font_subset_book_tag(stem);
    close(fd);
    return ok;
}

/* 每 200 个字形让一次位：sd 总线交回渲染，s_stop 则中止。
 * Every 200 glyphs: give the SD bus back to rendering; abort when asked to stop. */
static bool gen_yield(void* ctx) {
    (void)ctx;
    if (s_stop) return false;
    vTaskDelay(1);
    return true;
}

static bool build_and_write(const char* book, const char* font) {
    const uint32_t chars = font_subset_count(s_bmp);
    if (chars == 0) {
        ESP_LOGW(TAG, "gen fail: empty charset");
        return false;
    }
    // 53 批：容量不再按“每字多少字节”猜。52 批真机就是死在 chars×520+192 KB
    // = 2.05 MB 这条估算上（gen fail: glyf size），而宿主因 cap=源字体大小+1MB 从没暴露。
    // 改成按 PSRAM 当前最大连续块取 3/4，上限 5 MB（与映射闸门同尺），下限 1 MB。
    // 53: stop guessing bytes per glyph. 52 died on chars*520+192 KB; the host never saw it
    // because it used source+1 MB. Take 3/4 of the largest PSRAM block, cap 5 MB, floor 1 MB.
    const size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint32_t cap = (uint32_t)(largest / 4u * 3u);
    if (cap < 1024u * 1024u) cap = 1024u * 1024u;
    if (cap > 5u * 1024u * 1024u) cap = 5u * 1024u * 1024u;
    uint8_t* out = NULL;
    uint32_t try_cap = cap;
    while (try_cap >= 1024u * 1024u) {
        out = heap_caps_malloc(try_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (out) { cap = try_cap; break; }
        try_cap = try_cap * 3u / 4u;
    }
    if (!out) {
        ESP_LOGW(TAG, "gen fail: out alloc %u KB (largest %u KB)",
                 (unsigned)(cap / 1024), (unsigned)(largest / 1024));
        return false;
    }
    ESP_LOGI(TAG, "gen cap %u KB for %u chars (largest %u KB)",
             (unsigned)(cap / 1024), (unsigned)chars, (unsigned)(largest / 1024));
    int fd = open(font, O_RDONLY);
    if (fd < 0) {
        heap_caps_free(out);
        ESP_LOGW(TAG, "gen fail: font open %s", font);
        return false;
    }
    struct stat st;
    const uint32_t size = stat(font, &st) == 0 ? (uint32_t)st.st_size : 0;
    char stem[128];
    book_stem(book, stem, sizeof(stem));

    int fd_ctx = fd;
    const font_subset_io_t io = { fd_read, psram_alloc, heap_caps_free, &fd_ctx };
    font_subset_stats_t st_stats;
    uint32_t out_len = 0;
    const bool ok = font_subset_build_ex(&io, size, font_subset_book_tag(stem),
                                         sidecar_font_fp(font), s_bmp, out, cap,
                                         &out_len, &st_stats, gen_yield, NULL);
    close(fd);
    if (!ok) {
        ESP_LOGW(TAG, "subset rebuild fail %s", st_stats.error ? st_stats.error : "build");
        ESP_LOGW(TAG, "gen fail: %s (glyphs=%u glyf=%u KB cap=%u KB gid=%u)",
                 st_stats.error ? st_stats.error : "build", (unsigned)st_stats.glyphs,
                 (unsigned)(st_stats.glyf_bytes / 1024), (unsigned)(st_stats.cap_bytes / 1024),
                 (unsigned)st_stats.last_gid);
        heap_caps_free(out);
        return false;
    }

    char final[224], tmp[240];
    if (!sidecar_book_file(book, SIDECAR_FONTCACHE, final, sizeof(final))) {
        heap_caps_free(out);
        return false;
    }
    FILE* f = sidecar_atomic_begin(final, tmp, sizeof(tmp));
    if (!f) {
        heap_caps_free(out);
        return false;
    }
    const bool wrote = fwrite(out, 1, out_len, f) == out_len;
    if (!wrote || !sidecar_atomic_commit(f, final, tmp)) {
        if (!wrote) sidecar_atomic_abort(f, tmp);
        ESP_LOGW(TAG, "gen fail: write %s", final);
        heap_caps_free(out);
        return false;
    }
    heap_caps_free(out);

    char sdr[224];
    if (sidecar_book_dir(book, sdr, sizeof(sdr))) sidecar_lru_touch(sdr);
    const char* slash = strrchr(book, '/');
    if (slash) {
        char root[224];
        const size_t n = (size_t)(slash - book);
        if (n < sizeof(root)) {
            memcpy(root, book, n);
            root[n] = 0;
            (void)sidecar_lru_trim(root);
        }
    }
    ESP_LOGI(TAG, "subset rebuild end %u KB", (unsigned)(out_len / 1024));
    ESP_LOGI(TAG, "gen ok %u KB glyphs=%u chars=%u missing=%u composite=%u fp=%08x tag=%08x",
             (unsigned)(out_len / 1024), (unsigned)st_stats.glyphs,
             (unsigned)st_stats.mapped, (unsigned)st_stats.missing,
             (unsigned)st_stats.composite, (unsigned)sidecar_font_fp(font),
             (unsigned)font_subset_book_tag(stem));
    return true;
}

static void build_task(void* arg) {
    (void)arg;
    sidecar_env_ready();
    seed_charset(s_book);
    const char* ext = strrchr(s_book, '.');
    bool scan_ok = false;
    if (ext && !strcasecmp(ext, ".epub")) scan_ok = scan_epub(s_book);
    else scan_ok = scan_txt(s_book);
    if (!scan_ok || s_stop) {
        ESP_LOGI(TAG, "gen stop (scan_ok=%d)", (int)scan_ok);
    } else {
        (void)build_and_write(s_book, s_font);
    }
    heap_caps_free(s_bmp);
    s_bmp = NULL;
    s_running = false;
    s_task = NULL;
    // 栈在 PSRAM，必须配套删除，否则会按内部堆去 free。
    vTaskDeleteWithCaps(NULL);
}

void book_sidecar_start(const char* book_path, const char* font_path) {
    if (!book_path || !font_path || !*book_path || !*font_path) return;
    if (!strcmp(font_path, TTF_FONT_BUILTIN) || !strcasecmp(font_path, "builtin")) {
        ESP_LOGI(TAG, "gen skip builtin");
        return;
    }
    struct stat st;
    if (stat(font_path, &st) != 0 || !S_ISREG(st.st_mode)) {
        ESP_LOGI(TAG, "gen skip font missing: %s", font_path);
        return;
    }
    book_sidecar_stop();
    if (s_task) {
        ESP_LOGW(TAG, "gen busy: previous build still running");
        return;
    }
    if (sidecar_fresh(book_path, font_path)) {
        ESP_LOGI(TAG, "gen skip fresh: %s", book_path);
        return;
    }
    s_bmp = heap_caps_calloc(1, FONT_SUBSET_BMP_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_bmp) {
        ESP_LOGW(TAG, "gen fail: charset alloc");
        return;
    }
    strlcpy(s_book, book_path, sizeof(s_book));
    strlcpy(s_font, font_path, sizeof(s_font));
    s_stop = false;
    s_running = true;
    // M4 判据要的就是这两行：`subset rebuild begin` / `end`，与字体切换一一对应。
    ESP_LOGI(TAG, "gen start %s", book_path);
    ESP_LOGI(TAG, "subset rebuild begin %s", book_path);
    // 52 真机把内部堆压到 7184 B（护栏 10908）；生成任务的栈不能从内部 RAM 拿。
    // The 52 run pushed internal free to 7184 B; the builder stack must live in PSRAM.
    if (xTaskCreateWithCaps(build_task, "sidecar_gen", 6144, NULL, 1, &s_task,
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGW(TAG, "gen fail: task");
        heap_caps_free(s_bmp);
        s_bmp = NULL;
        s_running = false;
        s_task = NULL;
    }
}

void book_sidecar_stop(void) {
    if (!s_task) return;
    s_stop = true;
    // 分片让位后，一次 SD 读最多 64 KB，4 秒足够走完当前片并看到 s_stop。
    for (int i = 0; i < 200 && s_task; ++i) vTaskDelay(pdMS_TO_TICKS(20));
    if (s_task) {
        // 任务卡在 ZIP 解压里时不能强杀（会漏 fd）；留给它自己收尾。
        ESP_LOGW(TAG, "gen stop timeout");
    }
}

bool book_sidecar_running(void) { return s_running; }
