/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 用户修订：硬件前建立持久化启动保护；深睡恢复入口先消费再开书，中断图书进入可操作恢复页。
 * User revision: persist startup protection before hardware; consume deep-sleep checkpoints before opening books, and show an operable recovery page after interrupted opening.
 * 只做开机装配：拉起板级硬件、读设置、定 VCOM、放开机图、开字体；
 * 未标定则先拦住进设定页。然后把控制权交给 app_loop。
 *
 * Boot wiring only: board init, settings, PMU RTC restore, VCOM, splash, fonts. If VCOM
 * is unset, the factory page blocks first. Then control goes to app_loop.
 */

#include <stdint.h>
#include <string.h>
#include <sys/time.h>

#include "app_loop.h"
#include "app_mode.h"
#include "app_transfer_boot.h"
#include "nvs_flash.h"
#include "esp_app_desc.h" // 26.9.6：启动自证版本串（esp_app_get_description()->version）
#include "app_content_open.h"
#include "boot_state.h"
#include "book_store.h"
#include "esp_system.h"
#include "read_pico_sd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <sys/stat.h>
#include "app_registry.h"
#include "display.h"
#include "dict/vocab_log.h"
#include "tts_page.h"
#include "epd_highlevel.h"
#include "epdiy.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "ota_update.h"
#include "pmu_selftest.h"
#include "soc/rtc_cntl_reg.h"
#include "read_pico_board.h"
#include "read_pico_crashlog.h"
#include "pico_bootbb.h" // 26.9.15 B1：开机黑匣子（必须最先启动）
#include "read_pico_init.h"
#include "read_pico_pmu.h"
#include "read_pico_pmu_protocol.h"
#include "read_pico_transfer.h"
#include "push_sink.h"
#include "ai_ridealong.h"
#include "dict/dict_lookup.h"
#include "settings.h"
#include "sleep.h"
#include "time_service.h"
#include "ttf_font.h"
#include "usb_storage.h"
#include "app_font_context.h"
#include "ui_kit.h"
#include "vcom_setup.h"

static const char* TAG = "read_pico";
extern const app_desc_t app_boot_recovery;

// 软复位保留有效的 S3 RTC；断电才用 PMU 的实时秒和毫秒恢复。
// Retain a valid S3 RTC across soft reset; restore fresh PMU seconds and milliseconds after power loss.
static void restore_time_from_pmu(void) {
    struct timeval current;
    if (gettimeofday(&current, NULL) == 0 && current.tv_sec >= 1704067200 &&
        current.tv_sec <= 4102444799U) return;
    if (read_pico_pmu_cmd(PMU_CMD_TIME_GET, NULL, 0) != ESP_OK) return;
    const pmu_snapshot_t *pmu = read_pico_pmu_get();
    if (!pmu || !pmu->time_ok || !pmu->time_synced || pmu->unix_millis >= 1000 ||
        pmu->unix_sec < 1704067200 || pmu->unix_sec > 4102444799U) return;
    // gen22：PMU 的本地秒是内部 RC 走出来的（无外部晶振，深睡期间 ESP 掉电全靠它），
    // 直接采信会一天快几分钟；按学习到的 ppm 补偿后再喂给系统时钟。
    // gen22: the PMU's local seconds come from an internal RC (no crystal; the ESP rail
    // is dropped in sleep) and gain minutes a day. Compensate by the learned ppm before
    // handing the value to the system clock.
    uint32_t restored = pmu->unix_sec;
    app_time_service_compensate(&restored);
    struct timeval tv = {.tv_sec = (time_t)restored, .tv_usec = pmu->unix_millis * 1000};
    if (settimeofday(&tv, NULL) == 0) ESP_LOGI(TAG, "system clock restored from PMU");
}

extern const uint8_t lock_4bpp_bin_start[] asm("_binary_lock_4bpp_bin_start");
extern const uint8_t lock_4bpp_bin_end[] asm("_binary_lock_4bpp_bin_end");
extern const uint8_t loading_4bpp_bin_start[] asm("_binary_loading_4bpp_bin_start");
extern const uint8_t loading_4bpp_bin_end[] asm("_binary_loading_4bpp_bin_end");

