/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：TF 卡文件入口、目录浏览及 USB/Wi-Fi 传输入口。
 * English: SD file entry, directory browser and USB/Wi-Fi transfer routes.
 * 用户修订：文件管理直接显示 WiFi、热点、USB 三个入口，不再包含在线书籍下载。
 * User revision: show direct WiFi, hotspot and USB routes, with no online book downloads.
 * 用户授权新输入法：文件改名使用共用九宫格/全键盘及常亮光标；离页释放候选。
 * Authorized keyboard revision: rename uses shared T9/QWERTY and a steady caret; exit frees candidates.
 * 用户修订：输入只刷新变化区域，布局切换局部灰阶，避免打字累计整屏清残影。
 * User revision: input refreshes changed regions; layout switches use local grayscale, without accumulating whole-page cleanup.
 */
#include "ui_avatar.h"
#include "book_cover_jobs.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "app.h"
#include "app_content_open.h"
#include "app_transfer_mode.h"
#include "app_mode.h"
#include "book_store.h"
#include "book_progress.h"
#include "sidecar.h"
#include "book_title.h"
#include "display.h"
#include "file_tree.h"
#include "read_pico_sd.h"
#include "read_pico_search.h"
#include "settings.h"
#include "ttf_font.h"
#include "app_font_context.h"
#include "ui_gesture.h"
#include "ui_kit.h"
#include "ui_text_input.h"
#include "ui_keyboard.h"
#include "e0470_epaper_waveform.h"
#include "esp_timer.h"
#include "ui_nav.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define FILE_MAX 96
#define FILE_ROWS 9
typedef struct { char path[288]; char name[128]; off_t size; bool is_dir; } file_item_t;
// 文件列表放 PSRAM：内部 RAM 已被静态占用到约 90%，而 BLE 控制器只能用内部 RAM，
// 列表这类大数组没必要跟它抢。
// The file list lives in PSRAM. Internal RAM is already around 90% statically used and the BLE
// controller can only use internal RAM, so a list this big has no business holding any of it.
static file_item_t *s_files;
static app_boot_mode_t s_boot_confirm = APP_BOOT_NORMAL;

static bool files_alloc(void) {
    if (!s_files)
        s_files = heap_caps_calloc(FILE_MAX, sizeof(file_item_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_files != NULL;
}
static int s_count, s_folder, s_page;
static int s_requested_folder = -1;
static int s_counts[3];
static bool s_scan_pending;
static int64_t s_space_poll_ms;
static char s_message[96];
static char s_dir[288] = "/sdcard";
static read_pico_sd_info_t s_sd;
// 29 批：写后置脏 + 算术修正。空间只被写操作改变，进页面不必盲扫 3 秒。
// dirty 置位后，界面每次读缓存都用 s_space_free 覆盖 free_bytes；换卡 / 重挂载 /
// 后台重算（space_valid 掉回 false）时作废修正，真值优先。
// Batch 29: mark dirty after a write and correct the cached free count arithmetically.
// Opening the page no longer rescans the whole FAT; only a precheck makes the value fresh.
static bool s_space_dirty;
static uint64_t s_space_free;
static uint64_t s_space_total;
// 卡在、挂不上、又不是超时，多半是文件系统本机不认（exFAT 之类）。这种卡仍然格得动，
// 所以卡片本身变成可点的：第一次点只是问，第二次点才真的格。
// A card is in the slot but will not mount and it is not a timeout: most likely a filesystem this
// firmware does not read, exFAT for instance. Such a card can still be formatted, so the card
// itself becomes a tap target -- the first tap asks, the second one does it.
static bool s_sd_format_confirm;
// 格式化尝试的反馈，显示在卡片的信息行上；为空时回到提示语。
// Feedback from a format attempt, shown on the card's info line; empty falls back to the hint.
static char s_sd_notice[64];
typedef enum { FILE_VIEW_LIST, FILE_VIEW_ACTIONS, FILE_VIEW_RENAME, FILE_VIEW_MOVE } file_view_t;
static file_view_t s_view;
static file_item_t s_selected;
static bool s_delete_confirm;
static int s_move_origin_folder, s_move_origin_page;
static char s_move_origin_dir[288];
static char s_editor[121], s_editor_ext[16], s_editor_notice[96];
static ui_text_edit_t s_editor_input;
// M 批 C①：目录扫描带 ctx，是为了在逐条 readdir 的循环里插导航采样点。
// ctx 允许为 NULL——移动视图进出、删除/重命名后的重扫这些微秒级小窗不采样，
// 传 NULL 即「本窗不采」，不是漏传：它们几毫秒就回去，主循环下一拍自会采到。
// M-batch C①: the scan carries ctx so a nav sample can be taken inside the readdir loop.
// NULL means "no sampling in this window" (microsecond-scale rescans after a move or a
// delete), not a missing argument - the loop samples again on its next tick.
static void scan_folder(int folder, app_ctx_t *ctx);

// 29 批门控：进页面不再同步重算空间。只有后台还没算完（NOT_FINISHED）时催一次——
// `refresh_space()` 在这条分支上只置 `space_urge` 立即返回，不读一个扇区
// （read_pico_sd.c:987）。已算过（OK）的卡一个字不调：上一次真值就在缓存里，
// 盲扫 3 秒换来的大概率是同一个数字。
// Batch 29 gate: opening the page never rescans. Only a still-pending backend is urged
// once, a path that just sets space_urge and returns without touching the FAT.
static void space_request_if_pending(void) {
    read_pico_sd_info_t info;
    if (read_pico_sd_get_info(&info) != ESP_OK || !info.mounted) return;
    if (info.space_error == ESP_ERR_NOT_FINISHED) (void)read_pico_sd_refresh_space();
}

// 29 批：界面读缓存时把写后修正值叠回去。卷变了（换卡 / 重挂载）或缓存被作废
// （space_valid 掉回 false，后台重算中）就丢弃修正——真值永远优先。
// Batch 29: overlay the post-write correction on every cache read. A changed volume or an
// invalidated cache discards the correction - the real value always wins.
static esp_err_t files_sd_read(void) {
    const esp_err_t err = read_pico_sd_get_info(&s_sd);
    if (!s_space_dirty) return err;
    if (!s_sd.space_valid) {
        s_space_dirty = false;
        s_space_free = 0;
        s_space_total = 0;
        return err;
    }
    // 只有脏标记、没有修正值（字节数取不到 / 写失败）：保留 dirty 等预检，别拿真值
    // 把「需要校准」这件事抹掉。
    if (s_space_total == 0) return err;
    if (s_sd.filesystem_bytes != s_space_total) {
        s_space_dirty = false;
        s_space_free = 0;
        s_space_total = 0;
        return err;
    }
    s_sd.free_bytes = s_space_free;
    return err;
}

// 29 批：写成功后立即修正缓存值（删除加回、复制扣减）。`sized == false` 表示取不到
// 精确字节数，只置脏，等预检重算；同卷 rename 不改变空间，不走这里。
// Batch 29: correct the cached free count right after a write. Without a precise byte
// count only the dirty bit is set and the next precheck recalibrates.
static void space_note_write(bool freed, bool sized, uint64_t bytes) {
    if (!sized || !s_sd.space_valid) {
        // 没有精确字节数：只留脏，不留会误导的修正值。
        s_space_dirty = true; s_space_free = 0; s_space_total = 0; return;
    }
    const uint64_t cap = s_sd.filesystem_bytes ? s_sd.filesystem_bytes : s_sd.capacity_bytes;
    if (cap == 0) { s_space_dirty = true; s_space_free = 0; s_space_total = 0; return; }
    // 脏但只有标记（total==0）时基值仍是真值，不能从 0 起算。
    uint64_t value = (s_space_dirty && s_space_total != 0) ? s_space_free : s_sd.free_bytes;
    if (freed) value = (bytes >= cap || value > cap - bytes) ? cap : value + bytes;
    else value = (bytes > value) ? 0 : value - bytes;
    s_space_dirty = true;
    s_space_free = value;
    s_space_total = s_sd.filesystem_bytes;
}

// 29 批：复制 / 移动前的空间预检门。三种结局：
//   OK            → 缓存可用，直接走既有 file_tree_copy 预检（不扫）
//   NOT_FINISHED  → 后台正在算，本次不执行、也不并行扫（会撞 begin_operation 的忙状态）
//   其他          → 卡不可用，交回既有错误路径
// 脏或未算过时在本线程同步算一次：这是用户主动动作，3 秒等待有明确预期，也是唯一
// 不引入新错误路径的选项——跳过预检会留半截文件，拒绝提示伤体验。
// Batch 29 precheck gate. Dirty or never-counted means one synchronous scan here: it is a
// user-initiated action with a visible wait, and the only option that neither skips the
// check nor leaves a half-written file. A still-pending backend is never scanned in parallel.
static esp_err_t space_precheck_ready(void) {
    read_pico_sd_get_info(&s_sd);
    if (!s_sd.mounted) return ESP_ERR_INVALID_STATE;
    if (s_sd.space_error == ESP_ERR_NOT_FINISHED) return ESP_ERR_NOT_FINISHED;
    if (s_sd.space_error != ESP_OK) return s_sd.space_error;
    if (s_sd.space_valid && !s_space_dirty) return ESP_OK;
    const esp_err_t err = read_pico_sd_refresh_space();
    if (err != ESP_OK) return err;
    read_pico_sd_get_info(&s_sd);
    if (!s_sd.space_valid) return ESP_ERR_INVALID_STATE;
    s_space_dirty = false;
    s_space_free = 0;
    s_space_total = 0;
    return ESP_OK;
}

static const char *const names[] = {"书籍", "图片", "字体", "TF 卡目录"};
static const char *folder_root(int folder) {
    if (folder == 0) return app_settings_books_dir();
    if (folder == 1) return "/sdcard/pictures";
    if (folder == 2) return app_settings_fonts_dir();
    return s_dir;
}
static int visible_rows(void) { return s_folder == 3 ? 7 : FILE_ROWS; }
static int root_rows(void) { return 5; }
// gen24.3 问题 3：恢复 gen10 原版 3 卡排版——二期 M1（提交 ba892c3）加第 4 张
// 「手机推送」卡后卡宽收窄至 154、右沿 676 冲出内容框 28px，且蓝牙不能传书、
// 该入口多余。删除第 4 卡，卡宽/步距/起始 X 完全恢复原版：3 卡 x=36/244/452，
// 宽 196，[36,648] 与内容框左右沿各 36px 对称、屏幕水平居中。
// gen24.3 problem 3: restore the gen10 3-card layout - phase-2 M1 (commit
// ba892c3) added a 4th "phone push" card, narrowing the cards to 154 and pushing
// the right edge to 676, 28px past the content box; Bluetooth cannot transfer
// books, so that entry was redundant. The 4th card is removed and the card
// width / stride / start X return to the original: 3 cards at x=36/244/452,
// width 196, [36,648] symmetric with the content box's edges (36px each side),
// horizontally centered on screen.
static EpdRect home_transfer_rect(int index) {
    return (EpdRect){36 + index * 208, 346, 196, 100};
}

// 存储卡卡片的位置，绘制与命中测试共用一份，免得两处各写一个坐标。
// The storage card's rect, shared by drawing and hit testing so the two cannot drift apart.
static EpdRect storage_card_rect(void) { return (EpdRect){36, 171, 612, 112}; }

// 需要格式化：卡在、没挂上、而且不是超时。超时是接触或供电问题，格式化解决不了，那种情况下
// 说"格式化可能可以解决"会把用户带偏。
// Needs formatting: the card is present, will not mount, and the failure is not a timeout. A
// timeout is a contact or power problem that formatting cannot fix, so offering it there would
// point the user at the wrong thing.
static bool sd_needs_format(void) { return s_sd.present && !s_sd.mounted && s_sd.needs_format; }

static void copy_utf8(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)src[n] & 0xc0) == 0x80) --n;
    }
    memcpy(dst, src, n); dst[n] = 0;
}

