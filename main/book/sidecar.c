/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：Sidecar 布局与写盘纪律的实现。见 sidecar.h 的红线与目录说明。
 * English: Sidecar layout and write discipline; see sidecar.h for the red lines and layout.
 */
#include "sidecar.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "book_progress.h"
#include "esp_log.h"

static const char* TAG = "sidecar";

/* 让位标志跨任务读写：置位用原子写，检查方只读一次。
 * The yield flag is cross-task: set with an atomic store, read once by the worker. */
static volatile bool s_yield;
static char s_yield_why[32];

static bool starts_with(const char* s, const char* prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

static bool is_book_name(const char* name) {
    size_t n = strlen(name);
    return (n >= 5 && !strcasecmp(name + n - 5, ".epub"))
        || (n >= 4 && !strcasecmp(name + n - 4, ".txt"));
}

bool sidecar_book_dir(const char* book_path, char* out, size_t cap) {
    if (!book_path || !out || cap == 0) return false;
    const char* slash = strrchr(book_path, '/');
    if (!slash) return false;
    const char* base = slash + 1;
    if (!is_book_name(base)) return false;
    const char* dot = strrchr(base, '.');
    if (!dot || dot == base) return false;
    const int n = snprintf(out, cap, "%.*s%.*s.sdr",
                           (int)(base - book_path), book_path, (int)(dot - base), base);
    return n > 0 && (size_t)n < cap;
}

bool sidecar_book_file(const char* book_path, const char* name, char* out, size_t cap) {
    char dir[224];
    if (!sidecar_book_dir(book_path, dir, sizeof(dir))) return false;
    const int n = snprintf(out, cap, "%s/%s", dir, name);
    return n > 0 && (size_t)n < cap;
}

bool sidecar_write_allowed(const char* path) {
    if (!path || !starts_with(path, "/sdcard/")) return false;
    if (starts_with(path, SIDECAR_DEVICE_DIR "/")) return true;
    // 逐段检查 `*.sdr`：既允许目录本身，也允许目录下的文件。
    const char* p = path;
    while (*p) {
        const char* slash = strchr(p, '/');
        const char* end = slash ? slash : p + strlen(p);
        const size_t len = (size_t)(end - p);
        if (len > 4 && len <= 255 && !strncasecmp(end - 4, ".sdr", 4)) return true;
        if (!slash) break;
        p = slash + 1;
    }
    return false;
}

/* 61 A：判定目录存在不能只看 `errno == EEXIST`。
 * 逐段建目录时，第一段就是挂载点本身（"/sdcard"）。VFS 把等长前缀特判成 "/"
 * （components/vfs/vfs.c translate_path），FatFS 的 f_mkdir("/") 把"根目录自身"判成
 * FR_INVALID_NAME（ff.c: follow_path 置 NS_NONAME → f_mkdir 返回 FR_INVALID_NAME），
 * 映射到 errno 是 EINVAL，不是 EEXIST。旧码因此在第一段就 return false，52 批起
 * `.sdr` / `.pico` 下的每一次写入（字体记忆、缩图缓存、封面缓存）全部静默失败。
 * 改为先 stat：已存在的目录直接跳过，只有真失败才留一行 errno。
 *
 * 61 A: never judge "directory exists" by errno == EEXIST alone. The first segment of
 * any absolute path is the mount point itself ("/sdcard"); VFS special-cases an exact
 * prefix match to "/", and FatFS reports the root itself as FR_INVALID_NAME (errno
 * EINVAL), not FR_EXIST. The old check bailed out on that first segment, silently
 * killing every .sdr/.pico write since batch 52. Stat first, skip what exists, and
 * leave one errno line when a real mkdir fails. */
static bool dir_exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool ensure_dir(const char* path) {
    char buf[224];
    const size_t len = strlen(path);
    if (len == 0 || len >= sizeof(buf)) return false;
    memcpy(buf, path, len + 1);
    for (char* p = buf + 1; *p; ++p) {
        if (*p != '/') continue;
        *p = '\0';
        if (!dir_exists(buf) && mkdir(buf, 0777) != 0 && errno != EEXIST) {
            // ENOENT = 挂载点还没准备好（掉卡/未挂载），不是建目录失败，不刷错误。
            // ENOENT means the mount point is not ready (card out / not mounted); that is
            // not a mkdir failure worth an error line.
            if (errno != ENOENT) ESP_LOGE(TAG, "mkdir %s errno=%d", buf, errno);
            *p = '/';
            return false;
        }
        *p = '/';
    }
    if (dir_exists(buf)) return true;
    if (mkdir(buf, 0777) == 0 || errno == EEXIST) return true;
    if (errno != ENOENT) ESP_LOGE(TAG, "mkdir %s errno=%d", buf, errno);
    return false;
}

void sidecar_env_ready(void) {
    // 61 A3：三个目录各建一次并把成功数落行（只在结果变化时打，避免每次开书刷屏）。
    // 61 A3: build the three directories and report how many succeeded; printed only
    // when the count changes so opening a book does not spam the console.
    int ok = 0;
    ok += ensure_dir(SIDECAR_CACHE_DIR) ? 1 : 0;
    ok += ensure_dir(SIDECAR_COVERS_DIR) ? 1 : 0;
    ok += ensure_dir(SIDECAR_USER_DIR) ? 1 : 0;
    static int s_env_ok = -1;
    if (ok != s_env_ok) {
        s_env_ok = ok;
        ESP_LOGI(TAG, "sidecar env: ready dirs=%d", ok);
    }
}

static bool ensure_parent(const char* path) {
    char buf[224];
    const size_t len = strlen(path);
    if (len == 0 || len >= sizeof(buf)) return false;
    memcpy(buf, path, len + 1);
    char* slash = strrchr(buf, '/');
    if (!slash || slash == buf) return false;
    *slash = '\0';
    return ensure_dir(buf);
}

FILE* sidecar_atomic_begin(const char* final_path, char* tmp, size_t cap) {
    if (!final_path || !tmp || cap == 0) return NULL;
    // 白名单是结构牙，不是建议：越界写直接拒绝并留日志，调用方拿到 NULL。
    if (!sidecar_write_allowed(final_path)) {
        ESP_LOGE(TAG, "write refused (not .sdr/.pico): %s", final_path);
        return NULL;
    }
    if (snprintf(tmp, cap, "%s.tmp", final_path) >= (int)cap) return NULL;
    if (!ensure_parent(final_path)) return NULL;
    FILE* file = fopen(tmp, "wb");
    if (!file) ESP_LOGW(TAG, "open tmp failed: %s (%d)", tmp, errno);
    return file;
}

bool sidecar_atomic_commit(FILE* file, const char* final_path, const char* tmp) {
    if (!file) return false;
    bool ok = fflush(file) == 0;
#ifdef ESP_PLATFORM
    if (ok && fsync(fileno(file)) != 0) ok = false;
#endif
    if (fclose(file) != 0) ok = false;
    if (!ok) {
        (void)remove(tmp);
        return false;
    }
    // FAT 对已存在目标的 rename 行为不一致，先删再改名；中间窗口由 tmp 兜底。
    if (remove(final_path) != 0 && errno != ENOENT) {
        (void)remove(tmp);
        return false;
    }
    if (rename(tmp, final_path) != 0) {
        (void)remove(tmp);
        return false;
    }
    return true;
}

void sidecar_atomic_abort(FILE* file, const char* tmp) {
    if (file) fclose(file);
    if (tmp) (void)remove(tmp);
}

void sidecar_yield_request(const char* why) {
    snprintf(s_yield_why, sizeof(s_yield_why), "%s", why ? why : "");
    s_yield = true;
}

bool sidecar_yield_pending(void) {
    return s_yield;
}

void sidecar_yield_finish(void) {
    s_yield = false;
}

static uint64_t file_size_of(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) ? (uint64_t)st.st_size : 0;
}