// 已标定则开机读一次喂给 epdiy。未标定先用板级默认出开机图，随后拦住进标定页。
// Load VCOM once when set. Otherwise keep the board default for the splash,
// then gate into the setup page.
static bool resolve_vcom_at_boot(void) {
    int mv = 0;
    for (int i = 0; i < 3; i++) {
        if (read_pico_pmu_vcom_get(&mv) == ESP_OK) {
            epd_set_vcom((uint16_t)mv);
            ESP_LOGI(TAG, "panel VCOM loaded from PMU");
            return true;
        }
    }
    ESP_LOGW(TAG, "panel VCOM unset, keeping board default until setup");
    return false;
}

// 开机图和锁屏图是预先转好的 4bpp 全屏位图，尺寸对不上说明资源和面板不匹配。
// Splash and lock images are pre-baked 4bpp full-frames. A size mismatch
// means the assets do not match the panel.
static bool images_match_panel(void) {
    size_t lock_size = (size_t)(lock_4bpp_bin_end - lock_4bpp_bin_start);
    size_t loading_size = (size_t)(loading_4bpp_bin_end - loading_4bpp_bin_start);
    size_t expected = (size_t)epd_width() * epd_height() / 2;
    if (lock_size == expected && loading_size == expected) return true;
    ESP_LOGE(
        TAG, "Image size mismatch: lock %u loading %u expected %u",
        (unsigned)lock_size, (unsigned)loading_size, (unsigned)expected
    );
    return false;
}

void app_main(void) {
    // 共享 TF 卡期间复位后，先把内部 PHY 交回串口，再清理已用完的 BOOT 请求。
    // Reclaim Serial/JTAG after a reset during card sharing, then clear the served BOOT request.
    usb_storage_phy_init();
    REG_CLR_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);

    // 26.9.16 R1：黑匣子**必须**排在 PHY 交还之后，而且必须挂在开关后面。
    //
    // 26.9.15 把它放在 app_main 的第一条语句，真机结果是 **TF 卡完全不挂载**：
    // books 7→0、dict opendir errno=2（ENOENT，/sdcard 不存在）、池 A 的 alloc_blocks
    // 从 14 掉到 11——挂载成功会留下三个块，一个都没建，说明 SD 根本没进初始化流程。
    // 用户插拔一次卡书库就回来了，因为 observe_media_locked() 的 inserted 分支会把
    // probe_state 重置、把探测唤醒。
    //
    // 当时写在这里的理由是「早于 fw:，是目前能拿到的最早时刻」。这个理由不值一条卡命：
    // PHY 交还只动寄存器、没有任何堆分配，挪后几十毫秒丢掉的只是时间轴起点，
    // 不是任何一个采样点。
    //
    // 26.9.16 R1: the blackbox MUST sit after the PHY hand-back and MUST be behind the
    // switch. 26.9.15 called it as the first statement of app_main and the field unit
    // stopped mounting the TF card entirely: books 7 -> 0, opendir errno=2 (ENOENT, no
    // /sdcard), and pool A's alloc_blocks fell 14 -> 11 - a successful mount leaves three
    // blocks behind, none existed, so SD never entered the init path. Re-seating the card
    // brought the shelf back, because observe_media_locked()'s `inserted` branch resets
    // probe_state and wakes the probe. The old rationale ("earlier than `fw:`, the
    // earliest instant reachable") is not worth a dead card slot: the PHY hand-back only
    // touches registers and allocates nothing, so moving it later costs the time origin,
    // not a single sample.
#if CONFIG_PICO_BOOTBB
    pico_bootbb_start();