static bool is_book_path(const char *path) {
    const char *ext = strrchr(path, '.');
    return ext && (!strcasecmp(ext, ".epub") || !strcasecmp(ext, ".txt"));
}

static bool sibling_path(const char *name, char out[288]) {
    const char *slash = strrchr(s_selected.path, '/');
    if (!slash || strchr(name, '/') || strchr(name, '\\') || strchr(name, ':')) return false;
    size_t parent = (size_t)(slash - s_selected.path);
    if (!name[0] || name[0] == '.' || parent + 1 + strlen(name) >= 288) return false;
    memcpy(out, s_selected.path, parent);
    out[parent] = '/';
    strcpy(out + parent + 1, name);
    return true;
}

static void migrate_book_state(const char *old_path, const char *new_path, uint32_t size) {
    if (!is_book_path(old_path)) return;
    book_progress_t progress = {0};
    bool had_progress = book_progress_load(old_path, size, &progress);
    char last[BOOK_STORE_PATH_MAX] = {0};
    bool was_last = book_progress_last_path(last, sizeof(last)) && !strcmp(last, old_path);
    if (had_progress) (void)book_progress_save(new_path, &progress);
    (void)book_progress_forget(old_path);
    if (was_last) (void)book_progress_set_last_path(new_path);
    (void)book_title_clear(old_path);
}

static esp_err_t copy_selected_item(char out_name[128]) {
    const char *dot = s_selected.is_dir ? NULL : strrchr(s_selected.name, '.');
    size_t stem_len = dot && dot != s_selected.name ? (size_t)(dot - s_selected.name) : strlen(s_selected.name);
    char stem[100], candidate[128], destination[288];
    if (stem_len >= sizeof(stem)) stem_len = sizeof(stem) - 1;
    memcpy(stem, s_selected.name, stem_len); stem[stem_len] = 0;
    const char *ext = dot && dot != s_selected.name ? dot : "";
    for (int number = 1; number < 100; ++number) {
        int used = number == 1 ? snprintf(candidate, sizeof(candidate), "%s 副本%s", stem, ext) :
            snprintf(candidate, sizeof(candidate), "%s 副本 %d%s", stem, number, ext);
        if (used < 0 || used >= (int)sizeof(candidate)) return ESP_ERR_INVALID_SIZE;
        if (!sibling_path(candidate, destination)) return ESP_ERR_INVALID_ARG;
        struct stat exists;
        if (stat(destination, &exists) != 0) {
            if (errno == ENOENT) break;
            return ESP_FAIL;
        }
        if (number == 99) return ESP_ERR_INVALID_SIZE;
    }
    const esp_err_t ready = space_precheck_ready();
    if (ready != ESP_OK) return ready;
    file_tree_info_t tree = {0};
    const bool sized = file_tree_inspect(s_selected.path, &tree) == ESP_OK;
    esp_err_t err = file_tree_copy(s_selected.path, destination, s_sd.free_bytes);
    // 失败也可能已经写进去半截，置脏让下一次预检校准，不拿旧数字赌。
    if (err != ESP_OK) { s_space_dirty = true; s_space_free = 0; s_space_total = 0; return err; }
    space_note_write(false, sized, tree.bytes);
    copy_utf8(out_name, 128, candidate);
    book_store_notify_changed();
    return ESP_OK;
}

static bool rebased_path(const char *path, const char *old_path, const char *new_path,
                         char *out, size_t cap) {
    if (!file_tree_same_or_below(path, old_path)) return false;
    int n = snprintf(out, cap, "%s%s", new_path, path + strlen(old_path));
    return n >= 0 && (size_t)n < cap;
}

static bool moved_settings_fit(const char *old_path, const char *new_path) {
    char updated[288];
    const char *paths[] = {app_settings_books_dir(), app_settings_fonts_dir(),
        app_settings_system_font_path(), app_settings_font_path(), app_settings_wallpaper_path()};
    const size_t limits[] = {96, 96, 160, 160, 288};
    for (int i = 0; i < 5; ++i) {
        if (!file_tree_same_or_below(paths[i], old_path)) continue;
        if (!rebased_path(paths[i], old_path, new_path, updated, sizeof(updated)) ||
            strlen(updated) >= limits[i]) return false;
    }
    return true;
}

static void sync_moved_settings(const char *old_path, const char *new_path) {
    char updated[288];
    if (rebased_path(app_settings_books_dir(), old_path, new_path, updated, sizeof(updated)))
        (void)app_settings_set_books_dir(updated);
    if (rebased_path(app_settings_fonts_dir(), old_path, new_path, updated, sizeof(updated))) {
        (void)app_settings_set_fonts_dir(updated);
        ttf_font_scan();
    }
    if (rebased_path(app_settings_system_font_path(), old_path, new_path, updated, sizeof(updated))) {
        app_settings_set_system_font_path(updated);
        app_font_activate_system();
    }
    if (rebased_path(app_settings_font_path(), old_path, new_path, updated, sizeof(updated)))
        app_settings_set_font_path(updated);
    if (rebased_path(app_settings_wallpaper_path(), old_path, new_path, updated, sizeof(updated)))
        app_settings_set_wallpaper_path(updated);
}

