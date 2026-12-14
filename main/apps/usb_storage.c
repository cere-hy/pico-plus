/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 * 中文：卸载本机 FAT 后用 TinyUSB MSC 向电脑共享 TF 卡，退出时重新挂载。
 * English: Unmount local FAT before sharing SD by TinyUSB MSC, then remount on exit.
 * 冻结：固件和电脑绝不同时挂载 TF 卡；主机弹出时也不自动挂载到第二路径；不自动格式化。
 * Frozen: Firmware and host never mount SD together, including host eject; never auto-format.
 */
#include "ui_avatar.h"
#include "book_cover_jobs.h"
#include "book_lock_collage.h"
#include "push_sink.h"
#include "usb_storage.h"
#include <stdlib.h>
#include "driver/sdmmc_host.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/usb_phy.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_sd.h"
#include "sdmmc_cmd.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"
#include "ttf_font.h"

static const char *TAG = "usb_storage";

// 64 C1：MSC 存储对象大小硬约束。esp_tinyusb 的 msc_storage_obj_t 内含
// data_buffer[CONFIG_TINYUSB_MSC_BUFSIZE] + 48 B 元数据（xtensa 实测），且在
// msc_storage_new() 里用 heap_caps_aligned_calloc(..., MALLOC_CAP_DMA) 一次性申请，
// 而 62c 基线下的系统 DMA 最大空洞只有 8,192 B（稳态 48 B）。8192 配置下对象
// 8,240 B 比空洞大 48 B，必报 ESP_ERR_NO_MEM（63c 上机 31516.jpg）。
// 落到 4096 后对象 4,144 B，留约 4 KB 余量；配置被改回去时编译期直接拒绝。
// 64 C1: hard constraint on the MSC storage object. It embeds
// data_buffer[CONFIG_TINYUSB_MSC_BUFSIZE] + 48 B metadata (xtensa-measured) and is
// allocated in one MALLOC_CAP_DMA call; the system DMA hole is 8,192 B, so the 8192
// build needed 8,240 B and failed by 48 B. At 4096 the object is 4,144 B. Refuse
// any build that drifts back at compile time.
#if CONFIG_TINYUSB_MSC_BUFSIZE != 4096
#error "CONFIG_TINYUSB_MSC_BUFSIZE must be 4096: MSC storage object must fit the 8192 B DMA hole"
#endif
#define MSC_OBJ_META 48
#define MSC_OBJ_SIZE (CONFIG_TINYUSB_MSC_BUFSIZE + MSC_OBJ_META)
#define MSC_OBJ_NEED (MSC_OBJ_SIZE)
static sdmmc_card_t *s_card;
static tinyusb_msc_storage_handle_t s_storage;
static usb_phy_handle_t s_serial_phy;
static bool s_host_ready, s_usb_ready, s_msc_ready;
static bool s_active;
static bool s_cleanup_pending;

// MSC 用完内部 PHY 后，把它交还给串口/JTAG，电脑才能再次自动刷写。
// Return the shared internal PHY to Serial/JTAG after MSC so flashing can reconnect.
static void restore_serial_phy(void) {
    if (s_serial_phy) return;
    const usb_phy_config_t config = {
        .controller = USB_PHY_CTRL_SERIAL_JTAG,
        .target = USB_PHY_TARGET_INT,
    };
    esp_err_t err = usb_new_phy(&config, &s_serial_phy);
    if (err != ESP_OK) ESP_LOGE(TAG, "USB Serial/JTAG restore failed: %s", esp_err_to_name(err));
}

static void release_serial_phy(void) {
    if (!s_serial_phy) return;
    esp_err_t err = usb_del_phy(s_serial_phy);
    if (err != ESP_OK) ESP_LOGW(TAG, "USB Serial/JTAG release failed: %s", esp_err_to_name(err));
    s_serial_phy = NULL;
}

