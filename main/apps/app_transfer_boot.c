/*
 * SPDX-License-Identifier: Apache-2.0
 * 64：单功能传输模式页面（boot 标志分流后的三场 + 重启返回阅读）。
 * 固定 builtin.ttf；不含阅读业务/书架/BT 栈；动态串缺字用 ? 占位并留日志。
 */
#include "app_transfer_boot.h"

#include <stdio.h>
#include <string.h>

#include "app_font_context.h"
#include "display.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ota_online.h"
#include "read_pico_sd.h"
#include "ttf_font.h"
#include "ui_kit.h"
#include "usb_storage.h"

static const char *TAG = "transfer_mode";

static EpdRect exit_rect(void) { return (EpdRect){36, 1016, 612, 88}; }
static EpdRect ota_rect(void) { return (EpdRect){36, 760, 612, 84}; }

// 动态串（SSID/URL/版本）逐个码点查 builtin 覆盖；缺字以 ? 占位并打一行日志。
// Dynamic strings (SSID/URL/version) are checked codepoint by codepoint against the
// built-in face; missing glyphs become ? and log one line.
static const char *sanitize_label(const char *src, char *out, size_t cap) {
    if (!src) src = "";
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)src;
    static uint32_t last_missing;
    while (*p && o + 2 < cap) {
        uint32_t cp = *p;
        int n = 1;
        if (cp < 0x80) {
            cp = *p;
        } else if ((*p & 0xE0) == 0xC0 && p[1]) {
            cp = (uint32_t)((*p & 0x1F) << 6) | (p[1] & 0x3F); n = 2;
        } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = (uint32_t)((*p & 0x0F) << 12) | ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F); n = 3;
        } else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            cp = (uint32_t)((*p & 0x07) << 18) | ((uint32_t)(p[1] & 0x3F) << 12) |
                 ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F); n = 4;
        } else {
            cp = '?'; n = 1;
        }
        if (cp < 0x80 || ttf_codepoint_covered(cp)) {
            if ((size_t)n < cap - o) { memcpy(out + o, p, (size_t)n); o += (size_t)n; }
        } else {
            out[o++] = '?';
            if (cp != last_missing) {
                last_missing = cp;
                ESP_LOGI(TAG, "transfer font: missing U+%04X", (unsigned)cp);
            }
        }
        p += n;
    }
    out[o] = 0;
    return out;
}

typedef struct {
    app_boot_mode_t mode;
    read_pico_transfer_status_t net;
    pico_update_status_t ota;
    bool usb_ready;
    bool usb_connected;
    bool ready_sent;
    esp_err_t last_err;
    uint64_t capacity;
    bool pressed;
    int missing_logged;
} boot_ui_t;