static void notify_moved_tree(const char *old_path, const char *new_path, unsigned depth) {
    if (depth > 8) return;
    struct stat st;
    if (stat(new_path, &st)) return;
    if (S_ISREG(st.st_mode)) {
        migrate_book_state(old_path, new_path,
            st.st_size >= 0 && (uint64_t)st.st_size <= UINT32_MAX ? (uint32_t)st.st_size : 0);
        return;
    }
    if (!S_ISDIR(st.st_mode)) return;
    DIR *dir = opendir(new_path);
    if (!dir) return;
    char *paths = heap_caps_malloc(576, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!paths) { closedir(dir); return; }
    char *old_child = paths, *new_child = paths + 288;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        if (snprintf(old_child, 288, "%s/%s", old_path, entry->d_name) >= 288 ||
            snprintf(new_child, 288, "%s/%s", new_path, entry->d_name) >= 288) continue;
        notify_moved_tree(old_child, new_child, depth + 1);
    }
    free(paths);
    closedir(dir);
}

static void file_deleted(const char *path, bool directory, void *ctx) {
    (void)ctx;
    if (directory) return;
    if (is_book_path(path)) sidecar_remove_for_book(path);
    (void)book_title_clear(path);
    if (!strcmp(app_settings_system_font_path(), path)) {
        app_settings_set_system_font_path("");
        app_font_activate_system();
    }
    if (!strcmp(app_settings_font_path(), path)) app_settings_set_font_path("");
    if (!strcmp(app_settings_book_background_path(), path)) (void)app_settings_set_book_background_path("");
    if (!strcmp(app_settings_wallpaper_path(), path)) {
        app_settings_set_wallpaper_path("");
        app_settings_set_lock_style(0);
    }
}

static void repair_deleted_directories(void) {
    struct stat st;
    if (stat(app_settings_books_dir(), &st) || !S_ISDIR(st.st_mode)) {
        (void)mkdir("/sdcard/books", 0775);
        (void)app_settings_set_books_dir("/sdcard/books");
    }
    if (stat(app_settings_fonts_dir(), &st) || !S_ISDIR(st.st_mode)) {
        (void)mkdir("/sdcard/fonts", 0775);
        (void)app_settings_set_fonts_dir("/sdcard/fonts");
        ttf_font_scan();
    }
}

static void start_move(void) {
    s_move_origin_folder = s_folder;
    s_move_origin_page = s_page;
    copy_utf8(s_move_origin_dir, sizeof(s_move_origin_dir), s_dir);
    copy_utf8(s_dir, sizeof(s_dir), "/sdcard");
    s_folder = 3;
    s_view = FILE_VIEW_MOVE;
    scan_folder(3, NULL);  // C①：移动视图进出是小窗，不采
}

static void leave_move(bool changed) {
    s_folder = s_move_origin_folder;
    copy_utf8(s_dir, sizeof(s_dir), s_move_origin_dir);
    s_view = FILE_VIEW_LIST;
    scan_folder(s_folder >= 0 ? s_folder : 3, NULL);  // C①：退出移动视图小窗，不采
    if (!changed) s_page = s_move_origin_page;
}

static app_redraw_t move_selected(void) {
    const esp_err_t ready = space_precheck_ready();
    if (ready != ESP_OK) {
        snprintf(s_message, sizeof(s_message), ready == ESP_ERR_NOT_FINISHED ?
                 "空间统计中，请稍后再试" : "TF 卡不可用");
        return APP_REDRAW_PAGE;
    }
    char destination[288];
    if (snprintf(destination, sizeof(destination), "%s/%s", s_dir, s_selected.name) >= sizeof(destination)) {
        snprintf(s_message, sizeof(s_message), "目标路径过长"); return APP_REDRAW_PAGE;
    }
    if (!strcmp(destination, s_selected.path)) {
        snprintf(s_message, sizeof(s_message), "已在此文件夹"); return APP_REDRAW_PAGE;
    }
    if (!moved_settings_fit(s_selected.path, destination)) {
        snprintf(s_message, sizeof(s_message), "设置路径过长，无法移动"); return APP_REDRAW_PAGE;
    }
    esp_err_t err = file_tree_move(s_selected.path, destination);
    if (err != ESP_OK) {
        snprintf(s_message, sizeof(s_message), err == ESP_ERR_INVALID_STATE ? "目标已有同名项目" :
                 err == ESP_ERR_INVALID_ARG ? "不能移入自身文件夹" : "移动失败，请检查 TF 卡");
        return APP_REDRAW_PAGE;
    }
    sync_moved_settings(s_selected.path, destination);
    notify_moved_tree(s_selected.path, destination, 0);
    book_store_notify_changed();
    leave_move(true);
    snprintf(s_message, sizeof(s_message), "移动完成");
    return APP_REDRAW_PAGE;
}

void app_files_request_folder(int folder) {
    if (folder >= 0 && folder < 3) s_requested_folder = folder;
}

static bool supported(int folder, const char *name) {
    if (!name[0] || name[0] == '.' || !strncmp(name, "._", 2)) return false;
    const char *ext = strrchr(name, '.');
    if (!ext) return false;
    if (folder == 0) return !strcasecmp(ext, ".epub") || !strcasecmp(ext, ".txt");
    if (folder == 1) return !strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg") || !strcasecmp(ext, ".png");
    return !strcasecmp(ext, ".ttf") || !strcasecmp(ext, ".otf");
}

static int compare_files(const void *left, const void *right) {
    const file_item_t *a = left, *b = right;
    if (a->is_dir != b->is_dir) return a->is_dir ? -1 : 1;
    return strcasecmp(a->name, b->name);
}

static void scan_folder(int folder, app_ctx_t *ctx) {
    if (!files_alloc()) return;
    s_count = s_page = 0;
    s_message[0] = 0;
    (void)files_sd_read();
    if (!s_sd.mounted) { snprintf(s_message, sizeof(s_message), "TF 卡尚未挂载"); return; }
    const char *root = folder_root(folder);
    DIR *dir = opendir(root);
    if (!dir) { snprintf(s_message, sizeof(s_message), "目录不存在：%.60s", root); return; }
    struct dirent *entry;
    // M 批 C① 插点：Files 进入时的同步目录扫描是 3.1s 的大头，主循环在这段里停转。
    // 采样只折叠意图、不中断扫描（中断会留下半张列表），切页在扫描结束后由收敛窗补执行。
    // C① hook: the synchronous entry scan is most of the 3.1s head. Sampling only folds the
    // intent - aborting would leave a half-filled list; the switch lands after the scan.
    while (s_count < FILE_MAX && (entry = readdir(dir))) {
        if (ctx != NULL) (void)app_nav_probe(ctx, APP_NAV_SRC_FILES);
        if (entry->d_name[0] == '.' || !strncmp(entry->d_name, "._", 2)) continue;
        file_item_t *item = &s_files[s_count];
        if (snprintf(item->path, sizeof(item->path), "%s/%s", root, entry->d_name) >= sizeof(item->path)) continue;
        struct stat st;
        bool is_dir = false, is_file = false;
        if (!stat(item->path, &st)) {
            is_dir = S_ISDIR(st.st_mode);
            is_file = S_ISREG(st.st_mode);
            item->size = st.st_size;
        } else {
            DIR *probe = opendir(item->path);
            if (probe) { is_dir = true; item->size = 0; closedir(probe); }
        }
        if (!is_dir && !is_file) continue;
        if (s_view == FILE_VIEW_MOVE && !is_dir) continue;
        if (folder != 3 && (!is_file || !supported(folder, entry->d_name))) continue;
        if (strnlen(entry->d_name, sizeof(item->name)) >= sizeof(item->name)) continue;
        strcpy(item->name, entry->d_name);
        item->is_dir = is_dir;
        ++s_count;
    }
    closedir(dir);
    qsort(s_files, s_count, sizeof(s_files[0]), compare_files);
    if (folder >= 0 && folder < 3) s_counts[folder] = s_count;
}

static void rescan_current(void) {
    scan_folder(s_folder >= 0 ? s_folder : 3, NULL);  // C①：删除/重命名后重扫，小窗不采
}

static int count_root(int folder, app_ctx_t *ctx) {
    if (!s_sd.mounted) return 0;
    DIR *dir = opendir(folder_root(folder));
    if (!dir) return 0;
    int count = 0;
    struct dirent *entry;
    // 三个根目录的计数扫描同样是同步长活（:700 三连叫），同一个插点原语。
    // The three root counts are synchronous too (called three times at :700), same hook.
    while ((entry = readdir(dir))) {
        if (ctx != NULL) (void)app_nav_probe(ctx, APP_NAV_SRC_FILES);
        if (supported(folder, entry->d_name)) ++count;
    }
    closedir(dir);
    return count;
}

// 列表行的文件夹 / 文档图标，来自 Lucide；盒子 46 像素，中心对到原来的图形中心。
// Lucide folder / file marks for list rows; a 46 px box centred on the old artwork.
#define FILE_ICON_PX 46