bool usb_storage_active(void) { return s_active; }
bool usb_storage_connected(void) { return s_active && !s_cleanup_pending && tud_mounted(); }

/* ---- 63c B：USB 启动链不再黑盒 / the USB bring-up stops being a black box ----
 * 31496.jpg 只给了 UI 上一句 `ESP_ERR_NO_MEM`，没有一步、没有一个字节数，等于把
 * 「哪一步、申请多大、当时还剩多少」全留给猜。这里补三件事：
 *   1) 三段式内存行：内部 RAM 的 free / largest，以及 DMA largest（sdmmc 与 TinyUSB
 *      真正争的就是这一段）；
 *   2) 每个初始化步骤一行，成功也留痕——失败的前一行就是现场；
 *   3) 失败步必须带 ret 码与可知的申请量，绝不报「通用错误」。
 * 31496.jpg gave only a bare `ESP_ERR_NO_MEM` on screen - no step, no byte count.
 * Three additions: a three-segment memory line (internal free / largest, DMA largest -
 * the region sdmmc and TinyUSB actually fight over), one line per init step (successes
 * too, so the line before a failure is the scene), and failures that always carry the
 * ret code plus the requested size when it is known. */
static void usb_mem(const char* where) {
    ESP_LOGI(TAG, "mem[%s]: internal free=%u largest=%u dma largest=%u", where,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
}

static esp_err_t usb_step(const char* name, esp_err_t err, unsigned need_bytes) {
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "usb init: step=%s ok", name);
    } else if (need_bytes != 0) {
        ESP_LOGE(TAG, "usb init: failed step=%s ret=0x%x need=%u", name, err, need_bytes);
    } else {
        ESP_LOGE(TAG, "usb init: failed step=%s ret=0x%x need=?", name, err);
    }
    return err;
}

void usb_storage_phy_init(void) {
    restore_serial_phy();
}

static void release_card(void) {
    if (s_card) { free(s_card); s_card = NULL; }
    if (s_host_ready) { sdmmc_host_deinit(); s_host_ready = false; }
}

static void restore_local(void) {
    release_card();
    // 63c A：先取回 DMA 预占，再重挂载。顺序是红线——restore 必须在 mount_card 之前，
    // 否则重挂载拿到的 host.dma_aligned_buffer 还是 NULL，读块又回到 62b 的饿死窗口。
    // 63c A: take the reservation back BEFORE remounting. Order is a red line: otherwise
    // the remount hands sdmmc a NULL dma_aligned_buffer and reads fall back into 62b's
    // starvation window.
    read_pico_sd_restore_dma();
    esp_err_t err = read_pico_sd_remount();
    if (err != ESP_OK && err != ESP_ERR_NOT_FINISHED) ESP_LOGW(TAG, "SD remount: %s", esp_err_to_name(err));
    // 63c C：卡回到本机，封面任务恢复派发（挂起只停派发，不动已排队的请求）。
    // 63c C: the card is ours again, so cover dispatch resumes (the hold only stops
    // dispatch, it never drops queued requests).
    book_cover_jobs_usb_hold(false);
}

