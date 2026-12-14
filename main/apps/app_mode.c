/*
 * SPDX-License-Identifier: Apache-2.0
 * 64：传输模式启动标志实现（见 app_mode.h）。
 */
#include "app_mode.h"

#include <stdint.h>
#include <stdio.h>

#include "esp_log.h"
#include "nvs.h"
#include "ui_kit.h"

static const char *TAG = "app_mode";
#define MODE_NS "rp_boot_mode"
#define KEY_MODE "mode"
#define KEY_COUNT "cnt"

const char *app_boot_mode_name(app_boot_mode_t mode) {
    switch (mode) {
        case APP_BOOT_WIFI: return "wifi";
        case APP_BOOT_HOTSPOT: return "hotspot";
        case APP_BOOT_USB: return "usb";
        default: return "normal";
    }
}

app_boot_mode_t app_boot_mode_begin(void) {
    nvs_handle_t h;
    if (nvs_open(MODE_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGI(TAG, "boot mode: normal");
        return APP_BOOT_NORMAL;
    }
    uint8_t mode = 0;
    uint8_t count = 0;
    if (nvs_get_u8(h, KEY_MODE, &mode) != ESP_OK) mode = 0;
    if (nvs_get_u8(h, KEY_COUNT, &count) != ESP_OK) count = 0;
    if (mode < APP_BOOT_WIFI || mode > APP_BOOT_USB) {
        nvs_close(h);
        ESP_LOGI(TAG, "boot mode: normal");
        return APP_BOOT_NORMAL;
    }
    if (count >= 2) {
        // 逃生阀：连续两次都没走到 mode ready（崩溃/拔卡失败），第三次只清标志回阅读。
        // 计数保留原值，供现场核对；新请求或 mode ready 时再清零。
        // Escape valve: two boots without reaching mode ready clear only the flag and
        // return to reading; the count is kept as evidence and reset on a new request
        // or on mode ready.
        const esp_err_t err = nvs_erase_key(h, KEY_MODE);
        if (err == ESP_OK) (void)nvs_commit(h);
        nvs_close(h);
        ESP_LOGW(TAG, "mode forced clear (count=2)");
        ESP_LOGI(TAG, "boot mode: normal");
        return APP_BOOT_NORMAL;
    }
    const uint8_t next = (uint8_t)(count + 1);
    esp_err_t err = nvs_set_u8(h, KEY_COUNT, next);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mode count write failed: %s", esp_err_to_name(err));
    }
    const app_boot_mode_t m = (app_boot_mode_t)mode;
    ESP_LOGI(TAG, "boot mode: transfer(%s)", app_boot_mode_name(m));
    return m;
}

bool app_boot_mode_set(app_boot_mode_t mode) {
    if (mode < APP_BOOT_WIFI || mode > APP_BOOT_USB) return false;
    nvs_handle_t h;
    esp_err_t err = nvs_open(MODE_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mode flag: open failed %s", esp_err_to_name(err));
        return false;
    }
    err = nvs_set_u8(h, KEY_MODE, (uint8_t)mode);
    // 新请求重新给满三次机会：计数归零。/ A fresh request gets a full three tries.
    if (err == ESP_OK) err = nvs_set_u8(h, KEY_COUNT, 0);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mode flag: write failed %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "mode flag: set %s", app_boot_mode_name(mode));
    return true;
}

bool app_boot_mode_clear(void) {
    nvs_handle_t h;
    if (nvs_open(MODE_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_erase_key(h, KEY_MODE);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mode flag: clear failed %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "mode flag: clear");
    return true;
}

static EpdRect confirm_rect(int which) {
    // 0 取消 / 1 确认
    return which == 0 ? (EpdRect){86, 636, 230, 64} : (EpdRect){368, 636, 230, 64};
}

void app_boot_confirm_draw(uint8_t *fb, app_boot_mode_t mode) {
    EpdRect panel = {54, 396, 576, 330};
    ui_fill_round_rect(fb, panel, 25, UI_GRAY_WHITE);
    ui_draw_round_rect(fb, panel, 25, 0x48);
    char title[64];
    const char *what = mode == APP_BOOT_USB ? "USB 读卡模式" :
                       mode == APP_BOOT_HOTSPOT ? "热点传书模式" : "WiFi 传输 / OTA 升级";
    snprintf(title, sizeof(title), "即将重启进入%s", what);
    if (mode == APP_BOOT_WIFI) snprintf(title + strlen(title), sizeof(title) - strlen(title), " 模式");
    ui_text_vc(fb, 342, 466, 27, title, EPD_DRAW_ALIGN_CENTER, false);
    ui_text_vc(fb, 342, 526, 19, "确认后保存标志并重启；阅读系统不会在当前会话保留",
               EPD_DRAW_ALIGN_CENTER, false);
    ui_draw_button(fb, confirm_rect(0), "取消", false);
    ui_draw_button(fb, confirm_rect(1), "确认重启", true);
}

int app_boot_confirm_hit(uint16_t x, uint16_t y) {
    if (ui_rect_hit(confirm_rect(0), x, y)) return 0;
    if (ui_rect_hit(confirm_rect(1), x, y)) return 1;
    return -1;
}

void app_boot_mode_ready(app_boot_mode_t mode) {
    ESP_LOGI(TAG, "mode ready: %s", app_boot_mode_name(mode));
    nvs_handle_t h;
    if (nvs_open(MODE_NS, NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t err = nvs_set_u8(h, KEY_COUNT, 0);
    if (err == ESP_OK) (void)nvs_commit(h);
    nvs_close(h);
}