static void file_icon(uint8_t *fb, int x, int y, bool folder) {
    ui_draw_icon(
        fb, x + 21, y + 21, FILE_ICON_PX,
        folder ? UI_ICON_FOLDER : UI_ICON_FILE, UI_GRAY_BLACK
    );
}

static void file_detail(char *dst, size_t cap, const file_item_t *item) {
    if (item->is_dir) snprintf(dst, cap, "文件夹");
    else if (item->size >= 1024 * 1024) snprintf(dst, cap, "%.1f MB", item->size / 1048576.0);
    else if (item->size >= 1024) snprintf(dst, cap, "%.1f KB", item->size / 1024.0);
    else snprintf(dst, cap, "%lld B", (long long)item->size);
}

// 文件列表的分隔线保持两像素，墨水屏上比浅色发丝线更容易辨认。
// Two-pixel file dividers stay legible on the panel without changing the layout.
static void file_rule(uint8_t *fb, int x, int y, int width) {
    ui_draw_separator(fb, y, x, width, 0x60);
}

// 大卡片用双层描边，避免单像素浅灰线在低对比度屏上消失。
// Double-stroke large cards so their outlines survive low-contrast E-ink rendering.
static void file_card_border(uint8_t *fb, EpdRect rect, int radius) {
    ui_draw_control_frame(fb, rect, radius, 0x50);
}

static void fit_name(char *name, int px, int width) {
    while (*name && ttf_text_width_px(ui_text_effective_px(px), name) > width) {
        size_t n = strlen(name) - 1;
        while (n && ((unsigned char)name[n] & 0xc0) == 0x80) --n;
        name[n] = 0;
    }
}



static void editor_start(void) {
    if (strlen(s_selected.name) >= sizeof(s_editor)) {
        snprintf(s_message, sizeof(s_message), "名称过长，无法在设备上编辑");
        return;
    }
    copy_utf8(s_editor, sizeof(s_editor), s_selected.name);
    s_editor_ext[0] = 0;
    char *dot = strrchr(s_editor, '.');
    if (!s_selected.is_dir && dot && dot != s_editor) {
        copy_utf8(s_editor_ext, sizeof(s_editor_ext), dot);
        *dot = 0;
    }
    ui_text_edit_init(&s_editor_input, s_editor, sizeof(s_editor));
    s_editor_notice[0] = 0;
    ui_keyboard_begin(&s_editor_input, false);
    s_view = FILE_VIEW_RENAME;
}







static void render_actions(uint8_t *fb) {
    // S03：保留当前目录作背景，只叠加文件操作底部面板。/ S03: keep the directory visible and overlay a file-action sheet.
    EpdRect sheet = {20, 430, 644, 626};
    ui_fill_round_rect(fb, sheet, 28, UI_GRAY_WHITE);
    file_card_border(fb, sheet, 28);
    ui_fill_round_rect(fb, (EpdRect){604, 454, 38, 38}, 19, 0xe0);
    ui_text_vc(fb, 623, 473, 24, "×", EPD_DRAW_ALIGN_CENTER, false);
    char name[128]; copy_utf8(name, sizeof(name), s_selected.name); fit_name(name, 28, 540);
    file_icon(fb, 48, 467, s_selected.is_dir);
    ui_text(fb, 102, 462, 28, name, EPD_DRAW_ALIGN_LEFT, false);
    char detail[48]; file_detail(detail, sizeof(detail), &s_selected);
    ui_text(fb, 102, 507, 20, detail, EPD_DRAW_ALIGN_LEFT, false);
    char path[128]; copy_utf8(path, sizeof(path), s_selected.path); fit_name(path, 19, 585);
    ui_text(fb, 50, 552, 19, path, EPD_DRAW_ALIGN_LEFT, false);
    file_rule(fb, 42, 590, 600);
    if (s_message[0]) ui_text(fb, 50, 608, 20, s_message, EPD_DRAW_ALIGN_LEFT, false);
    if (s_delete_confirm) {
        ui_text_vc(fb, 342, 712, s_selected.is_dir ? 23 : 28,
                   s_selected.is_dir ? "将删除文件夹内所有内容，无法恢复" : "删除后无法恢复，是否继续？",
                   EPD_DRAW_ALIGN_CENTER, false);
        ui_draw_button(fb, (EpdRect){50, 788, 278, 76}, "取消", false);
        ui_draw_button(fb, (EpdRect){356, 788, 278, 76}, "确认删除", true);
    } else {
        static const char *labels[] = {"重命名", "复制", "移动", "删除"};
        for (int i = 0; i < 4; ++i) {
            EpdRect button = {40 + (i % 2) * 312, 648 + (i / 2) * 122, 292, 100};
            ui_fill_round_rect(fb, button, 20, 0xe8);
            ui_draw_control_frame(fb, button, 20, 0x60);
            ui_text_vc(fb, button.x + button.width / 2, button.y + 50, 25,
                       labels[i], EPD_DRAW_ALIGN_CENTER, false);
        }
        ui_text_vc(fb, 342, 900, 20, "长按文件或文件夹打开操作", EPD_DRAW_ALIGN_CENTER, false);
        ui_fill_round_rect(fb, (EpdRect){40, 930, 604, 76}, 26, 0xe0);
        ui_text_vc(fb, 342, 968, 23, "取消", EPD_DRAW_ALIGN_CENTER, false);
    }
}

static void render_rename(uint8_t *fb) {
    ui_nav_back(fb, 36, 79);
    ui_text_vc(fb, 342, 107, 34, "重命名", EPD_DRAW_ALIGN_CENTER, false);
    ui_text_vc(fb, 646, 107, 25, "完成", EPD_DRAW_ALIGN_RIGHT, false);
    file_rule(fb, 36, 157, 612);
    ui_text(fb, 36, 202, 22, "文件名", EPD_DRAW_ALIGN_LEFT, false);
    EpdRect field = {36, 242, 612, 82};
    ui_text_input_draw(fb, &s_editor_input, field, 29, false, s_editor_ext);
    if (s_editor_notice[0]) ui_text_fixed_vc(fb, 36, 510, 22, s_editor_notice, EPD_DRAW_ALIGN_LEFT, false);
    ui_keyboard_draw(fb, 560);
}