esp_err_t usb_storage_start(void) {
    // 63c B：入口先落三段式内存。这一行是「开机直接点 USB」那条现场的第一个坐标。
    // 63c B: three-segment memory at entry - the first coordinate of the cold-boot case.
    usb_mem("usb-entry");
    // 64 C1：对象申请量落档；need 是上限估计，若组件将来导出结构体以 sizeof 为准。
    ESP_LOGI(TAG, "msc obj sizeof=%u need=%u", (unsigned)MSC_OBJ_SIZE, (unsigned)MSC_OBJ_NEED);
    book_lock_collage_invalidate();
    // gen18：USB 存储要卸载本机 FAT 独享 TF 卡——武装中的推流让位并留痕。
    // 不停 BLE 的话，手机推来的 BEGIN 会在 part_open_append 撞上「卡没了」，
    // 回一个指错方向的 ERR(5)（覆盖表第 7 行；用户裁决：武装让位 + 提示）。
    // gen18: USB storage unmounts the local FAT to take the card alone - an
    // open push arm yields with a trace. Without stopping it, a pushed BEGIN
    // hits "card gone" in part_open_append and gets a misleading ERR(5)
    // (coverage-table row 7; the ruling: the arm yields, with a prompt).
    push_sink_cancel_why("USB 传书已接管，接收暂停");
    if (!(book_cover_jobs_quiesce(2000) && ui_avatar_quiesce(2000))) return ESP_ERR_NOT_FINISHED;
    if (s_cleanup_pending) return ESP_ERR_INVALID_STATE;
    if (s_active) return ESP_OK;
    read_pico_sd_info_t info = {0};
    if (read_pico_sd_get_info(&info) != ESP_OK || !info.mounted) return ESP_ERR_INVALID_STATE;
    // 字体文件在 SD 上，先关闭句柄再卸载。/ Close the SD-backed font before unmounting.
    if (!ttf_font_is_builtin()) ttf_font_open_builtin();
    // 63c C：从这一刻起封面任务不再派发新读卡——USB 独占期间它本来也读不到；
    // 心跳不受影响（没有 worker 在跑，不存在 recover() 误判停摆）。
    // 63c C: from here on no new cover reads are dispatched - they could not read anyway
    // while USB owns the card. Heartbeat is unaffected (no worker runs at all).
    book_cover_jobs_usb_hold(true);
    esp_err_t err = read_pico_sd_sync();
    if (err != ESP_OK) {
        // 卸载失败：卡还在本机，没让渡、没接管。这里只把挂起闸门放回去就原路返回，
        // 不能走 stop——那时 s_active 为假，stop 会直接早退，封面会永久被按住。
        // Unmount failed: the card is still local, nothing was yielded or taken over.
        // Just release the hold and return; stop would early-return with s_active false
        // and leave covers held forever.
        book_cover_jobs_usb_hold(false);
        return err;
    }
    // 63c A：卷已卸载，把 62c 的 DMA 预占让给 TinyUSB/MSC。31496.jpg 的
    // `ESP_ERR_NO_MEM` 就出在这一步之后——预占不还，USB 的 host/storage 就分不到内部 DMA。
    // 63c A: the volume is unmounted, so yield the 62c DMA reservation to TinyUSB/MSC.
    // The ESP_ERR_NO_MEM in 31496.jpg happens right after this point: without the yield,
    // USB's host/storage cannot get internal DMA.
    read_pico_sd_release_dma();
    usb_mem("after-yield");
    // 卡已卸载、预占已让出：从现在起 USB 拥有这张卡，任何后续失败都必须走 stop 收尾，
    // 否则用户会停在「卡不在本机、也不在 USB」的中间态。
    // Card unmounted, reservation yielded: USB owns the card now; every later failure must
    // go through stop, or the user is stranded with the card owned by neither side.
    s_active = true;
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    // USB transfer uses the conservative 20 MHz SD clock.  The 1-bit bus is
    // already slower than the USB endpoint and 40 MHz can stall on long writes.
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = GPIO_NUM_38; slot.cmd = GPIO_NUM_42; slot.d0 = GPIO_NUM_44;
    slot.d1 = slot.d2 = slot.d3 = GPIO_NUM_NC;
    slot.cd = slot.wp = GPIO_NUM_NC;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    err = usb_step("sdmmc_host_init", sdmmc_host_init(), 0);
    if (err != ESP_OK) goto fail;
    s_host_ready = true;
    err = usb_step("sdmmc_host_init_slot", sdmmc_host_init_slot(host.slot, &slot), 0);
    if (err != ESP_OK) goto fail;
    s_card = calloc(1, sizeof(*s_card));
    if (!s_card) { err = usb_step("card_alloc", ESP_ERR_NO_MEM, (unsigned)sizeof(*s_card)); goto fail; }
    err = usb_step("sdmmc_card_init", sdmmc_card_init(&host, s_card), 0);
    if (err != ESP_OK) goto fail;
    usb_mem("after-card");
    // 电脑弹出磁盘时不可让 MSC 驱动自动挂载 /data；本机只通过 read_pico_sd 恢复 /sdcard。
    // Never auto-mount /data on host eject; only read_pico_sd may restore /sdcard.
    tinyusb_msc_driver_config_t msc = {.user_flags.auto_mount_off = 1};
    err = usb_step("msc_driver", tinyusb_msc_install_driver(&msc), 0);
    if (err != ESP_OK) goto fail;
    s_msc_ready = true;
    tinyusb_msc_storage_config_t storage = {
        .medium.card = s_card,
        .mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB,
        .fat_fs = { .do_not_format = true, .config.max_files = 4 },
    };
    err = usb_step("msc_storage", tinyusb_msc_new_storage_sdmmc(&storage, &s_storage), 0);
    if (err != ESP_OK) goto fail;
    tinyusb_config_t usb = TINYUSB_DEFAULT_CONFIG();
    release_serial_phy();
    err = usb_step("tusb_install", tinyusb_driver_install(&usb), 0);
    if (err != ESP_OK) goto fail;
    s_usb_ready = true;
    usb_mem("usb-ready");
    ESP_LOGI(TAG, "TF card exposed as USB MSC");
    return ESP_OK;
fail:
    // 63c B：失败点已经在 usb_step 里落到「步骤 + ret + need」，这里补现场内存。
    // 63c B: the failing step already logged step/ret/need in usb_step; add the memory scene.
    usb_mem("fail");
    ESP_LOGE(TAG, "USB start failed: %s", esp_err_to_name(err));
    // 启动失败也走同一个收尾路径，失败的存储句柄必须保留供重试。
    // Failed starts use the same teardown; retain any storage handle that still needs cleanup.
    (void)usb_storage_stop();
    return err;
}