static void draw_boot_page(uint8_t *fb, const boot_ui_t *ui) {
    ui_clear_page(fb);
    const char *title = ui->mode == APP_BOOT_USB ? "USB 读卡" :
                        ui->mode == APP_BOOT_HOTSPOT ? "热点传书" : "WiFi 传输 / OTA 升级";
    ui_text_vc(fb, 342, 107, 34, title, EPD_DRAW_ALIGN_CENTER, false);
    ui_hairline(fb, 152, 36, 612, UI_GRAY_LIGHT);

    EpdRect card = {36, 190, 612, 360};
    ui_fill_round_rect(fb, card, 24, UI_GRAY_WHITE);
    ui_draw_round_rect(fb, card, 24, 0x90);

    char a[128], b[128], c[128];
    if (ui->mode == APP_BOOT_USB) {
        const char *state = ui->usb_connected ? "电脑已连接" :
            ui->usb_ready ? "等待电脑连接" :
            ui->last_err != ESP_OK && ui->last_err != ESP_ERR_INVALID_STATE ? "启动失败" : "正在准备 TF 卡";
        ui_text(fb, 64, 220, 29, state, EPD_DRAW_ALIGN_LEFT, false);
        if (ui->usb_ready) {
            ui_text(fb, 64, 288, 21, "磁盘名称  SD_CARD", EPD_DRAW_ALIGN_LEFT, false);
            snprintf(a, sizeof(a), "TF 卡容量  %.1f GB", ui->capacity / 1073741824.0);
            ui_text(fb, 64, 332, 21, a, EPD_DRAW_ALIGN_LEFT, false);
            ui_text(fb, 64, 400, 21, "1  在电脑上等待复制完成", EPD_DRAW_ALIGN_LEFT, false);
            ui_text(fb, 64, 444, 21, "2  复制完成后先安全弹出 SD_CARD", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->last_err != ESP_OK && ui->last_err != ESP_ERR_INVALID_STATE) {
            snprintf(a, sizeof(a), "USB 模式启动失败：%s", esp_err_to_name(ui->last_err));
            ui_text(fb, 64, 288, 21, a, EPD_DRAW_ALIGN_LEFT, false);
        } else {
            ui_text(fb, 64, 288, 21, "正在卸载本机 TF 卡并启动 USB…", EPD_DRAW_ALIGN_LEFT, false);
        }
        ui_text(fb, 48, 640, 21, "文件存放位置：books（EPUB、TXT）、fonts（TTF、OTF）", EPD_DRAW_ALIGN_LEFT, false);
    } else if (ui->mode == APP_BOOT_HOTSPOT) {
        sanitize_label(ui->net.ssid[0] ? ui->net.ssid : "kiikoread", a, sizeof(a));
        ui_text(fb, 64, 220, 29, a, EPD_DRAW_ALIGN_LEFT, false);
        ui_text(fb, 64, 288, 21, "热点口令：" READ_PICO_TRANSFER_PASSWORD, EPD_DRAW_ALIGN_LEFT, false);
        if (ui->net.network_ready) {
            sanitize_label(ui->net.url, b, sizeof(b));
            ui_text(fb, 64, 344, 21, b, EPD_DRAW_ALIGN_LEFT, false);
            snprintf(c, sizeof(c), "已连接 %u 台 · 已完成 %u 本",
                     (unsigned)ui->net.sta_count, (unsigned)ui->net.done_count);
            ui_text(fb, 64, 404, 21, c, EPD_DRAW_ALIGN_LEFT, false);
            ui_text(fb, 64, 456, 19, "手机连接该热点后，浏览器打开上方地址上传", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->last_err != ESP_OK) {
            snprintf(a, sizeof(a), "热点传书启动失败：%s", esp_err_to_name(ui->last_err));
            ui_text(fb, 64, 344, 21, a, EPD_DRAW_ALIGN_LEFT, false);
        } else {
            ui_text(fb, 64, 344, 21, "正在开启热点并等待连接…", EPD_DRAW_ALIGN_LEFT, false);
        }
    } else {
        sanitize_label(ui->net.wifi_ssid[0] ? ui->net.wifi_ssid : "已保存的 WiFi", a, sizeof(a));
        ui_text(fb, 64, 220, 29, a, EPD_DRAW_ALIGN_LEFT, false);
        if (ui->net.network_ready) {
            sanitize_label(ui->net.url, b, sizeof(b));
            ui_text(fb, 64, 288, 21, b, EPD_DRAW_ALIGN_LEFT, false);
            snprintf(c, sizeof(c), "已完成 %u 本 · 手机需连接同一网络", (unsigned)ui->net.done_count);
            ui_text(fb, 64, 344, 21, c, EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->last_err != ESP_OK) {
            snprintf(a, sizeof(a), "WiFi 传书启动失败：%s", esp_err_to_name(ui->last_err));
            ui_text(fb, 64, 288, 21, a, EPD_DRAW_ALIGN_LEFT, false);
        } else {
            ui_text(fb, 64, 288, 21, "正在连接已保存网络…", EPD_DRAW_ALIGN_LEFT, false);
        }
        if (ui->net.last_error != ESP_OK && ui->net.last_error != ESP_ERR_INVALID_STATE && ui->last_err == ESP_OK)
            ui_text(fb, 64, 404, 20, esp_err_to_name(ui->net.last_error), EPD_DRAW_ALIGN_LEFT, false);
    }

    if (ui->mode == APP_BOOT_WIFI) {
        EpdRect r = ota_rect();
        const char *label = ui->ota.busy ? "正在检查 / 下载…" :
            ui->ota.state == PICO_UPDATE_READY ? "升级包已下载到 TF 卡" :
            ui->ota.state == PICO_UPDATE_AVAILABLE ? "下载升级包" : "检查 OTA 更新";
        ui_draw_button(fb, r, label, ui->ota.state == PICO_UPDATE_AVAILABLE);
        if (ui->ota.state == PICO_UPDATE_AVAILABLE) {
            snprintf(a, sizeof(a), "发现新版本 %s", ui->ota.release.version);
            ui_text(fb, 48, 870, 21, a, EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->ota.state == PICO_UPDATE_LATEST) {
            ui_text(fb, 48, 870, 21, "已是最新版本", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->ota.state == PICO_UPDATE_READY) {
            ui_text(fb, 48, 870, 21, "升级包已存到 TF 卡；重启后在系统升级中安装", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->ota.state == PICO_UPDATE_FAILED) {
            ui_text(fb, 48, 870, 21, ui->ota.message[0] ? ui->ota.message : "OTA 检查失败", EPD_DRAW_ALIGN_LEFT, false);
        }
    }

    EpdRect exit = exit_rect();
    ui_fill_round_rect(fb, exit, 22, ui->pressed ? 0x60 : 0x38);
    ui_text_vc(fb, 342, exit.y + exit.height / 2, 25, "重启返回阅读", EPD_DRAW_ALIGN_CENTER, true);
    ui_text_vc(fb, 342, 1136, 18, "传输模式 · 退出后重启返回阅读系统", EPD_DRAW_ALIGN_CENTER, false);
}

static void leave_mode(app_boot_mode_t mode) {
    ESP_LOGI(TAG, "transfer mode exit: %s", app_boot_mode_name(mode));
    if (mode == APP_BOOT_USB) {
        (void)usb_storage_stop();
    } else {
        pico_online_cancel_join();
        app_transfer_boot_stop();
    }
    app_boot_mode_clear();
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

void app_transfer_boot_run(EpdiyHighlevelState *hl, uint8_t *fb, cst836u_handle_t tp, app_boot_mode_t mode) {
    // 固定内建字体：不读取用户 SD 字库路径。
    app_font_activate_builtin();
    boot_ui_t ui = {0};
    ui.mode = mode;
    ui.last_err = ESP_OK;
    bool was_touched = false;
    bool first = true;
    int64_t last_try = 0, last_poll = 0;
    int64_t last_ota_poll = 0;
    bool started = false;
    unsigned sig_last = 0xFFFFFFFFu;
    int ota_prev = -1;

    if (ui.mode == APP_BOOT_WIFI) {
        // 复用 NVS 已存闭网凭据：STA 模式启动不需要重新输入密码。
        ui.last_err = app_transfer_boot_start(READ_PICO_TRANSFER_MODE_STA);
        started = true;
    } else if (ui.mode == APP_BOOT_HOTSPOT) {
        ui.last_err = app_transfer_boot_start(READ_PICO_TRANSFER_MODE_AP);
        started = true;
    }

    while (true) {
        const int64_t now = esp_timer_get_time() / 1000;
        cst836u_touch_t t = {0};
        if (cst836u_read(tp, &t) == ESP_OK) {
            const bool down = t.touched && !was_touched;
            const bool up = !t.touched && was_touched;
            if (down) {
                if (ui_rect_hit(exit_rect(), t.x, t.y)) ui.pressed = true;
                else if (mode == APP_BOOT_WIFI && ui_rect_hit(ota_rect(), t.x, t.y) && !ui.ota.busy) {
                    const esp_err_t oerr = ui.ota.state == PICO_UPDATE_AVAILABLE
                        ? pico_online_download() : pico_online_check();
                    ESP_LOGI(TAG, "ota: button state=%d result=%s", (int)ui.ota.state, esp_err_to_name(oerr));
                    if (oerr != ESP_OK) ui.last_err = oerr;
                }
            } else if (up) {
                const bool on_exit = ui.pressed && ui_rect_hit(exit_rect(), t.x, t.y);
                ui.pressed = false;
                if (on_exit) leave_mode(mode);
            }
            was_touched = t.touched;
        }

        if (mode == APP_BOOT_USB) {
            if (!started && now - last_try >= 250) {
                last_try = now;
                read_pico_sd_info_t info = {0};
                if (read_pico_sd_get_info(&info) == ESP_OK && info.mounted) {
                    ui.capacity = info.capacity_bytes;
                    esp_err_t err = usb_storage_start();
                    if (err == ESP_OK) {
                        started = true;
                        ui.usb_ready = true;
                        ui.last_err = ESP_OK;
                        app_boot_mode_ready(APP_BOOT_USB);
                    } else {
                        ui.last_err = err;
                    }
                } else if (info.error != ESP_OK) {
                    ui.last_err = info.error;
                } else {
                    ui.last_err = ESP_ERR_INVALID_STATE;
                }
            }
            ui.usb_connected = usb_storage_connected();
            if (ui.usb_ready && ui.capacity == 0) {
                read_pico_sd_info_t info = {0};
                if (read_pico_sd_get_info(&info) == ESP_OK) ui.capacity = info.capacity_bytes;
            }
        } else {
            if (now - last_poll >= 500) {
                last_poll = now;
                read_pico_transfer_service_poll();
                app_transfer_boot_status(&ui.net);
                if (ui.net.network_ready && !ui.ready_sent) {
                    ui.ready_sent = true;
                    app_boot_mode_ready(mode);
                }
            }
            if (mode == APP_BOOT_WIFI && now - last_ota_poll >= 300) {
                last_ota_poll = now;
                pico_online_get_status(&ui.ota);
                const int st = (int)ui.ota.state;
                if (st != ota_prev) {
                    ota_prev = st;
                    if (st == PICO_UPDATE_AVAILABLE) {
                        ESP_LOGI(TAG, "ota: state=available version=%s", ui.ota.release.version);
                    } else if (st == PICO_UPDATE_LATEST) {
                        ESP_LOGI(TAG, "ota: state=latest");
                    } else if (st == PICO_UPDATE_READY) {
                        ESP_LOGI(TAG, "ota: state=ready");
                    } else if (st == PICO_UPDATE_FAILED) {
                        ESP_LOGI(TAG, "ota: state=failed %s", ui.ota.message);
                    }
                }
            }
        }

        unsigned sig = (unsigned)mode ^ ((unsigned)ui.usb_ready << 2) ^ ((unsigned)ui.usb_connected << 3) ^
                       ((unsigned)ui.net.network_ready << 4) ^ ((unsigned)ui.net.done_count << 5) ^
                       ((unsigned)ui.net.sta_count << 9) ^ ((unsigned)ui.ota.state << 12) ^
                       ((unsigned)ui.last_err << 16) ^ ((unsigned)ui.pressed << 24) ^
                       ((unsigned)(ui.net.last_error) << 20);
        if (first || sig != sig_last) {
            sig_last = sig;
            draw_boot_page(fb, &ui);
            if (first) {
                update_display_from_white(hl);
                first = false;
            } else {
                update_display_fast_page(hl);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