static bool storage_space_valid(const read_pico_sd_info_t *info) {
    return info->mounted && info->space_valid && info->filesystem_bytes &&
           info->free_bytes<=info->filesystem_bytes && info->filesystem_bytes<=info->capacity_bytes;
}
static void storage_amount(char *text,size_t size,uint64_t bytes) {
    if (bytes>=1073741824ULL) snprintf(text,size,"%.2f GB",bytes/1073741824.0);
    else if (bytes>=1048576ULL) snprintf(text,size,"%.1f MB",bytes/1048576.0);
    else if (bytes) snprintf(text,size,"%.1f KB",bytes/1024.0);
    else snprintf(text,size,"0 MB");
}
static void storage_usage(const read_pico_sd_info_t *info,char *total,size_t total_size,char *usage,size_t usage_size) {
    storage_amount(total,total_size,info->space_valid?info->filesystem_bytes:info->capacity_bytes);
    // 26.9.20 S9(b)：挂载已发布、空间还在后台算，是**正常的两步发布中间态**，
    // 不是故障。以前这里只有一句「暂不可用，请重新进入此页」——用户会以为卡坏了。
    // 26.9.20 S9(b): "mounted, space still being counted" is the normal midpoint of the
    // two-step publish, not a fault. The old wording told the user to re-enter the page.
    if (!storage_space_valid(info)) {
        if (info->mounted && info->space_error==ESP_ERR_NOT_FINISHED) snprintf(usage,usage_size,"正在统计空间…");
        else snprintf(usage,usage_size,"空间统计暂不可用，请重新进入此页");
        return;
    }
    char used[24],available[24];
    storage_amount(used,sizeof(used),info->filesystem_bytes-info->free_bytes);
    storage_amount(available,sizeof(available),info->free_bytes);
    snprintf(usage,usage_size,"已用 %s · 可用 %s",used,available);
}
static void render(app_ctx_t *ctx, uint8_t *fb) {
    if (s_view == FILE_VIEW_ACTIONS) {
        file_view_t restore = s_view;
        s_view = FILE_VIEW_LIST;
        render(ctx, fb);
        s_view = restore;
        render_actions(fb);
        return;
    }
    (void)ctx;
    ui_clear_page(fb);
    ui_nav_status(fb);
    if (s_view == FILE_VIEW_RENAME) {
        render_rename(fb);
        ui_nav_draw(fb, 2);
        return;
    }
    if (s_folder >= 0) {
        ui_nav_back(fb, 36, 79);
        ui_text_vc(fb, 342, 107, 34, s_view == FILE_VIEW_MOVE ? "选择目标文件夹" : names[s_folder], EPD_DRAW_ALIGN_CENTER, false);
        char path[144];
        snprintf(path, sizeof(path), "TF卡%s", folder_root(s_folder) + 7);
        ui_text(fb, 36, 172, 20, path, EPD_DRAW_ALIGN_LEFT, false);
        int folders = 0, files = 0;
        for (int i = 0; i < s_count; ++i) s_files[i].is_dir ? ++folders : ++files;
        char summary[48]; snprintf(summary, sizeof(summary), "%d个文件夹 · %d个文件", folders, files);
        ui_text(fb, 648, 172, 20, summary, EPD_DRAW_ALIGN_RIGHT, false);
        file_rule(fb, 36, 202, 612);
        if (s_message[0]) ui_text(fb, 36, 238, 27, s_message, EPD_DRAW_ALIGN_LEFT, false);
        else if (!s_count) ui_text(fb, 36, 238, 27, "此目录还没有文件", EPD_DRAW_ALIGN_LEFT, false);
        for (int row = 0; row < visible_rows(); ++row) {
            int index = s_page * visible_rows() + row;
            if (index >= s_count) break;
            int y = 214 + row * 91;
            char name[128]; snprintf(name, sizeof(name), "%s", s_files[index].name);
            while (*name && ttf_text_width_px(ui_text_effective_px(23), name) > 450) {
                size_t n = strlen(name) - 1;
                while (n && ((unsigned char)name[n] & 0xc0) == 0x80) --n;
                name[n] = 0;
            }
            file_icon(fb, 48, y + 20, s_files[index].is_dir);
            ui_text(fb, 101, y + 11, 23, name, EPD_DRAW_ALIGN_LEFT, false);
            char detail[32]; file_detail(detail, sizeof(detail), &s_files[index]);
            ui_text(fb, 101, y + 49, 19, detail, EPD_DRAW_ALIGN_LEFT, false);
            const char *tag = !strcmp(s_files[index].path, app_settings_books_dir()) ? "书籍目录" :
                              !strcmp(s_files[index].path, app_settings_fonts_dir()) ? "字体目录" : NULL;
            if (tag) ui_text(fb, 588, y + 35, 18, tag, EPD_DRAW_ALIGN_RIGHT, false);
            ui_text(fb, 640, y + 30, 22, "›", EPD_DRAW_ALIGN_RIGHT, false);
            file_rule(fb, 101, y + 85, 547);
        }
        if (s_folder == 3) {
            ui_draw_control_frame(fb, (EpdRect){36, 875, 293, 76}, 8, UI_GRAY_BLACK);
            ui_draw_control_frame(fb, (EpdRect){355, 875, 293, 76}, 8, UI_GRAY_BLACK);
            ui_text(fb, 182, 897, 24, s_view == FILE_VIEW_MOVE ? "取消移动" : "设为书籍目录", EPD_DRAW_ALIGN_CENTER, false);
            ui_text(fb, 501, 897, 24, s_view == FILE_VIEW_MOVE ? "移动到此处" : "设为字体目录", EPD_DRAW_ALIGN_CENTER, false);
            if (s_message[0]) ui_text(fb, 36, 995, 22, s_message, EPD_DRAW_ALIGN_LEFT, false);
        }
        char page[32]; snprintf(page, sizeof(page), "%d / %d", s_page + 1, s_count ? (s_count + visible_rows() - 1) / visible_rows() : 1);
        ui_text(fb, 648, 1057, 22, page, EPD_DRAW_ALIGN_RIGHT, false);
    } else {
        ui_text(fb, 36, 91, 52, "文件", EPD_DRAW_ALIGN_LEFT, false);
        EpdRect storage = storage_card_rect();
        ui_fill_round_rect(fb, storage, 24, UI_GRAY_WHITE);
        file_card_border(fb, storage, 24);
        ui_text(fb, 58, 188, 27, "存储卡", EPD_DRAW_ALIGN_LEFT, false);
        char total[32], usage[80];
        if (s_sd.mounted) {
            storage_usage(&s_sd,total,sizeof(total),usage,sizeof(usage));
        } else if (sd_needs_format()) {
            // 卡在但读不了：说清是文件系统的问题，并给出可点的出路。
            // Present but unreadable: say the filesystem is the problem and offer the way out.
            snprintf(total, sizeof(total), "需要格式化");
            snprintf(usage, sizeof(usage), "%s", s_sd_notice[0] ? s_sd_notice
                     : (s_sd_format_confirm ? "将清空卡内全部数据，再点确认" : "格式化可能可以解决此问题"));
        } else {
            snprintf(total, sizeof(total), "未挂载");
            snprintf(usage, sizeof(usage), "请检查 TF 卡");
        }
        ui_text(fb, 624, 191, 21, total, EPD_DRAW_ALIGN_RIGHT, false);
        ui_text(fb, 58, 231, 19, usage, EPD_DRAW_ALIGN_LEFT, false);
        EpdRect capacity = {58, 263, 566, 6};
        ui_fill_round_rect(fb, capacity, 3, 0xa0);
        if (storage_space_valid(&s_sd)) {
            capacity.width = (int)((s_sd.filesystem_bytes - s_sd.free_bytes) * 566 / s_sd.filesystem_bytes);
            if (capacity.width > 0) ui_fill_round_rect(fb, capacity, 3, 0x68);
        }
        ui_text(fb, 42, 308, 21, "传输文件", EPD_DRAW_ALIGN_LEFT, false);
        // gen24.3 问题 3：恢复 gen10 原版 3 卡（WiFi/热点/USB）。第 4 项
        // 「手机推送 / 蓝牙发送」随 ba892c3 进入，但蓝牙不能传书，已删除；
        // 该功能入口在首页推流状态卡（gen18 deep-link，见 app_dashboard.c）。
        // gen24.3 problem 3: restore the gen10 3 cards (WiFi/hotspot/USB). The
        // 4th entry "phone push / Bluetooth send" arrived with ba892c3, but
        // Bluetooth cannot transfer books, so it is removed; that feature's
        // entry is the home push status card (gen18 deep-link, app_dashboard.c).
        static const char *const methods[] = {"WiFi 传输 / OTA 升级", "热点传输", "USB传输"};
        static const char *const details[] = {"同一网络", "连接设备热点", "连接电脑"};
        for (int i = 0; i < 3; ++i) {
            EpdRect card = home_transfer_rect(i);
            ui_fill_round_rect(fb, card, 20, UI_GRAY_WHITE);
            ui_draw_control_frame(fb, card, 20, UI_GRAY_BLACK);
            ui_text_vc(fb, card.x + card.width / 2, card.y + 35, i == 0 ? 17 : 21, methods[i],
                       EPD_DRAW_ALIGN_CENTER, false);
            ui_text_vc(fb, card.x + card.width / 2, card.y + 75, 19, details[i],
                       EPD_DRAW_ALIGN_CENTER, false);
        }
        char summary[48]; snprintf(summary, sizeof(summary), "根目录 · %d 项", s_count);
        ui_text(fb, 36, 482, 21, summary, EPD_DRAW_ALIGN_LEFT, false);
        ui_fill_round_rect(fb, (EpdRect){537, 458, 111, 50}, 23, UI_GRAY_WHITE);
        ui_draw_control_frame(fb, (EpdRect){537, 458, 111, 50}, 23, 0x70);
        ui_text_vc(fb, 592, 483, 19, "名称 ↑", EPD_DRAW_ALIGN_CENTER, false);
        int first = s_page * root_rows();
        int rows = s_count - first;
        if (rows > root_rows()) rows = root_rows();
        if (rows < 0) rows = 0;
        EpdRect list = {36, 520, 612, root_rows() * 91};
        ui_fill_round_rect(fb, list, 24, UI_GRAY_WHITE);
        file_card_border(fb, list, 24);
        if (!s_count) ui_text_vc(fb, 342, 565, 22, s_message[0] ? s_message : "根目录为空", EPD_DRAW_ALIGN_CENTER, false);
        for (int row = 0; row < root_rows(); ++row) {
            int index = first + row;
            if (index >= s_count) break;
            int y = 520 + row * 91;
            if (row) file_rule(fb, 96, y, 532);
            char name[128]; copy_utf8(name, sizeof(name), s_files[index].name); fit_name(name, 23, 430);
            file_icon(fb, 52, y + 24, s_files[index].is_dir);
            if (s_files[index].is_dir)
                ui_text_vc(fb, 101, y + 46, 23, name, EPD_DRAW_ALIGN_LEFT, false);
            else
                ui_text(fb, 101, y + 20, 23, name, EPD_DRAW_ALIGN_LEFT, false);
            char detail[32]; file_detail(detail, sizeof(detail), &s_files[index]);
            if (s_files[index].is_dir) ui_text_vc(fb, 628, y + 46, 24, "›", EPD_DRAW_ALIGN_RIGHT, false);
            else {
                ui_text(fb, 101, y + 55, 19, detail, EPD_DRAW_ALIGN_LEFT, false);
                ui_text_vc(fb, 624, y + 44, 22, "›", EPD_DRAW_ALIGN_RIGHT, false);
            }
        }
        if (s_count > root_rows()) {
            char page[24]; snprintf(page, sizeof(page), "%d / %d", s_page + 1,
                                     (s_count + root_rows() - 1) / root_rows());
            ui_text_vc(fb, 342, 1030, 20, page, EPD_DRAW_ALIGN_CENTER, false);
        }
    }
    ui_nav_draw(fb, 2);
    if (s_boot_confirm != APP_BOOT_NORMAL) app_boot_confirm_draw(fb, s_boot_confirm);
}