esp_err_t usb_storage_stop(void) {
    if (!s_active && !s_storage && !s_usb_ready && !s_msc_ready && !s_host_ready) {
        restore_serial_phy();
        return ESP_OK;
    }
    s_cleanup_pending = true;
    // 先断开电脑并等待同步写回调结束，再释放 USB 存储对象。
    // Disconnect and let the synchronous write callback finish before freeing USB storage.
    if (s_usb_ready) {
        tud_disconnect();
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    esp_err_t err = ESP_OK;
    for (int attempt = 0; s_storage && attempt < 20; ++attempt) {
        err = tinyusb_msc_delete_storage(s_storage);
        if (err == ESP_OK) { s_storage = NULL; break; }
        if (err != ESP_ERR_INVALID_STATE) goto cleanup;
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (s_storage) goto cleanup;
    if (s_usb_ready) {
        err = tinyusb_driver_uninstall();
        if (err != ESP_OK) goto cleanup;
        s_usb_ready = false;
    }
    if (s_msc_ready) {
        err = tinyusb_msc_uninstall_driver();
        if (err != ESP_OK) goto cleanup;
        s_msc_ready = false;
    }

cleanup:
    // 所有退出路径都尝试归还串口；只有 USB/MSC 完全退出后才释放卡和恢复本机挂载。
    // Reclaim the console on every exit; free the card and remount only after USB/MSC fully stop.
    restore_serial_phy();
    if (s_storage || s_usb_ready || s_msc_ready) {
        // 暂停主循环的卡访问与自动休眠，保留句柄供“结束 USB 读卡”再次收尾。
        // Keep card access and idle sleep paused until End USB retries the retained handles.
        s_active = true;
        return err == ESP_OK ? ESP_ERR_INVALID_STATE : err;
    }
    s_active = false;
    s_cleanup_pending = false;
    restore_local();
    return ESP_OK;
}
