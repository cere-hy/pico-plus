/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * SDMMC 探测、挂载、格式化。
 *
 * SDMMC probe, mount, and format.
 */

#include "read_pico_sd.h"

#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_board.h"
#include "pico_bootbb.h"
#include "sdmmc_cmd.h"
#include "ff.h"
#include "diskio_sdmmc.h"

#define SD_MOUNT_POINT "/sdcard"
#define SD_PIN_CLK GPIO_NUM_38
#define SD_PIN_CMD GPIO_NUM_42
#define SD_PIN_D0 GPIO_NUM_44

static const char* TAG = "sd_card";
static sdmmc_card_t* card;
static int probe_state;
static bool filesystem_unreadable;
static portMUX_TYPE state_lock = portMUX_INITIALIZER_UNLOCKED;
static bool media_invalidated;
static read_pico_sd_info_t cached_info;

// 失效只影响快照，消费者释放句柄前不得卸载卡。/ Invalidation changes snapshots only; consumers must close handles before unmount.
static void observe_media_locked(bool present) {
    bool inserted = present && !cached_info.present;
    if (!present && (cached_info.mounted || probe_state == 1)) media_invalidated = true;
    // 首次开机无卡时没有文件句柄；后插卡可重新探测。
    // A card inserted after an empty boot has no stale handles and can be probed.
    if (inserted && probe_state == 2 && !media_invalidated && !cached_info.mounted) {
        probe_state = 0;
        cached_info.error = ESP_ERR_INVALID_STATE;
    }
    cached_info.present = present;
    if (!present || media_invalidated) {
        memset(&cached_info, 0, sizeof(cached_info));
        cached_info.present = present;
        cached_info.error = present ? ESP_ERR_INVALID_STATE : ESP_ERR_NOT_FOUND;
    }
}

static void publish_info(const read_pico_sd_info_t* info) {
    bool present = false;
    esp_err_t detect_err = read_pico_sd_detect(&present);
    portENTER_CRITICAL(&state_lock);
    cached_info = *info;
    // 已经确认的拔卡失效不会被后续通信错误或探测成功覆盖。
    // A confirmed removal latch survives later detection faults and probe success.
    if (detect_err == ESP_OK || media_invalidated)
        observe_media_locked(detect_err == ESP_OK ? present : cached_info.present);
    probe_state = 2;
    portEXIT_CRITICAL(&state_lock);
}

static esp_err_t fill_space(read_pico_sd_info_t *info) {
    uint64_t total = 0, available = 0;
    esp_err_t err = esp_vfs_fat_info(SD_MOUNT_POINT, &total, &available);
    // 出错或损坏的计数不等于「卡已满」，也不能发生无符号减法下溢。
    // Failed/corrupt counters never mean a full card, and must not underflow subtraction.
    if (err == ESP_OK && (!total || available > total || total > info->capacity_bytes)) err = ESP_FAIL;
    info->space_valid = err == ESP_OK;
    info->space_error = err;
    info->filesystem_bytes = err == ESP_OK ? total : 0;
    info->free_bytes = err == ESP_OK ? available : 0;
    return err;
}

// FAT32 的 FSInfo 可能仍是电脑上旧的计数。每次挂载仅一次作废它，首轮统计只读扫描 FAT。
// Invalidate possibly stale FAT32 FSInfo once per mount; the first read-only FAT scan then counts allocations.
static void invalidate_mount_space(void) {
    BYTE drive = ff_diskio_get_pdrv_card(card);
    if (drive == 0xff) return;
    char path[12]; snprintf(path,sizeof(path),"%u:",(unsigned)drive);
    FF_DIR root;
    if (f_opendir(&root,path) != FR_OK) return;
    FATFS *fs = root.obj.fs;
    (void)f_closedir(&root);
    if (!fs) return;
#if FF_FS_REENTRANT
    if (!ff_mutex_take(fs->ldrv)) return;
#endif
    fs->free_clst = UINT32_MAX;
#if FF_FS_REENTRANT
    ff_mutex_give(fs->ldrv);
#endif
}