static void on_enter(app_ctx_t *ctx) {
    (void)ctx;
    s_folder = s_requested_folder; s_requested_folder = -1;
    s_view = FILE_VIEW_LIST;
    s_delete_confirm = false;
    s_boot_confirm = APP_BOOT_NORMAL;
    snprintf(s_dir, sizeof(s_dir), "/sdcard");
    s_page = 0; s_scan_pending = true;
    read_pico_sd_start_probe();
    if (files_sd_read()==ESP_OK && s_sd.mounted) {
        // 29 批：只有后台还在算（NOT_FINISHED）才催一次，已算过的卡不扫。
        space_request_if_pending(); (void)files_sd_read();
    }
    s_space_poll_ms=ctx->now_ms;
    s_sd_format_confirm = false;
    s_sd_notice[0] = 0;
    // C① 主插点（B2 验收对象）：进 Files 的同步目录扫描，3.1s 的大头就在这里。
    for (int i = 0; i < 3; ++i) s_counts[i] = count_root(i, ctx);
    if (s_folder >= 0) scan_folder(s_folder, ctx);
    else scan_folder(3, ctx);
}
static void on_media_lost(app_ctx_t *ctx) {
    (void)ctx; ui_keyboard_end(); s_folder = -1; s_count = 0; s_scan_pending = false;
    s_view = FILE_VIEW_LIST; s_delete_confirm = false;
    s_boot_confirm = APP_BOOT_NORMAL;
    memset(s_counts, 0, sizeof(s_counts)); (void)files_sd_read();
}
static void on_media_ready(app_ctx_t *ctx) {
    (void)ctx;
    s_scan_pending = true;
}
static app_redraw_t rename_paint(app_ctx_t *ctx, bool field);
static app_redraw_t on_tick(app_ctx_t *ctx) {
    if (s_view == FILE_VIEW_RENAME) {
        if (ctx->consumed) return APP_REDRAW_NONE;
        bool held = !ctx->released && ctx->touch && ctx->touch->touched && ctx->touch->count == 1;
        if (ui_keyboard_hold_tick(held, ctx->touch ? ctx->touch->x : 0,
            ctx->touch ? ctx->touch->y : 0, ctx->now_ms) == UI_KEYBOARD_CHANGED) return rename_paint(ctx, false);
        return ui_keyboard_idle_tick(ctx->touch && ctx->touch->touched, ctx->now_ms) == UI_KEYBOARD_CHANGED
            ? rename_paint(ctx, false) : APP_REDRAW_NONE;
    }
    if (!s_scan_pending) {
        // 26.9.20 S9(b)：空间由后台补算，界面只负责「到点看一眼、变了就重画」。
        // 500 ms 一次，纯读缓存结构（不碰 FAT 表），所以不会把界面拖住。
        // 26.9.20 S9(b): the space arrives from the background task; the UI only glances
        // every 500 ms and repaints on change. It reads cached fields, never the FAT.
        if (s_sd.mounted && !s_sd.space_valid && ctx->now_ms - s_space_poll_ms >= 500) {
            s_space_poll_ms = ctx->now_ms;
            read_pico_sd_info_t previous = s_sd;
            (void)files_sd_read();
            if (previous.space_valid != s_sd.space_valid || previous.free_bytes != s_sd.free_bytes)
                return APP_REDRAW_PAGE;
        }
        if (s_folder<0 && s_sd.mounted && !(ctx->touch && ctx->touch->touched) && ctx->now_ms-s_space_poll_ms>=15000) {
            s_space_poll_ms=ctx->now_ms;
            read_pico_sd_info_t previous=s_sd;
            // 29 批：15 秒这一拍也不再盲扫，只对「后台还在算」的卡催一次。
            space_request_if_pending(); (void)files_sd_read();
            if (previous.space_valid!=s_sd.space_valid || previous.filesystem_bytes!=s_sd.filesystem_bytes || previous.free_bytes!=s_sd.free_bytes)
                return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    if (files_sd_read() == ESP_ERR_NOT_FINISHED) return APP_REDRAW_NONE;
    s_scan_pending = false;
    // 29 批：进页那一拍同样只催不算。已算过的卡不再花 3 秒重扫整张 FAT。
    if (s_sd.mounted) { space_request_if_pending(); (void)files_sd_read(); }
    s_space_poll_ms=ctx->now_ms;
    for (int i = 0; i < 3; ++i) s_counts[i] = count_root(i, ctx);  // C①：on_tick 重扫同一插点
    if (s_folder >= 0) scan_folder(s_folder, ctx);
    else scan_folder(3, ctx);
    return APP_REDRAW_PAGE;
}

static void open_selected(app_ctx_t *ctx) {
    const char *ext = strrchr(s_selected.name, '.');
    if (!ext) { snprintf(s_message, sizeof(s_message), "没有可用的打开方式"); return; }
    if (!strcasecmp(ext, ".epub") || !strcasecmp(ext, ".txt")) {
        extern const app_desc_t app_book;
        if (app_book_request_open(s_selected.path)) ctx->request_app = &app_book;
    } else if (!strcasecmp(ext, ".jpg") || !strcasecmp(ext, ".jpeg") || !strcasecmp(ext, ".png")) {
        extern const app_desc_t app_image;
        if (app_image_request_open(s_selected.path)) ctx->request_app = &app_image;
    } else if (!strcasecmp(ext, ".ttf") || !strcasecmp(ext, ".otf")) {
        if (ttf_font_open(s_selected.path) == ESP_OK) {
            app_settings_set_system_font_path(s_selected.path);
            app_font_activate_system();
            snprintf(s_message, sizeof(s_message), "已设为系统字体");
        } else snprintf(s_message, sizeof(s_message), "字体无法加载");
    } else snprintf(s_message, sizeof(s_message), "没有可用的打开方式");
}

static void delete_selected(void) {
    char old_path[288]; copy_utf8(old_path, sizeof(old_path), s_selected.path);
    // 先量口径再删：删完就再也数不出来了。数不到就只置脏，由预检校准。
    file_tree_info_t tree = {0};
    const bool sized = file_tree_inspect(old_path, &tree) == ESP_OK;
    esp_err_t err = file_tree_delete(old_path, file_deleted, NULL);
    if (err != ESP_OK) {
        s_space_dirty = true; s_space_free = 0; s_space_total = 0;   // 可能已经删掉一部分
        s_delete_confirm = false;
        repair_deleted_directories();
        book_store_notify_changed();
        rescan_current();
        snprintf(s_message, sizeof(s_message), "删除未完成，请检查 TF 卡");
        return;
    }
    repair_deleted_directories();
    book_store_notify_changed();
    s_view = FILE_VIEW_LIST; s_delete_confirm = false;
    rescan_current();
    space_note_write(true, sized, tree.bytes);
    snprintf(s_message, sizeof(s_message), s_selected.is_dir ? "文件夹已删除" : "文件已删除");
}

static app_redraw_t save_rename(void) {
    if (ui_keyboard_pending()) {
        snprintf(s_editor_notice, sizeof(s_editor_notice), "请先选择候选字");
        return APP_REDRAW_PAGE;
    }
    char *start = s_editor;
    while (*start == ' ') ++start;
    if (start != s_editor) memmove(s_editor, start, strlen(start) + 1);
    size_t len = strlen(s_editor);
    while (len && (s_editor[len - 1] == ' ' || s_editor[len - 1] == '.')) s_editor[--len] = 0;
    if (!len || strchr(s_editor, '/') || strchr(s_editor, '\\') || strchr(s_editor, ':')) {
        snprintf(s_editor_notice, sizeof(s_editor_notice), "请输入有效文件名");
        return APP_REDRAW_PAGE;
    }
    char name[128], destination[288];
    if (snprintf(name, sizeof(name), "%s%s", s_editor, s_editor_ext) >= sizeof(name) ||
        !sibling_path(name, destination)) {
        snprintf(s_editor_notice, sizeof(s_editor_notice), "文件名过长");
        return APP_REDRAW_PAGE;
    }
    if (!strcmp(destination, s_selected.path)) { s_view = FILE_VIEW_ACTIONS; return APP_REDRAW_PAGE; }
    struct stat existing;
    if (stat(destination, &existing) == 0) {
        snprintf(s_editor_notice, sizeof(s_editor_notice), "同名文件已经存在");
        return APP_REDRAW_PAGE;
    }
    char old_path[288]; copy_utf8(old_path, sizeof(old_path), s_selected.path);
    if (!moved_settings_fit(old_path, destination)) {
        snprintf(s_editor_notice, sizeof(s_editor_notice), "设置路径过长");
        return APP_REDRAW_PAGE;
    }
    if (file_tree_move(old_path, destination) != ESP_OK) {
        snprintf(s_editor_notice, sizeof(s_editor_notice), "重命名失败，请检查 TF 卡");
        return APP_REDRAW_PAGE;
    }
    sync_moved_settings(old_path, destination);
    notify_moved_tree(old_path, destination, 0);
    book_store_notify_changed();
    copy_utf8(s_selected.path, sizeof(s_selected.path), destination);
    copy_utf8(s_selected.name, sizeof(s_selected.name), name);
    s_view = FILE_VIEW_ACTIONS;
    ui_keyboard_end();
    snprintf(s_message, sizeof(s_message), "重命名完成");
    return APP_REDRAW_PAGE;
}

static app_redraw_t action_gesture(app_ctx_t *ctx, const ui_gesture_event_t *ev) {
    if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
    if (ev->y0 < 430 || (ev->x0 >= 596 && ev->y0 < 510) || ev->y0 >= 918) {
        s_view = FILE_VIEW_LIST; s_delete_confirm = false; rescan_current(); return APP_REDRAW_PAGE;
    }
    if (s_delete_confirm) {
        if (ev->y0 >= 788 && ev->y0 < 864) {
            if (ev->x0 < 342) s_delete_confirm = false;
            else delete_selected();
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    if (ev->y0 >= 648 && ev->y0 < 870) {
        int action = (ev->y0 >= 770 ? 2 : 0) + (ev->x0 >= 352 ? 1 : 0);
        if (action == 0) editor_start();
        else if (action == 1) {
            char copied[128] = {0};
            esp_err_t err = copy_selected_item(copied);
            if (err == ESP_OK) snprintf(s_message, sizeof(s_message), "已复制：%.74s", copied);
            else snprintf(s_message, sizeof(s_message), err == ESP_ERR_NO_MEM ? "内存不足，复制失败" :
                          err == ESP_ERR_NOT_FINISHED ? "空间统计中，请稍后再试" : "复制失败，请检查空间");
        } else if (action == 2) start_move();
        else { s_delete_confirm = true; s_message[0] = 0; }
        return ctx->request_app ? APP_REDRAW_NONE : APP_REDRAW_PAGE;
    }
    return APP_REDRAW_NONE;
}

static EpdRect s_input_area;
static bool s_input_layout, s_input_settle;
static app_redraw_t rename_paint(app_ctx_t *ctx, bool field) {
    ui_keyboard_update_t update = ui_keyboard_update(ctx->fb, 560, (EpdRect){36, 242, 612, 82}, 29, false, s_editor_ext, field);
    s_input_area = update.area; s_input_layout = update.layout; s_input_settle = update.settle;
    return update.area.width ? APP_REDRAW_AREA : APP_REDRAW_NONE;
}
static bool files_present(app_ctx_t *ctx, app_redraw_t redraw) {
    if (redraw != APP_REDRAW_AREA || s_view != FILE_VIEW_RENAME) return false;
    if (s_input_settle) {
        guard_draw_result(ctx->hl, update_display_area_full_with(ctx->hl, &E0470_WAVEFORM, MODE_GL16, s_input_area));
        s_input_settle = false;
        return true;
    }
    guard_draw_result(ctx->hl, update_display_area_diff_with(ctx->hl,
        s_input_layout ? &E0470_WAVEFORM : &E0470_FOLLOW_WAVEFORM,
        s_input_layout ? MODE_GL16 : MODE_DU, s_input_area));
    return true;
}
static app_redraw_t rename_gesture(app_ctx_t *ctx, const ui_gesture_event_t *ev) {
    if (ev->type == UI_GESTURE_PRESS)
        return ui_keyboard_press(ev->x0, ev->y0, 560, ctx->now_ms) ? rename_paint(ctx, false) : APP_REDRAW_NONE;
    bool feedback = ev->type != UI_GESTURE_LONG_PRESS && ui_keyboard_release();
    if (ev->type == UI_GESTURE_SWIPE_L || ev->type == UI_GESTURE_SWIPE_R) {
        bool page = ui_keyboard_page(ev->type == UI_GESTURE_SWIPE_L ? 1 : -1);
        return (page || feedback) ? rename_paint(ctx, false) : APP_REDRAW_NONE;
    }
    if (ev->type != UI_GESTURE_TAP) return feedback ? rename_paint(ctx, false) : APP_REDRAW_NONE;
    int x = ev->x0, y = ev->y0;
    if (y < 160 && x < 160) { ui_keyboard_end(); s_view = FILE_VIEW_ACTIONS; return APP_REDRAW_PAGE; }
    if (y < 160 && x > 510) return save_rename();
    if (ui_text_input_tap(&s_editor_input, (EpdRect){36, 242, 612, 82}, 29,
                          false, s_editor_ext, x, y)) return rename_paint(ctx, true);
    ui_keyboard_result_t result = ui_keyboard_tap(x, y, 560, esp_timer_get_time() / 1000);
    if (result == UI_KEYBOARD_DONE) return save_rename();
    return result == UI_KEYBOARD_CHANGED ? rename_paint(ctx, false) : APP_REDRAW_NONE;
}

static app_redraw_t on_gesture(app_ctx_t *ctx, const ui_gesture_event_t *ev) {
    if (s_boot_confirm != APP_BOOT_NORMAL) {
        if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
        const int hit = app_boot_confirm_hit(ev->x0, ev->y0);
        if (hit == 0) { s_boot_confirm = APP_BOOT_NORMAL; return APP_REDRAW_PAGE; }
        if (hit == 1) {
            if (app_boot_mode_set(s_boot_confirm)) {
                vTaskDelay(pdMS_TO_TICKS(200));
                esp_restart();
            }
            s_boot_confirm = APP_BOOT_NORMAL;
            snprintf(s_message, sizeof(s_message), "启动标志写入失败，请重试");
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    if (s_view == FILE_VIEW_ACTIONS) return action_gesture(ctx, ev);
    if (s_view == FILE_VIEW_RENAME) return rename_gesture(ctx, ev);
    if (s_view == FILE_VIEW_MOVE) {
        if (ev->type == UI_GESTURE_SWIPE_L && (s_page + 1) * visible_rows() < s_count) {
            ++s_page; return APP_REDRAW_PAGE;
        }
        if (ev->type == UI_GESTURE_SWIPE_R && s_page > 0) { --s_page; return APP_REDRAW_PAGE; }
        if (ev->type != UI_GESTURE_TAP) return APP_REDRAW_NONE;
        if (ev->y0 < 185) {
            if (strcmp(s_dir, "/sdcard")) {
                char *slash = strrchr(s_dir, '/'); if (slash) *slash = 0;
                scan_folder(3, ctx);
            } else leave_move(false);
            return APP_REDRAW_PAGE;
        }
        if (ev->y0 >= 875 && ev->y0 < 951) {
            if (ev->x0 < 342) leave_move(false);
            else return move_selected();
            return APP_REDRAW_PAGE;
        }
        int row = (ev->y0 - 214) / 91;
        int index = s_page * visible_rows() + row;
        if (ev->y0 >= 214 && row >= 0 && row < visible_rows() && index < s_count) {
            copy_utf8(s_dir, sizeof(s_dir), s_files[index].path);
            scan_folder(3, ctx);
            return APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    if (ev->type == UI_GESTURE_SWIPE_L && s_folder >= 0 && (s_page + 1) * visible_rows() < s_count) { ++s_page; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R && s_folder >= 0 && s_page > 0) { --s_page; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_L && s_folder < 0 && (s_page + 1) * root_rows() < s_count) { ++s_page; return APP_REDRAW_PAGE; }
    if (ev->type == UI_GESTURE_SWIPE_R && s_folder < 0 && s_page > 0) { --s_page; return APP_REDRAW_PAGE; }
    if (ev->type != UI_GESTURE_TAP && ev->type != UI_GESTURE_LONG_PRESS) return APP_REDRAW_NONE;
    bool long_press = ev->type == UI_GESTURE_LONG_PRESS;
    if (long_press && ev->y0 < (s_folder >= 0 ? 214 : 520)) return APP_REDRAW_NONE;
    int tab = ui_nav_hit(ev->x0, ev->y0);
    if (!long_press && tab >= 0) { ui_nav_request(ctx, tab); return APP_REDRAW_NONE; }
    if (s_folder >= 0) {
        if (!long_press && ev->y0 < 185) {
            if (s_folder == 3 && strcmp(s_dir, "/sdcard")) {
                char *slash = strrchr(s_dir, '/'); if (slash) *slash = 0;
                scan_folder(3, ctx);
            } else s_folder = -1;
            return APP_REDRAW_PAGE;
        }
        if (!long_press && s_folder == 3 && ev->y0 >= 875 && ev->y0 < 951) {
            struct stat selected;
            if (!strcmp(s_dir, "/sdcard") || stat(s_dir, &selected) || !S_ISDIR(selected.st_mode))
                snprintf(s_message, sizeof(s_message), "请先进入 TF 卡内的文件夹");
            else if (ev->x0 < 342) {
                if (app_settings_set_books_dir(s_dir)) {
                    book_store_notify_changed();
                    snprintf(s_message, sizeof(s_message), "已设为书籍目录");
                } else snprintf(s_message, sizeof(s_message), "目录路径过长，无法设置");
            } else {
                if (app_settings_set_fonts_dir(s_dir)) {
                    ttf_font_scan();
                    snprintf(s_message, sizeof(s_message), "已设为字体目录");
                } else snprintf(s_message, sizeof(s_message), "目录路径过长，无法设置");
            }
            s_counts[0] = count_root(0, ctx); s_counts[2] = count_root(2, ctx);
            return APP_REDRAW_PAGE;
        }
        int row = (int)(ev->y0 - 214) / 91;
        int index = s_page * visible_rows() + row;
        if (ev->y0 >= 214 && row >= 0 && row < visible_rows() && index < s_count) {
            if (long_press) {
                s_selected = s_files[index]; s_view = FILE_VIEW_ACTIONS;
                s_delete_confirm = false; s_message[0] = 0;
                return APP_REDRAW_PAGE;
            }
            if (s_folder == 3 && s_files[index].is_dir) {
                if (strlen(s_files[index].path) >= sizeof(s_dir)) {
                    snprintf(s_message, sizeof(s_message), "目录路径过长"); return APP_REDRAW_PAGE;
                }
                snprintf(s_dir, sizeof(s_dir), "%s", s_files[index].path);
                scan_folder(3, ctx);
                return APP_REDRAW_PAGE;
            }
            s_selected = s_files[index];
            open_selected(ctx);
            return ctx->request_app ? APP_REDRAW_NONE : APP_REDRAW_PAGE;
        }
        return APP_REDRAW_NONE;
    }
    // 存储卡卡片：只有"卡在但读不了"时响应，点第一次问、点第二次格。
    // The storage card answers only when the card is present but unreadable: the first tap asks,
    // the second one formats.
    if (!long_press && sd_needs_format() && ui_rect_hit(storage_card_rect(), ev->x0, ev->y0)) {
        if (!s_sd_format_confirm) {
            s_sd_format_confirm = true;
            s_sd_notice[0] = 0;
        } else {
            s_sd_format_confirm = false;
            snprintf(s_sd_notice, sizeof(s_sd_notice), "正在格式化…");
            esp_err_t err = (book_cover_jobs_quiesce(2000) && ui_avatar_quiesce(2000)) ? read_pico_sd_format() : ESP_ERR_NOT_FINISHED;
            // 29 批：格式化重写整张卷，旧的写后修正一律作废，以新真值为准。
            s_space_dirty = false; s_space_free = 0; s_space_total = 0;
            read_pico_sd_get_info(&s_sd);
            if (err == ESP_OK) {
                s_sd_notice[0] = 0;
                s_scan_pending = true;
            } else {
                snprintf(s_sd_notice, sizeof(s_sd_notice), "格式化失败：%s", esp_err_to_name(err));
            }
        }
        return APP_REDRAW_PAGE;
    }
    // 点别处就撤销确认，免得提示一直停在"再点一次"。
    // A tap elsewhere cancels the confirmation, so the prompt does not stay armed.
    bool format_cancelled = !long_press && s_sd_format_confirm;
    if (format_cancelled) {
        s_sd_format_confirm = false;
        s_sd_notice[0] = 0;
    }
    // gen24.3 问题 3：命中 loop 恢复 3 卡；第 4 分支 app_transfer_request_push()
    // （文件管理「手机推送」入口）随按钮一并移除——该函数保留作 API 并被
    // transfer_ui 宿主测试直调（见 app_transfer.c 注释）。
    // gen24.3 problem 3: the hit loop returns to 3 cards; the 4th branch
    // app_transfer_request_push() (the file manager's "phone push" entry) is
    // removed together with the button - the function is kept as an API and is
    // called directly by the transfer_ui host tests (see app_transfer.c).
    for (int i = 0; !long_press && i < 3; ++i) if (ui_rect_hit(home_transfer_rect(i), ev->x0, ev->y0)) {
        s_boot_confirm = i == 0 ? APP_BOOT_WIFI : i == 1 ? APP_BOOT_HOTSPOT : APP_BOOT_USB;
        return APP_REDRAW_PAGE;
    }
    if (ev->y0 >= 520 && ev->y0 < 975) {
        int row = (ev->y0 - 520) / 91;
        int index = s_page * root_rows() + row;
        if (row >= 0 && row < root_rows() && index < s_count) {
            if (long_press) {
                s_selected = s_files[index]; s_view = FILE_VIEW_ACTIONS;
                s_delete_confirm = false; s_message[0] = 0;
                return APP_REDRAW_PAGE;
            }
            if (s_files[index].is_dir) {
                s_folder = 3;
                copy_utf8(s_dir, sizeof(s_dir), s_files[index].path);
                scan_folder(3, ctx);
                return APP_REDRAW_PAGE;
            }
            s_selected = s_files[index];
            open_selected(ctx);
            return ctx->request_app ? APP_REDRAW_NONE : APP_REDRAW_PAGE;
        }
    }
    return format_cancelled ? APP_REDRAW_PAGE : APP_REDRAW_NONE;
}

static app_redraw_t on_key(app_ctx_t *ctx, int key) {
    if (s_boot_confirm != APP_BOOT_NORMAL) { s_boot_confirm = APP_BOOT_NORMAL; return APP_REDRAW_PAGE; }
    if (s_view == FILE_VIEW_MOVE) { leave_move(false); return APP_REDRAW_PAGE; }
    if (key == 1) { ui_nav_request(ctx, 0); return APP_REDRAW_NONE; }
    if (s_view == FILE_VIEW_RENAME) { ui_keyboard_end(); s_view = FILE_VIEW_ACTIONS; return APP_REDRAW_PAGE; }
    if (s_view == FILE_VIEW_ACTIONS) {
        s_view = FILE_VIEW_LIST; s_delete_confirm = false; rescan_current(); return APP_REDRAW_PAGE;
    }
    if (s_folder >= 0) {
        if (s_folder == 3 && strcmp(s_dir, "/sdcard")) {
            char *slash = strrchr(s_dir, '/'); if (slash) *slash = 0;
            scan_folder(3, ctx);
        } else s_folder = -1;
        return APP_REDRAW_PAGE;
    }
    ui_nav_request(ctx, 0);
    return APP_REDRAW_NONE;
}
static bool no_menu_handle(app_ctx_t *ctx) { (void)ctx; return false; }
static bool main_page_visible(app_ctx_t *ctx) {
    (void)ctx;
    return s_view == FILE_VIEW_LIST && s_folder < 0 && !strcmp(s_dir, "/sdcard") && !s_delete_confirm;
}
static void files_exit(app_ctx_t *ctx) { (void)ctx; ui_keyboard_end(); }

const app_desc_t app_files = {
    .title = "文件管理 Files", .detail = "TF 卡文件与传输", .enter_full = false,
    .owns_keys = true, .menu_handle_enabled = no_menu_handle,
    .main_page_visible = main_page_visible,
    .on_enter = on_enter, .on_media_lost = on_media_lost, .on_media_ready = on_media_ready,
    .on_exit = files_exit, .render = render, .on_tick = on_tick,
    .on_gesture = on_gesture, .on_key = on_key, .present = files_present,
};