uint64_t sidecar_dir_bytes(const char* path) {
    DIR* dir = opendir(path);
    if (!dir) return 0;
    uint64_t total = 0;
    struct dirent* entry;
    char child[320];
    while ((entry = readdir(dir))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) >= (int)sizeof(child)) continue;
        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) total += sidecar_dir_bytes(child);
        else if (S_ISREG(st.st_mode)) total += (uint64_t)st.st_size;
    }
    closedir(dir);
    return total;
}

static bool remove_tree(const char* path, int depth) {
    struct stat st;
    if (stat(path, &st) != 0) return errno == ENOENT;
    if (!S_ISDIR(st.st_mode)) return unlink(path) == 0 || errno == ENOENT;
    if (depth > 3) return false;
    DIR* dir = opendir(path);
    if (!dir) return false;
    bool ok = true;
    struct dirent* entry;
    char child[320];
    while ((entry = readdir(dir))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) >= (int)sizeof(child)) {
            ok = false;
            continue;
        }
        if (!remove_tree(child, depth + 1)) ok = false;
    }
    closedir(dir);
    if (rmdir(path) != 0 && errno != ENOENT) ok = false;
    return ok;
}

void sidecar_lru_touch(const char* sdr_dir) {
    if (!sdr_dir) return;
    // newlib 在 IDF 下没有 utimes：用副文件自身的 mtime 当“最近使用”，
    // 以追加方式打开后立即关闭，不写入任何字节、不改内容。
    // No utimes under IDF: the sidecar file's own mtime is the use time; opening in
    // append mode and closing updates it without writing a byte.
    char path[320];
    if (snprintf(path, sizeof(path), "%s/%s", sdr_dir, SIDECAR_FONTCACHE) >= (int)sizeof(path)) return;
    FILE* f = fopen(path, "ab");
    if (f) fclose(f);
}