static void fill_info(read_pico_sd_info_t* info, esp_err_t mount_err, bool with_space) {
    memset(info, 0, sizeof(*info));
    bool present = false;
    esp_err_t detect_err = read_pico_sd_detect(&present);
    // 成功挂载是有卡的证据；检测通信失败不覆盖挂载结果。
    // A successful mount proves presence; failed detection must not override it.
    info->present = detect_err == ESP_OK ? present : mount_err != ESP_ERR_NOT_FOUND;
    info->error = mount_err;
    // 挂载错误本身不证明文件系统问题；仅只读识别到 exFAT 或空白卡才提示。
    // Mount errors alone are inconclusive; only read-only confirmation of exFAT/blank media enables the hint.
    info->needs_format = info->present && filesystem_unreadable;
    if (mount_err != ESP_OK || card == NULL) return;

    info->mounted = true;
    info->needs_format = false;
    strlcpy(info->name, card->cid.name, sizeof(info->name));
    info->capacity_bytes = (uint64_t)card->csd.capacity * card->csd.sector_size;
    // 空间统计失败不覆盖「挂载成功」，仍允许正常读取文件。
    // Allocation-query failure must not turn a mounted filesystem into a mount failure.
    //
    // 26.9.20 S9(b)：**关键路径上不再算空间**。`invalidate_mount_space()` 把 FSInfo 作废
    // 之后，`f_getfree()` 必须逐簇扫完整张 FAT 表——32 GB 卡约 8 MB FAT，1-bit SD 上
    // 约 3.5 s，而这段时间插回早已完成，用户看到的是「卡回来了但界面卡住」。
    // `with_space = false` 时不扫，`space_valid = false` + `space_error = NOT_FINISHED`
    // 明确表示「还没算」，由 probe_task 在**发布之后**补算并回填。
    // 26.9.20 S9(b): no space accounting on the critical path. After
    // invalidate_mount_space() the FSInfo is void, so f_getfree() must scan the whole FAT
    // (about 8 MB on a 32 GB card, ~3.5 s on 1-bit SD) - by which time the reinsert has
    // long finished and the user just sees a frozen screen. With with_space = false the
    // scan is skipped and space_error = NOT_FINISHED says "not counted yet".
    if (!with_space) {
        info->space_valid = false;
        info->space_error = ESP_ERR_NOT_FINISHED;
        return;
    }
    (void)fill_space(info);
}