#endif

    // 26.9.6 · 固件自证版本串（审计裁定③：**每版必修**，与 APK 的 0x09 装锚对齐）。
    // 由来：PROJECT_VER 此前只存在于 CMakeLists.txt，固件运行期没有任何一处打印它，
    // 于是 round-3 复验无法区分「26.9.5 在跑但修复无效」与「26.9.4-r2 还在跑」——
    // 两者在日志上行为完全一致，严谨结论只能停在「未改善、不可归因」。从此每一轮
    // 复验的第一条判据都是这行串，先证明基线、再谈行为。
    // 26.9.6 - the firmware states its own version (adjudication 3: mandatory for every
    // release, mirroring the APK's 0x09 install anchor). PROJECT_VER used to exist only
    // in CMakeLists.txt with nothing printing it at runtime, so the round-3
    // re-verification could not tell "26.9.5 is running but the repair does not work"
    // from "26.9.4-r2 is still running" - both look identical in the log, and the honest
    // verdict could only be "no improvement, not attributable". From now on the first
    // acceptance item of every round is this line: prove the baseline before reading
    // any behaviour.
    ESP_LOGI(TAG, "fw: %s", esp_app_get_description()->version);

    // 64 A2：读 boot 标志前先初始化 NVS（app_settings_init 在其后，不能等它）。
    // 分区异常时不擦除用户数据，照常回落 normal。
    // 64 A2: NVS must be live before reading the boot flag; app_settings_init runs later.
    // Never erase user data on partition errors - fall back to normal boot.
    (void)nvs_flash_init();

    // 64 A2：boot 标志分流。阅读系统写 NVS 标志后重启进入单功能传输场；计数逃生阀
    // 在 app_boot_mode_begin 内处理（>=2 只清标志回 normal）。
    // 64 A2: boot-flag branch. The reading system sets an NVS flag and restarts into a
    // single-purpose transfer scene; the crash escape valve is handled inside.
    const app_boot_mode_t boot_mode = app_boot_mode_begin();

    // 62c A：在协议栈启动之前预占 DMA 扇区缓冲并永久持有。USB 传输场跳过预占
    // （64A2：USB 场没有阅读系统读卡，且 MSC 需要内部 DMA）；WiFi/热点场保留。
    // 62c A: reserve the DMA sector buffer before the radio starts. USB scene skips it
    // (64A2); WiFi/hotspot scenes keep the 62c semantics.
    if (boot_mode != APP_BOOT_USB) read_pico_sd_reserve_dma();

    if (boot_mode != APP_BOOT_NORMAL) {
        // 64 A2：传输分支白名单——只起面板/电源/输入/存储/传输栈/bootbb。
        // 黑名单（阅读业务、封面队列、大字库惰性加载、开机续读、NimBLE host、controller、
        // 自动扫卡）一律不走：app_loop 不运行、app_boot_mode_begin 之前未起任何协议栈。
        // 64 A2: transfer branch whitelist only. Reading business, cover jobs, lazy big
        // fonts, resume, NimBLE host/controller and the auto scan never run here.
        read_pico_sd_set_transfer_mode(true);
        app_settings_init();
        read_pico_transfer_set_rf_blocked(false);
        read_pico_handle_t thw;
        if (read_pico_init(&thw) != ESP_OK) return;
        rp_boot_mark("hw");
        if (thw.pmu_ready) restore_time_from_pmu();
        const bool tvcom_ok = resolve_vcom_at_boot();
        rp_boot_mark("vcom");
        pmu_selftest_bind(thw.sensor);
        app_sleep_bind(thw.touch, thw.sensor);
        if (!images_match_panel()) return;
        EpdiyHighlevelState thl = thw.hl;
        uint8_t* tfb = thw.framebuffer;
        epd_poweron();
        read_pico_i2c_census_take();
        epd_clear();
        epd_hl_set_all_white(&thl);
        ui_draw_full_image(tfb, loading_4bpp_bin_start);
        update_display_from_white(&thl);
        rp_boot_mark("splash");
        if (!thw.touch_ready) {
            ESP_LOGE(TAG, "No touch controller, UI cannot run");
            return;
        }
        if (thw.pmu_ready && !tvcom_ok) vcom_setup_run(&thl, tfb, thw.touch);
        pico_ota_confirm_running();
        // 64 A5：三段式内存行延伸到传输各场入口。
        ESP_LOGI(TAG, "mem[transfer-%s]: internal free=%u largest=%u dma largest=%u",
                 app_boot_mode_name(boot_mode),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
        app_transfer_boot_run(&thl, tfb, thw.touch, boot_mode);
        return;
    }

    const esp_reset_reason_t reset = esp_reset_reason();
    ESP_LOGI(TAG, "startup reset=%d stack=%u", (int)reset, (unsigned)uxTaskGetStackHighWaterMark(NULL));
    app_settings_init();
    // gen26.5 M2 Step8：生词本 AI 自动落库的 NVS 开关（rp_vocab/autosave，缺省开）。
    // 紧随 settings_init：NVS 已就绪，且开机读一次即缓存。
    // gen26.5 M2 Step8: the vocabulary book's AI auto-logging NVS switch
    // (rp_vocab/autosave, on by default). Right after settings_init: NVS is up
    // and one boot-time read is all it takes.
    vocab_log_autosave_init();
    // gen26.5 M2 Step10：TTS 听书的 NVS 开关（rp_tts/enabled，**缺省关**——听书是
    // 手机开口发声，不可默认代用户决定）。紧随 autosave：同一时机、同一模式。
    // gen26.5 M2 Step10: the TTS read-aloud NVS switch (rp_tts/enabled, **off by
    // default** - read-aloud makes the phone speak and must not decide for the
    // user). Right after autosave: same timing, same pattern.
    tts_switch_init();
    pico_boot_init(reset == ESP_RST_PANIC || reset == ESP_RST_INT_WDT ||
                   reset == ESP_RST_TASK_WDT || reset == ESP_RST_WDT);

    read_pico_handle_t hw;
    if (read_pico_init(&hw) != ESP_OK) return;
    rp_boot_mark("hw");
    if (hw.pmu_ready) restore_time_from_pmu();
    // 飞行模式开机即生效：只挡住 WiFi 会话的启动，NVS 里已存的凭据原封不动。
    // Flight mode takes effect at boot: it only refuses to start Wi-Fi sessions and leaves the
    // saved credentials in NVS untouched.
    read_pico_transfer_set_rf_blocked(app_settings_flight_mode());
    const bool vcom_ok = resolve_vcom_at_boot();
    rp_boot_mark("vcom");
    pmu_selftest_bind(hw.sensor);
    app_sleep_bind(hw.touch, hw.sensor);

    if (!images_match_panel()) return;

    EpdiyHighlevelState hl = hw.hl;
    uint8_t* framebuffer = hw.framebuffer;

    epd_poweron();
    read_pico_i2c_census_take();
    epd_clear();
    epd_hl_set_all_white(&hl);
    ui_draw_full_image(framebuffer, loading_4bpp_bin_start);
    update_display_from_white(&hl);
    rp_boot_mark("splash");

    app_font_activate_system();
    rp_boot_mark("font");

    if (!hw.touch_ready) {
        ESP_LOGE(TAG, "No touch controller, UI cannot run");
        return;
    }

    if (hw.pmu_ready && !vcom_ok) {
        vcom_setup_run(&hl, framebuffer, hw.touch);
    }

    // 硬件、显示、触摸与必要的出厂设置均成功后确认新槽。
    // Confirm a new slot only after hardware, display, touch, and required setup succeed.
    pico_ota_confirm_running();

    app_lock_boot_gate(&hl, hw.touch, hw.sensor);
    rp_boot_mark("lock");
    const app_desc_t *first = app_home_page();
    pico_resume_t resume;
    if (pico_boot_take_resume(&resume)) {
        if (!resume.reader) first = app_at(resume.tab);
        else {
            // 挂载等待有界；恢复入口已消费，无卡或资源失败不会反复自动开书。
            // Bound mount waiting after consuming the checkpoint; absent media or failed resources cannot auto-open in a loop.
            if (!strncmp(resume.path, "/sdcard/", 8)) {
                read_pico_sd_info_t info;
                for (unsigned wait = 0; wait < 150 && read_pico_sd_get_info(&info) == ESP_ERR_NOT_FINISHED; ++wait)
                    vTaskDelay(pdMS_TO_TICKS(20));
            }
            if (!strncmp(resume.path, "/flash/books/", 13) && !book_store_flash_ready()) {
                book_store_root_t roots[BOOK_STORE_ROOT_MAX]; int count;
                (void)book_store_roots(roots, &count);
            }
            struct stat st;
            if (!stat(resume.path, &st) && S_ISREG(st.st_mode) &&
                app_book_request_resume(resume.path, resume.fullscreen)) first = app_at(1);
        }
    }
    char interrupted[PICO_BOOT_PATH_MAX];
    if (pico_boot_interrupted_book(interrupted, sizeof(interrupted))) first = &app_boot_recovery;
    rp_boot_mark("resume");
    // 推流接收端：建互斥锁、从 NVS 装回半成品会话簿记（.part 对账在武装时做）。
    // 词典探针让单词卡在 BEGIN 前置闸门就能拒绝（ERR(9)），不用等推完。
    // The push sink: build the mutex and reload any partial session from NVS
    // (the .part reconciliation happens on arm). The dictionary probe lets word
    // cards be refused at the BEGIN pre-check (ERR(9)) instead of after a push.
    //
    // gen17 根因修复：探针**必须是 dict_warm，不能是 dict_ready**。
    // `dict_ready()` 的语义是「词典句柄当前是否已经打开」（s_dict.file != NULL），
    // **不是「卡上有没有词典文件」**。词典是惰加载的——只有查词/预热才会真正
    // fopen。长按查词之所以正常，是因为 dict_popup 里写着
    // `if (!dict_ready()) ready = dict_open();`，会自己打开；而推送的 BEGIN 前置
    // 闸门只**读**这个状态、从不尝试打开，于是开机后一次词都没查过时，单词卡
    // 必然误报 ERR(9)「无词典」——卡上明明有 /sdcard/dict/dict.bin。
    // `dict_warm()` 才是正确语义：已打开则直接true，未打开则尝试 dict_open()，
    // 且失败**不武装退避**（其注释即为「卡片可能还没就绪」的场景而写）。
    // gen17 root-cause fix: the probe **must be dict_warm, not dict_ready**.
    // `dict_ready()` means "is the dictionary handle currently open"
    // (s_dict.file != NULL), **not** "does a dictionary exist on the card". The
    // dictionary is loaded lazily - only a lookup or a warm-up actually opens it.
    // Long-press lookup works because dict_popup does
    // `if (!dict_ready()) ready = dict_open();`, i.e. it opens the file itself;
    // the push BEGIN pre-check only **reads** that state and never tries to open,
    // so a word card always misfired ERR(9) "no dictionary" right after boot -
    // even though /sdcard/dict/dict.bin sat on the card the whole time.
    // `dict_warm()` is the correct semantics: true if already open, otherwise try
    // dict_open(), and a failure does **not** arm the back-off (its comment is
    // written exactly for the "card may not be ready yet" case).
    push_sink_init();
    push_sink_set_dict_probe(dict_warm);
    // 32批：注入物理屏尺寸/灰阶，供 0x18 CAPS 扩展区上报，APK 据此按原生分辨率渲染壁纸。
    push_sink_set_display_extent((uint16_t)epd_width(), (uint16_t)epd_height(), 16);
    // gen26 AI 查词：挂 PSRAM 搭车缓冲 + 开户。缓冲按 cap 最坏情形（每词最长）算
    // 尺寸，cap=64 词对一次阅读会话足够；开关 NVS 缺省关，main 显式开一次即持久化
    // （设置位 UI 落地后由 UI 接管该值的写入口，届时改「仅无值时开」语义）。
    // gen26 AI lookup: attach the PSRAM ride-along buffer and switch the feature
    // on. The buffer is sized for the worst case (every word at max length); 64
    // words is plenty for one reading session. The switch defaults off in NVS and
    // one explicit enable here persists it (once the settings UI lands it takes
    // over writes and this becomes an "enable only when unset" semantic).
    {
        const uint16_t ai_cap = 64;
        const size_t ai_len = ai_raloc_buf_size(ai_cap);
        uint8_t* ai_buf = heap_caps_malloc(ai_len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (ai_buf) {
            push_sink_attach_ai_buffer(ai_buf, ai_len, ai_cap);
            ESP_LOGI(TAG, "ai ride-along buffer: %u B cap=%u", (unsigned)ai_len, (unsigned)ai_cap);
        } else {
            ESP_LOGW(TAG, "ai ride-along buffer alloc failed (%u B) - offline queue disabled", (unsigned)ai_len);
        }
        push_sink_set_ai_enabled(true);
    }
    app_loop_run(&(app_loop_config_t){
        .hl = &hl,
        .fb = framebuffer,
        .acc = hw.sensor,
        .tp = hw.touch,
        .sensor_ready = hw.sensor_ready,
        // 用户修订：深睡一次性恢复上次阅读或主页面；异常启动安全回首页。
        // User revision: resume the last reader/main tab once after deep sleep; abnormal starts safely enter Home.
        .first_app = first,
    });
}