int sidecar_lru_trim(const char* books_root) {
    if (!books_root) return 0;
    int removed = 0;
    for (int pass = 0; pass < 8; ++pass) {
        DIR* dir = opendir(books_root);
        if (!dir) return removed;
        char oldest[320] = {0};
        time_t oldest_t = 0;
        int count = 0;
        struct dirent* entry;
        char child[320];
        while ((entry = readdir(dir))) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            const size_t n = strlen(entry->d_name);
            if (n <= 4 || strcasecmp(entry->d_name + n - 4, ".sdr")) continue;
            if (snprintf(child, sizeof(child), "%s/%s", books_root, entry->d_name) >= (int)sizeof(child)) continue;
            struct stat st;
            if (stat(child, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            char used[400];
            struct stat st_used;
            if (snprintf(used, sizeof(used), "%s/%s", child, SIDECAR_FONTCACHE) < (int)sizeof(used) &&
                stat(used, &st_used) == 0) st.st_mtime = st_used.st_mtime;
            ++count;
            if (oldest[0] == 0 || st.st_mtime < oldest_t) {
                oldest_t = st.st_mtime;
                snprintf(oldest, sizeof(oldest), "%s", child);
            }
        }
        closedir(dir);
        if (count <= SIDECAR_SDR_LIMIT || oldest[0] == 0) break;
        ESP_LOGI(TAG, "lru: drop %s (%d > %d)", oldest, count, SIDECAR_SDR_LIMIT);
        if (!remove_tree(oldest, 0)) break;
        ++removed;
    }
    return removed;
}

int sidecar_gc(const char* books_root) {
    if (!books_root) return 0;
    DIR* dir = opendir(books_root);
    if (!dir) return 0;
    int removed = 0;
    struct dirent* entry;
    char sdr[320];
    char stem[300];
    char book[340];
    while ((entry = readdir(dir))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        const size_t n = strlen(entry->d_name);
        if (n <= 4 || strcasecmp(entry->d_name + n - 4, ".sdr")) continue;
        if (snprintf(sdr, sizeof(sdr), "%s/%s", books_root, entry->d_name) >= (int)sizeof(sdr)) continue;
        if (snprintf(stem, sizeof(stem), "%.*s", (int)(n - 4), entry->d_name) >= (int)sizeof(stem)) continue;
        struct stat st;
        bool alive = false;
        const char* const exts[] = { ".epub", ".txt", ".EPUB", ".TXT" };
        for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]) && !alive; ++i) {
            if (snprintf(book, sizeof(book), "%s/%s%s", books_root, stem, exts[i]) >= (int)sizeof(book)) continue;
            alive = stat(book, &st) == 0 && S_ISREG(st.st_mode);
        }
        if (alive) continue;
        if (remove_tree(sdr, 0)) {
            ESP_LOGI(TAG, "gc: orphan sdr %s", entry->d_name);
            ++removed;
        }
    }
    closedir(dir);
    return removed;
}

void sidecar_remove_for_book(const char* book_path) {
    char dir[224];
    if (book_path && sidecar_book_dir(book_path, dir, sizeof(dir))) {
        if (remove_tree(dir, 0)) ESP_LOGI(TAG, "delete: sdr %s", dir);
        else ESP_LOGW(TAG, "delete: sdr failed %s", dir);
    }
    if (book_path) {
        (void)book_progress_forget(book_path);
        // 旧版旁挂：把扩展名换掉得到 `-list.bin`（书架列表封面），一并清掉。
        char legacy[260];
        const char* dot = strrchr(book_path, '.');
        if (dot && (size_t)(dot - book_path) + 10 < sizeof(legacy)) {
            snprintf(legacy, sizeof(legacy), "%.*s-list.bin", (int)(dot - book_path), book_path);
            (void)remove(legacy);
        }
    }
}