static void ensure_media_dirs(void) {
    if (mkdir("/sdcard/assets", 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir assets: %d", errno);
    }
    if (mkdir("/sdcard/assets/fonts", 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir assets/fonts: %d", errno);
    }
    if (mkdir("/sdcard/fonts", 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir fonts: %d", errno);
    }
    if (mkdir("/sdcard/books", 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir books: %d", errno);
    }
    if (mkdir("/sdcard/pictures", 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir pictures: %d", errno);
    }
    if (mkdir("/sdcard/dict", 0777) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir dict: %d", errno);
    }
}

// 只识别明确不支持的文件系统，不写卡，也不根据通用 ESP_FAIL 猜测。
// Identify known unsupported media without writing or interpreting generic ESP_FAIL as a filesystem error.
static bool unsupported_boot_sector(const uint8_t *sector) {
    if (!memcmp(sector + 3, "EXFAT   ", 8)) return true;
    for (unsigned i = 0; i < 512; ++i) if (sector[i]) return false;
    return true;
}
static bool probe_unsupported_filesystem(sdmmc_host_t host, const sdmmc_slot_config_t *slot) {
    sdmmc_card_t *probe = calloc(1, sizeof(*probe));
    uint8_t *sector = heap_caps_malloc(512, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    bool owned = false, unsupported = false;
    if (!probe || !sector) goto done;
    host.max_freq_khz = 10000;
    if (host.init() != ESP_OK) goto done; // 不接管其他已初始化会话。/ Never take over another initialized session.
    owned = true;
    if (sdmmc_host_init_slot(host.slot, slot) != ESP_OK || sdmmc_card_init(&host, probe) != ESP_OK ||
        probe->csd.sector_size != 512 || sdmmc_read_sectors(probe, sector, 0, 1) != ESP_OK) goto done;
    unsupported = unsupported_boot_sector(sector);
    if (!unsupported && sector[510] == 0x55 && sector[511] == 0xaa) {
        uint32_t starts[4] = {0};
        for (unsigned i = 0; i < 4; ++i) {
            const uint8_t *entry = sector + 446 + 16 * i;
            if (!entry[4]) continue;
            starts[i] = (uint32_t)entry[8] | (uint32_t)entry[9] << 8 | (uint32_t)entry[10] << 16 | (uint32_t)entry[11] << 24;
        }
        for (unsigned i = 0; i < 4 && !unsupported; ++i) {
            if (!starts[i] || starts[i] >= probe->csd.capacity) continue;
            if (sdmmc_read_sectors(probe, sector, starts[i], 1) != ESP_OK) goto done;
            // 分区必须明确标识 exFAT；普通 FAT 或未知损坏不建议格式化。
            // A partition must explicitly identify exFAT; do not suggest formatting FAT or unknown corruption.
            unsupported = !memcmp(sector + 3, "EXFAT   ", 8);
        }
    }
done:
    if (owned) host.deinit();
    free(probe); heap_caps_free(sector);
    return unsupported;
}

// 26.9.20 S12/D4：阶段时刻改成**相对**本次探测起点的毫秒数。
// 26.9.18/26.9.19 存的是绝对毫秒的低 16 位，142.6 s 处回绕成 11,557——真实值是
// 142,629 ms，读日志的人会把 11,557 当成「11.5 秒」，整条时间线错一个小时。
// 审计 26.9.20 的方法论第 2 条：任何存绝对时间戳的变量都必须在**源头**扣掉起点。
// 26.9.20 S12/D4: stage instants are milliseconds SINCE THIS PROBE STARTED. 26.9.18/19
// stored the low 16 bits of the absolute count, which wrapped at 142.6 s into 11,557 and
// read like "11.5 s". Subtract the origin at the source, never store an absolute stamp.
static int64_t s_probe_t0;   // 本次探测起点（µs）/ origin of this probe

// 26.9.20 S9(b)：发布「已挂载」之后，等多久才去扫 FAT 算剩余空间（ms）。
// 不是「藏起来」，是**让先来的先走**：用户看到有卡之后的第一件事是列目录/画封面，
// 那几下只读几个扇区；扫盘一跑就是 8 MB，抢在它前面会让界面干等 3.5 s。
// 26.9.20 S9(b): how long to wait before the FAT scan, in ms. Not hiding the work - the
// first thing the UI does after "mounted" is list a directory and paint a cover (a few
// sectors); the scan moves 8 MB and would otherwise make that wait 3.5 s.
#define SD_SPACE_DELAY_MS 1200

static uint16_t sd_stage_ms(void) {
    const int64_t dt = esp_timer_get_time() - s_probe_t0;
    return (uint16_t)((dt > 0 ? dt : 0) / 1000);
}
#define SD_STAGE_MS() sd_stage_ms()

// `a` 的位域（26.9.20 S12/D5）：低 3 位阶段号，0x08 = 进入点（还没有结果），
// 0x80 = 成功。26.9.19 只有 stage 3 带结果位，于是 stage 1/2 永远印 FAIL——而两次
// 挂载全都成功了。打印端不再用「有没有 0x80」判断「成功还是失败」，而是先看是不是
// 进入点：**没有结果不是失败**，这是同族错误的第三次，必须从语义上断根。
// `a` bits (26.9.20 S12/D5): low 3 = stage, 0x08 = entry point (no result yet), 0x80 = ok.
#define SD_STAGE_ENTER(stage) ((uint8_t)((stage) | 0x08u))

static esp_err_t mount_card(bool format_if_failed) {
    // 阶段 1 = 进入挂载。与前面 `poll_media` 的 sd-state note 相隔的就是「判定→建任务」。
    // Stage 1 = entering the mount. What separates it from poll_media's sd-state note is
    // the judgement and the task creation.
    pico_bootbb_note(PICO_BOOTBB_NOTE_SD_STAGE, SD_STAGE_ENTER(1), SD_STAGE_MS());
    filesystem_unreadable = false;
    // 26.9.17 T3：`card` 非空意味着上一张卡没有被卸载。以前这里直接返回 ESP_OK，
    // 于是「拔卡后忘了 unmount」会被 `fill_info()` 当成挂载成功——UI 宣布有卡，
    // 实际每次读都是 0x107。这是比「不认卡」更难查的假成功，必须让它以错误码暴露。
    // 合法调用方要么在 card == NULL 时进来（probe_task / format），要么根本不该来。
    // 26.9.17 T3: a non-NULL `card` means the previous card was never unmounted.
    // Returning ESP_OK here let `fill_info()` report a successful mount for a card
    // that had already left - the UI says "card ready" while every read fails with
    // 0x107. That false success is harder to debug than a plain failure, so expose
    // it as an error instead. Every legitimate caller arrives with card == NULL.
    if (card != NULL) {
        ESP_LOGE(TAG, "stale card, close before mount");
        return ESP_ERR_INVALID_STATE;
    }

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    // 1-bit 只能靠提时钟换带宽。20MHz 默认对随机小读太慢，40MHz 多数卡能稳住。
    // / 1-bit only buys bandwidth by raising the clock. 20 MHz is too slow for
    // random small reads; 40 MHz holds on most cards.
    host.max_freq_khz = SDMMC_FREQ_HIGHSPEED;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = SD_PIN_CLK;
    slot.cmd = SD_PIN_CMD;
    slot.d0 = SD_PIN_D0;
    slot.d1 = GPIO_NUM_NC;
    slot.d2 = GPIO_NUM_NC;
    slot.d3 = GPIO_NUM_NC;
    slot.cd = GPIO_NUM_NC;
    slot.wp = GPIO_NUM_NC;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    const esp_vfs_fat_sdmmc_mount_config_t mount_config = {
        .format_if_mount_failed = format_if_failed,
        .max_files = 8,
        .allocation_unit_size = 16 * 1024,
    };

    // 冷启动先等待并重试高速，再降速；CMD6 忙也可能返回 INVALID_STATE，不得直接放弃。
    // Settle/retry high speed before lowering clocks; CMD6 busy may return INVALID_STATE and must retry.
    const int clocks[] = {SDMMC_FREQ_HIGHSPEED, SDMMC_FREQ_HIGHSPEED, 20000, 10000};
    esp_err_t err = ESP_FAIL;
    for (size_t attempt = 0; attempt < sizeof(clocks) / sizeof(clocks[0]); ++attempt) {
        bool present = false;
        esp_err_t detect_err = read_pico_sd_detect(&present);
        if (detect_err == ESP_OK && !present) return ESP_ERR_NOT_FOUND;
        if (detect_err != ESP_OK) ESP_LOGW(TAG, "SD detect unavailable: %s; try card I/O", esp_err_to_name(detect_err));
        host.max_freq_khz = clocks[attempt];
        card = NULL;
        // 阶段 2 = 真正进 `esp_vfs_fat_sdmmc_mount`（host init + slot + card init + f_mount
        // 全在它内部），阶段 3 = 它返回。26.9.17 现场这段是 3.535 s，而驱动自己的
        // `input line delay` 只出现一次，说明四档降速一次都没走——4 s 全在一次成功的
        // 挂载内部。2→3 的差值就是它的真身。
        // Stage 2 = entering esp_vfs_fat_sdmmc_mount (host init + slot + card init + f_mount
        // all live inside it), stage 3 = its return. In the 26.9.17 field log this span was
        // 3.535 s with `input line delay` appearing once, i.e. no clock fallback at all.
        pico_bootbb_note(PICO_BOOTBB_NOTE_SD_STAGE, SD_STAGE_ENTER(2), SD_STAGE_MS());
        err = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot, &mount_config, &card);
        // `a` 的低 3 位是阶段号，0x80 表示成功；没有 0x08（进入位）= 这个点**带结果**。
        // Low 3 bits are the stage, 0x80 means ok; no 0x08 means this point carries a result.
        pico_bootbb_note(PICO_BOOTBB_NOTE_SD_STAGE,
                         (uint8_t)(3u | (err == ESP_OK ? 0x80u : 0u)), SD_STAGE_MS());
        if (err == ESP_OK) break;
        if (err == ESP_ERR_NO_MEM || err == ESP_ERR_INVALID_ARG) break;
        ESP_LOGW(TAG, "SD probe %u at %d kHz failed: %s", (unsigned)attempt + 1,
                 clocks[attempt], esp_err_to_name(err));
        card = NULL;
        // VFS mount 在失败时只清理自己建立的 host；不额外 deinit 别的存储会话。
        // Failed VFS mount cleans up its own host; never forcibly deinit another storage session.
        if (attempt + 1 < sizeof(clocks) / sizeof(clocks[0])) vTaskDelay(pdMS_TO_TICKS(250));
    }
    if (err != ESP_OK) {
        card = NULL;
        ESP_LOGW(TAG, "Mount failed: %s", esp_err_to_name(err));
        if (!format_if_failed && err == ESP_FAIL) filesystem_unreadable = probe_unsupported_filesystem(host, &slot);
    } else {
        invalidate_mount_space();
        ensure_media_dirs();
    }
    return err;
}

static esp_err_t close_card(void) {
    if (card != NULL) {
        esp_err_t err = esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, card);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "unmount %s", esp_err_to_name(err));
            return err;
        }
        card = NULL;
    }
    return ESP_OK;
}

// 26.9.20 S9(b)：挂载后补算空间。必须**在 publish 之后**调用，且要被卡的身份检查
// 守住——扫盘那 3.5 s 里用户完全可能把卡拔了或又插了一张。
// 26.9.20 S9(b): the deferred free-space scan. It runs AFTER publish and is guarded by the
// card's identity, because the user can pull or swap the card during those 3.5 s.
static void probe_fill_space_deferred(sdmmc_card_t *owner, read_pico_sd_info_t *info) {
    // 先让「已挂载」这一帧和用户的第一屏（目录、封面）先走：它们只读几个扇区。
    // Let the "mounted" frame and the user's first listing go first - they touch a few
    // sectors, not eight megabytes.
    vTaskDelay(pdMS_TO_TICKS(SD_SPACE_DELAY_MS));
    if (card != owner) return;
    // 降到最低优先级：这 3.5 s 是纯后台工作，任何时候都该让位给界面。
    // Drop to the lowest priority: this is background work and must yield to the UI.
    vTaskPrioritySet(NULL, 1);
    const int64_t t0 = esp_timer_get_time();
    const esp_err_t err = fill_space(info);
    // 三个数各自先落成局部量：宿主测试的日志桩把变参整个丢掉，直接写进 ESP_LOGI
    // 会让 `-Werror=unused-variable` 把这里判成死代码。
    // Bind the numbers to locals first: the host log stub drops varargs entirely, so
    // writing them straight into ESP_LOGI trips -Werror=unused-variable.
    const uint32_t scan_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    const uint32_t probe_ms = (uint32_t)((esp_timer_get_time() - s_probe_t0) / 1000);
    const unsigned long long free_mb = (unsigned long long)(info->free_bytes / (1024 * 1024));
    pico_bootbb_note(PICO_BOOTBB_NOTE_SD_SPACE, err == ESP_OK ? 1u : 0u, SD_STAGE_MS());
    ESP_LOGI(TAG, "space scan: %s in %u ms, free=%llu MB (probe total %u ms)",
             esp_err_to_name(err), (unsigned)scan_ms, free_mb, (unsigned)probe_ms);
    (void)scan_ms;
    (void)probe_ms;
    (void)free_mb;
    if (card == owner && err == ESP_OK) publish_info(info);
}

static void probe_task(void* arg) {
    (void)arg;
    read_pico_sd_info_t info = { 0 };
    esp_err_t detect_err = read_pico_sd_detect(&info.present);
    if (detect_err == ESP_OK && !info.present) {
        info.error = ESP_ERR_NOT_FOUND;
        publish_info(&info);
        ESP_LOGI(TAG, "SD_CD absent, skip mount");
        vTaskDelete(NULL);
        return;
    }

    esp_err_t err = mount_card(false);
    // 26.9.20 S9(b)：`with_space = false` —— 先发布「挂载成功」，空间随后补。
    // 26.9.20 S9(b): publish the mount first, account for the space afterwards.
    fill_info(&info, err, false);
    if (err == ESP_OK) {
        sdmmc_card_t *owner = card;
        ESP_LOGI(
            TAG,
            "Mounted %s, capacity=%llu MB (space pending) at %u ms",
            info.name,
            (unsigned long long)(info.capacity_bytes / (1024 * 1024)),
            (unsigned)SD_STAGE_MS()
        );
        publish_info(&info);
        probe_fill_space_deferred(owner, &info);
    } else {
        publish_info(&info);
    }
    vTaskDelete(NULL);
}

esp_err_t read_pico_sd_start_probe(void) {
    bool present = true;
    esp_err_t detect_err = read_pico_sd_detect(&present);
    portENTER_CRITICAL(&state_lock);
    if (detect_err == ESP_OK) observe_media_locked(present);
    esp_err_t err = ESP_OK;
    if (probe_state == 1) err = ESP_ERR_NOT_FINISHED;
    else if (media_invalidated) err = cached_info.error;
    else if (probe_state == 2) err = cached_info.mounted ? ESP_OK :
        cached_info.error != ESP_OK ? cached_info.error : ESP_FAIL;
    else if (!present) {
        probe_state = 2;
        err = ESP_ERR_NOT_FOUND;
    } else {
        memset(&cached_info, 0, sizeof(cached_info));
        cached_info.present = true;
        cached_info.error = ESP_ERR_NOT_FINISHED;
        probe_state = 1;
    }
    bool start = err == ESP_OK && probe_state == 1;
    portEXIT_CRITICAL(&state_lock);
    if (!start) return err;
    // 26.9.20 S12/D4：时间原点在**发起探测的那一刻**取，之后所有 sd-stage 的 `at=`
    // 都是「距此刻多少毫秒」。这样 `at=343` 就是 343 ms，不再是回绕后的 11,557。
    // Take the origin the instant a probe is launched; every sd-stage `at=` is then
    // milliseconds since here, never a wrapped absolute stamp.
    s_probe_t0 = esp_timer_get_time();
    BaseType_t created = xTaskCreate(
        probe_task, "sd_probe", 4096, NULL, 5, NULL
    );
    if (created != pdPASS) {
        portENTER_CRITICAL(&state_lock);
        probe_state = 0;
        cached_info.error = ESP_ERR_NO_MEM;
        portEXIT_CRITICAL(&state_lock);
        return ESP_ERR_NO_MEM;
    }
    return ESP_ERR_NOT_FINISHED;
}

esp_err_t read_pico_sd_get_info(read_pico_sd_info_t* info) {
    if (info == NULL) return ESP_ERR_INVALID_ARG;
    bool present = false;
    esp_err_t detect_err = read_pico_sd_detect(&present);
    portENTER_CRITICAL(&state_lock);
    if (detect_err == ESP_OK) observe_media_locked(present);
    *info = cached_info;
    esp_err_t err = probe_state == 0 && detect_err != ESP_OK ? detect_err :
        !info->present || media_invalidated ? info->error :
        probe_state == 0 ? ESP_ERR_INVALID_STATE :
        probe_state == 1 ? ESP_ERR_NOT_FINISHED : info->error;
    portEXIT_CRITICAL(&state_lock);
    return err;
}

// 驱动操作期间占用忙状态，不在临界区执行 I/O。/ Reserve busy state across driver I/O outside the critical section.
static bool begin_operation(void) {
    portENTER_CRITICAL(&state_lock);
    bool ready = probe_state != 1;
    if (ready) probe_state = 1;
    portEXIT_CRITICAL(&state_lock);
    return ready;
}

esp_err_t read_pico_sd_refresh_space(void) {
    read_pico_sd_info_t info;
    esp_err_t err = read_pico_sd_get_info(&info);
    if (err != ESP_OK || !info.mounted) return err != ESP_OK ? err : ESP_ERR_INVALID_STATE;
    // 26.9.20 S9(b)：本次挂载的空间还是「待统计」（后台正在排队/正在扫）时，**不要**
    // 在调用者（界面任务）里再扫一遍——那等于把刚从挂载路径上摘下来的 3.5 s 搬到
    // 界面线程里。等后台回填即可，`publish_info()` 会让界面自己重画。
    // 26.9.20 S9(b): while this mount's space is still pending, do NOT rescan on the
    // caller's thread - that just moves the 3.5 s from the mount path into the UI task.
    if (info.space_error == ESP_ERR_NOT_FINISHED) return ESP_ERR_NOT_FINISHED;
    if (!begin_operation()) return ESP_ERR_NOT_FINISHED;
    err = fill_space(&info);
    publish_info(&info);
    return err;
}

esp_err_t read_pico_sd_remount(void) {
    if (!begin_operation()) return ESP_ERR_NOT_FINISHED;
    esp_err_t err = close_card();
    if (err != ESP_OK) {
        read_pico_sd_info_t info = { .present = true, .error = err };
        (void)read_pico_sd_detect(&info.present);
        publish_info(&info);
        return err;
    }
    portENTER_CRITICAL(&state_lock);
    memset(&cached_info, 0, sizeof(cached_info));
    media_invalidated = false;
    probe_state = 0;
    portEXIT_CRITICAL(&state_lock);
    return read_pico_sd_start_probe();
}

esp_err_t read_pico_sd_sync(void) {
    if (!begin_operation()) return ESP_ERR_NOT_FINISHED;
    esp_err_t err = close_card();
    if (err != ESP_OK) {
        read_pico_sd_info_t info = { .present = true, .mounted = true, .error = err };
        (void)read_pico_sd_detect(&info.present);
        publish_info(&info);
        return err;
    }
    read_pico_sd_info_t info = { .error = ESP_ERR_INVALID_STATE };
    publish_info(&info);
    return ESP_OK;
}

esp_err_t read_pico_sd_format(void) {
    read_pico_sd_info_t current;
    (void)read_pico_sd_get_info(&current);
    portENTER_CRITICAL(&state_lock);
    bool invalid = media_invalidated;
    bool busy = probe_state == 1;
    if (!invalid && !busy) probe_state = 1;
    portEXIT_CRITICAL(&state_lock);
    if (invalid) return current.present ? ESP_ERR_INVALID_STATE : ESP_ERR_NOT_FOUND;
    if (busy) return ESP_ERR_NOT_FINISHED;
    bool present = false;
    if (read_pico_sd_detect(&present) == ESP_OK && !present) {
        read_pico_sd_info_t info = { .error = ESP_ERR_NOT_FOUND };
        publish_info(&info);
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t err = ESP_OK;
    if (card == NULL) {
        err = mount_card(true);
    } else {
        err = esp_vfs_fat_sdcard_format(SD_MOUNT_POINT, card);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "format %s", esp_err_to_name(err));
        }
    }

    read_pico_sd_info_t info = { 0 };
    // 格式化是用户明确发起的动作，等它算完空间是对的（而且刚格式化完 FSInfo 是新的，
    // `f_getfree` 走的是缓存值，不是全表扫描）。
    // Formatting is an explicit user action: blocking for the counts is correct (and right
    // after a format the FSInfo is fresh, so f_getfree reads the cached value).
    fill_info(&info, err, true);
    if (err == ESP_OK) {
        ensure_media_dirs();
        fill_info(&info, ESP_OK, true);
        ESP_LOGI(TAG, "formatted %s", info.name);
    }
    publish_info(&info);
    return err;
}