static uint64_t clear_dir(const char* path) {
    DIR* dir = opendir(path);
    if (!dir) return 0;
    uint64_t freed = 0;
    struct dirent* entry;
    char child[320];
    while ((entry = readdir(dir))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) >= (int)sizeof(child)) continue;
        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) freed += sidecar_dir_bytes(child);
        else if (S_ISREG(st.st_mode)) freed += (uint64_t)st.st_size;
        (void)remove_tree(child, 0);
    }
    closedir(dir);
    return freed;
}

uint64_t sidecar_clear_cache(const char* const* books_roots, int root_count) {
    uint64_t freed = 0;
    freed += clear_dir(SIDECAR_CACHE_DIR);
    freed += clear_dir(SIDECAR_COVERS_DIR);
    for (int r = 0; r < root_count; ++r) {
        const char* root = books_roots ? books_roots[r] : NULL;
        if (!root) continue;
        DIR* dir = opendir(root);
        if (!dir) continue;
        struct dirent* entry;
        char child[320];
        while ((entry = readdir(dir))) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            const size_t n = strlen(entry->d_name);
            if (n <= 4 || strcasecmp(entry->d_name + n - 4, ".sdr")) continue;
            if (snprintf(child, sizeof(child), "%s/%s", root, entry->d_name) >= (int)sizeof(child)) continue;
            // 只删副文件里的可再生产物；书签/摘要与目录本身留着。
            char path[400];
            if (snprintf(path, sizeof(path), "%s/%s", child, SIDECAR_FONTCACHE) < (int)sizeof(path)) {
                freed += file_size_of(path);
                (void)remove(path);
            }
            DIR* sdr = opendir(child);
            if (sdr) {
                struct dirent* item;
                while ((item = readdir(sdr))) {
                    if (strncmp(item->d_name, "cover-", 6) != 0) continue;
                    if (snprintf(path, sizeof(path), "%s/%s", child, item->d_name) >= (int)sizeof(path)) continue;
                    freed += file_size_of(path);
                    (void)remove(path);
                }
                closedir(sdr);
            }
        }
        closedir(dir);
    }
    ESP_LOGI(TAG, "clear: freed %u KB", (unsigned)(freed / 1024));
    return freed;
}

static void copy_once(const char* from, const char* to) {
    struct stat st;
    if (stat(from, &st) != 0 || !S_ISREG(st.st_mode)) return;
    if (stat(to, &st) == 0) return;
    FILE* in = fopen(from, "rb");
    if (!in) return;
    if (!ensure_parent(to)) { fclose(in); return; }
    char tmp[224];
    FILE* out = sidecar_atomic_begin(to, tmp, sizeof(tmp));
    if (!out) { fclose(in); return; }
    uint8_t buf[4096];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
    }
    fclose(in);
    if (ok) {
        if (sidecar_atomic_commit(out, to, tmp)) ESP_LOGI(TAG, "migrate: %s -> %s", from, to);
    } else {
        sidecar_atomic_abort(out, tmp);
    }
}

uint32_t sidecar_font_fp(const char* path) {
    struct stat st;
    if (!path || stat(path, &st) != 0) return 0;
    uint32_t h = 2166136261u;
    for (const unsigned char* q = (const unsigned char*)path; *q; ++q) { h ^= *q; h *= 16777619u; }
    h ^= (uint32_t)st.st_size;
    h *= 16777619u;
    h ^= (uint32_t)st.st_mtime;
    return h;
}

void sidecar_migrate_legacy(void) {
    sidecar_env_ready();
    // 只有用户写下的内容值得搬：摘抄与生词本。封面、索引、锁屏画布都可再生，不搬。
    copy_once(SIDECAR_LEGACY_DIR "/excerpts.txt", SIDECAR_USER_DIR "/excerpts.txt");
    copy_once(SIDECAR_LEGACY_DIR "/vocab.txt", SIDECAR_USER_DIR "/vocab.txt");
    copy_once(SIDECAR_LEGACY_DIR "/excerpt_view.txt", SIDECAR_USER_DIR "/excerpt_view.txt");
    copy_once(SIDECAR_LEGACY_DIR "/vocab_view.txt", SIDECAR_USER_DIR "/vocab_view.txt");
}
