/*
 * SPDX-License-Identifier: Apache-2.0
 * 64：单功能传输模式页面（boot 标志分流后的三场 + 重启返回阅读）。
 * 固定 builtin.ttf；不含阅读业务/书架/BT 栈；动态串缺字用 ? 占位并留日志。
 *
 * 64 上机判读修复：
 *  - 热点/WiFi 启动前等待 TF 卡挂载完成，不再把 probe 中的 presence 误判为挂载失败；
 *    启动失败统一干净收尾并给出重试入口；退出前等待探测结束、干净卸载后再重启。
 *  - 传输入口起逐阶段打印 internal free / largest / dma largest。
 *  - WiFi 场补齐设备端配网（扫描 / 选网 / 密码键盘 / 保存 NVS / 重连 / 遗忘 / 重扫）。
 *  - OTA 前暂停完整传书会话（释放 HTTP/WiFi 内部连续内存），结束后恢复 WiFi 传输。
 */
#include "app_transfer_boot.h"

#include <stdio.h>
#include <string.h>

#include "app_font_context.h"
#include "display.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ota_online.h"
#include "read_pico_sd.h"
#include "ttf_font.h"
#include "ui_keyboard.h"
#include "ui_kit.h"
#include "ui_text_input.h"
#include "usb_storage.h"

static const char *TAG = "transfer_mode";

static EpdRect exit_rect(void) { return (EpdRect){36, 1016, 612, 88}; }
static EpdRect ota_rect(void) { return (EpdRect){36, 760, 612, 84}; }
static EpdRect config_rect(void) { return (EpdRect){36, 590, 300, 76}; }
static EpdRect reconnect_rect(void) { return (EpdRect){348, 590, 300, 76}; }
static EpdRect hotspot_retry_rect(void) { return (EpdRect){36, 590, 612, 76}; }
static EpdRect back_rect(void) { return (EpdRect){36, 1080, 612, 84}; }

// 传输各阶段三段式内存行（internal free / largest + dma largest）。
static void boot_mem(const char *where) {
    ESP_LOGI(TAG, "mem[transfer-%s]: internal free=%u largest=%u dma largest=%u",
             where,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
}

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

static void fit_label(char *text, int px, int width) {
    while (*text && ttf_text_width_px(px, text) > width) {
        size_t n = strlen(text) - 1;
        while (n && ((unsigned char)text[n] & 0xc0) == 0x80) --n;
        text[n] = 0;
    }
}

typedef enum { BOOT_VIEW_MAIN, BOOT_VIEW_NETWORKS, BOOT_VIEW_PASSWORD } boot_view_t;

enum {
    CTRL_NONE = -1,
    CTRL_KEYBOARD = -2,
    CTRL_EXIT = 100,
    CTRL_OTA = 101,
    CTRL_CONFIG = 102,
    CTRL_RECONNECT = 103,
    CTRL_HOTSPOT_RETRY = 104,
};

#define BOOT_NETWORK_ROWS 4
#define BOOT_PASSWORD_MAX 64

typedef struct {
    app_boot_mode_t mode;
    boot_view_t view;
    read_pico_transfer_status_t net;
    pico_update_status_t ota;
    bool usb_ready;
    bool usb_connected;
    bool ready_sent;
    esp_err_t last_err;
    uint64_t capacity;
    bool pressed;
    int pressed_ctrl;
    bool sd_waiting;
    bool sd_timed_out;
    bool need_start;
    bool started_session;
    int64_t sd_begin_ms;
    int64_t sd_remount_ms;
    int64_t next_try_ms;
    bool ota_released;
    int ota_prev;
    char ota_note[96];
} boot_ui_t;

typedef struct {
    read_pico_transfer_network_t networks[READ_PICO_TRANSFER_SCAN_MAX];
    read_pico_transfer_network_t selected;
    size_t network_count;
    size_t network_page;
    bool scan_pending;
    int64_t scan_at;
    esp_err_t scan_error;
    bool saved_configured;
    bool password_visible;
    bool forget_confirm;
    char saved_ssid[33];
    char password[BOOT_PASSWORD_MAX + 1];
    char message[96];
    ui_text_edit_t password_input;
} boot_prov_t;

static boot_prov_t s_prov;

static EpdRect network_control_rect(int id) {
    if (id >= 0 && id < BOOT_NETWORK_ROWS) return (EpdRect){36, 465 + id * 95, 612, 95};
    if (id == 6) return (EpdRect){501, 244, 123, 56};
    if (id == 11) return s_prov.forget_confirm ? ui_row_rect(0, 2, 600, UI_BTN_H) : (EpdRect){501, 315, 123, 52};
    if (id == 12) return ui_row_rect(1, 2, 600, UI_BTN_H);
    bool paged = s_prov.network_count > BOOT_NETWORK_ROWS;
    if (id == 7) return paged ? (EpdRect){36, 873, 64, 66} : (EpdRect){0};
    if (id == 8) return paged ? (EpdRect){112, 873, 460, 66} : (EpdRect){36, 873, 612, 66};
    if (id == 9) return paged ? (EpdRect){584, 873, 64, 66} : (EpdRect){0};
    if (id == 13) return back_rect();
    return (EpdRect){0};
}

static EpdRect password_control_rect(int id) {
    if (id == 44) return (EpdRect){36, 434, 278, 68};
    if (id == 45) return (EpdRect){500, 215, 148, 58};
    if (id == 46) return (EpdRect){330, 434, 318, 68};
    if (id == 47) return (EpdRect){UI_MARGIN, 288, ui_content_width(), 86};
    return (EpdRect){0};
}

static void boot_button(uint8_t *fb, EpdRect rect, const char *label, bool dark, bool pressed) {
    if (pressed) ui_draw_pressed_round_rect(fb, rect, UI_BTN_RADIUS);
    ui_draw_button(fb, rect, label, dark);
}

static void network_border(uint8_t *fb, EpdRect rect, int radius) {
    ui_draw_round_rect(fb, rect, radius, 0x50);
    ui_draw_round_rect(fb, (EpdRect){rect.x + 1, rect.y + 1, rect.width - 2, rect.height - 2}, radius - 1, 0x50);
}

static void network_button(uint8_t *fb, int id, const char *label, bool dark) {
    EpdRect rect = network_control_rect(id);
    ui_fill_round_rect(fb, rect, 16, dark ? UI_GRAY_BLACK : UI_GRAY_WHITE);
    if (!dark) network_border(fb, rect, 16);
    ui_text_vc(fb, rect.x + rect.width / 2, rect.y + rect.height / 2, 24, label,
               EPD_DRAW_ALIGN_CENTER, dark);
}

static void boot_header(uint8_t *fb, const char *title, const char *subtitle) {
    ui_text_vc(fb, 342, 107, 34, title, EPD_DRAW_ALIGN_CENTER, false);
    if (subtitle && subtitle[0]) {
        ui_text(fb, 36, 153, 20, subtitle, EPD_DRAW_ALIGN_LEFT, false);
        ui_hairline(fb, 190, 36, 612, UI_GRAY_LIGHT);
    } else {
        ui_hairline(fb, 152, 36, 612, UI_GRAY_LIGHT);
    }
}

static void draw_networks_page(uint8_t *fb, const boot_ui_t *ui, boot_prov_t *p) {
    ui_clear_page(fb);
    if (p->forget_confirm) {
        boot_header(fb, "遗忘网络", "仅清除 WiFi 连接信息，不影响图书");
        char name[33], safe[80];
        snprintf(name, sizeof(name), "%s", p->saved_ssid);
        fit_label(name, 24, ui_content_width());
        sanitize_label(name, safe, sizeof(safe));
        ui_text(fb, UI_MARGIN, 350, 24, safe, EPD_DRAW_ALIGN_LEFT, false);
        ui_text(fb, UI_MARGIN, 450, 21, p->message, EPD_DRAW_ALIGN_LEFT, false);
        boot_button(fb, network_control_rect(11), "确认遗忘", true, ui->pressed_ctrl == 11);
        boot_button(fb, network_control_rect(12), "取消", false, ui->pressed_ctrl == 12);
        return;
    }
    boot_header(fb, "无线网络", NULL);
    ui_text(fb, 42, 182, 24, "当前网络", EPD_DRAW_ALIGN_LEFT, false);
    EpdRect current = {36, 224, 612, 154};
    ui_fill_round_rect(fb, current, 22, UI_GRAY_WHITE);
    network_border(fb, current, 22);
    if (p->saved_configured) {
        char saved[40], safe[80];
        snprintf(saved, sizeof(saved), "%s", p->saved_ssid);
        fit_label(saved, 29, 375);
        sanitize_label(saved, safe, sizeof(safe));
        ui_text(fb, 104, 243, 29, safe, EPD_DRAW_ALIGN_LEFT, false);
        const char *state = ui->net.network_ready ? "已连接" : "已保存 · 尚未连接";
        ui_text(fb, 64, 297, 23, state, EPD_DRAW_ALIGN_LEFT, false);
        char address[80];
        const char *url = !strncmp(ui->net.url, "http://", 7) ? ui->net.url + 7 : ui->net.url;
        snprintf(address, sizeof(address), "%.79s",
                 ui->net.network_ready ? (url[0] ? url : "已连接") : "连接后可传书和升级");
        fit_label(address, 21, 419);
        ui_text(fb, 64, 336, 21, address, EPD_DRAW_ALIGN_LEFT, false);
        network_button(fb, 6, ui->net.network_ready ? "断开" : "连接", !ui->net.network_ready);
        if (ui->pressed_ctrl == 11) ui_draw_pressed_round_rect(fb, network_control_rect(11), 14);
        ui_text_vc(fb, 563, 341, 21, "遗忘网络", EPD_DRAW_ALIGN_CENTER, false);
    } else {
        ui_text(fb, 64, 253, 29, "尚未保存网络", EPD_DRAW_ALIGN_LEFT, false);
        ui_text(fb, 64, 312, 23, "请从下方列表选择 2.4 GHz WiFi", EPD_DRAW_ALIGN_LEFT, false);
    }
    char count[64];
    snprintf(count, sizeof(count), "%u 个 · %u/%u 页", (unsigned)p->network_count,
             (unsigned)p->network_page + 1,
             (unsigned)(p->network_count ? (p->network_count + BOOT_NETWORK_ROWS - 1) / BOOT_NETWORK_ROWS : 1));
    ui_text(fb, 42, 418, 24, "附近网络", EPD_DRAW_ALIGN_LEFT, false);
    ui_text(fb, 642, 420, 21, count, EPD_DRAW_ALIGN_RIGHT, false);
    EpdRect list = {36, 465, 612, 380};
    ui_fill_round_rect(fb, list, 22, UI_GRAY_WHITE);
    if (p->scan_pending) {
        ui_text_vc(fb, 342, 655, 25, "正在扫描 2.4 GHz WiFi", EPD_DRAW_ALIGN_CENTER, false);
    } else if (!p->network_count) {
        ui_text_vc(fb, 342, 620, 25, p->scan_error == ESP_OK ? "没有发现可用网络" : "扫描没有完成",
                   EPD_DRAW_ALIGN_CENTER, false);
        ui_text_vc(fb, 342, 678, 21, p->scan_error == ESP_OK ? "请靠近路由器后重新扫描" : "点下方按钮重试",
                   EPD_DRAW_ALIGN_CENTER, false);
    }
    for (int row = 0; !p->scan_pending && row < BOOT_NETWORK_ROWS; ++row) {
        size_t index = p->network_page * BOOT_NETWORK_ROWS + (size_t)row;
        if (index >= p->network_count) break;
        const read_pico_transfer_network_t *network = &p->networks[index];
        EpdRect rect = network_control_rect(row);
        if (ui->pressed_ctrl == row) ui_draw_pressed_round_rect(fb, rect, 0);
        if (row) ui_fill_rect_fast((EpdRect){64, rect.y, 556, 2}, 0x70, fb);
        char name[33], safe[80], detail[64];
        snprintf(name, sizeof(name), "%s", network->ssid);
        fit_label(name, 28, 520);
        sanitize_label(name, safe, sizeof(safe));
        ui_text(fb, 64, rect.y + 16, 28, safe, EPD_DRAW_ALIGN_LEFT, false);
        snprintf(detail, sizeof(detail), "%s · %s",
                 network->rssi > -60 ? "信号强" : network->rssi > -75 ? "信号良好" : "信号一般",
                 !network->supported ? "暂不支持" : network->requires_password ? "需要密码" : "开放网络");
        ui_text(fb, 64, rect.y + 59, 21, detail, EPD_DRAW_ALIGN_LEFT, false);
        ui_text_vc(fb, 615, rect.y + 47, 27, ">", EPD_DRAW_ALIGN_CENTER, false);
    }
    network_border(fb, list, 22);
    if (p->network_count > BOOT_NETWORK_ROWS) {
        network_button(fb, 7, "<", false);
        network_button(fb, 9, ">", false);
    }
    network_button(fb, 8, p->scan_error == ESP_OK ? "重新扫描" : "重试扫描", false);
    ui_text(fb, 42, 976, 21, "支持 2.4 GHz WiFi（信道 1–13）", EPD_DRAW_ALIGN_LEFT, false);
    char message[96];
    snprintf(message, sizeof(message), "%s", p->message[0] ? p->message : "选择网络后输入连接密码并保存到本机");
    fit_label(message, 21, 600);
    ui_text(fb, 42, 1014, 21, message, EPD_DRAW_ALIGN_LEFT, false);
    boot_button(fb, back_rect(), "返回", false, ui->pressed_ctrl == 13);
}

static void draw_password_page(uint8_t *fb, const boot_ui_t *ui, boot_prov_t *p) {
    ui_clear_page(fb);
    boot_header(fb, "连接 WiFi", "输入完成后连接，密码只保存在本机");
    char name[33], safe[80];
    snprintf(name, sizeof(name), "%s", p->selected.ssid);
    fit_label(name, 24, ui_content_width());
    sanitize_label(name, safe, sizeof(safe));
    ui_text(fb, UI_MARGIN, 176, 24, safe, EPD_DRAW_ALIGN_LEFT, false);
    char caption[80];
    size_t len = strlen(p->password);
    snprintf(caption, sizeof(caption), "%s · %u/%u",
             p->selected.requires_password ? "密码" : "开放网络，无需密码",
             (unsigned)len, (unsigned)BOOT_PASSWORD_MAX);
    ui_text_fixed_vc(fb, UI_MARGIN, 240, 22, caption, EPD_DRAW_ALIGN_LEFT, false);
    ui_text_input_draw(fb, &p->password_input, password_control_rect(47),
                       UI_PX_BODY, !p->password_visible, NULL);
    ui_text_fixed_vc(fb, 36, 399, 22,
                     p->message[0] ? p->message : "支持英文、数字、符号和空格",
                     EPD_DRAW_ALIGN_LEFT, false);
    boot_button(fb, password_control_rect(44), "取消", false, ui->pressed_ctrl == 44);
    boot_button(fb, password_control_rect(45), p->password_visible ? "隐藏" : "显示", false,
                ui->pressed_ctrl == 45);
    boot_button(fb, password_control_rect(46), "连接并保存", true, ui->pressed_ctrl == 46);
    ui_keyboard_draw(fb, 560);
}

static void draw_boot_page(uint8_t *fb, const boot_ui_t *ui) {
    if (ui->view == BOOT_VIEW_NETWORKS) {
        draw_networks_page(fb, ui, &s_prov);
        return;
    }
    if (ui->view == BOOT_VIEW_PASSWORD) {
        draw_password_page(fb, ui, &s_prov);
        return;
    }
    ui_clear_page(fb);
    const char *title = ui->mode == APP_BOOT_USB ? "USB 读卡" :
                        ui->mode == APP_BOOT_HOTSPOT ? "热点传书" : "WiFi 传输 / OTA 升级";
    ui_text_vc(fb, 342, 107, 34, title, EPD_DRAW_ALIGN_CENTER, false);
    ui_hairline(fb, 152, 36, 612, UI_GRAY_LIGHT);

    EpdRect card = {36, 190, 612, 360};
    ui_fill_round_rect(fb, card, 24, UI_GRAY_WHITE);
    ui_draw_round_rect(fb, card, 24, 0x90);

    char a[160], b[160], c[160];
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
        } else if (ui->sd_waiting) {
            ui_text(fb, 64, 344, 21, "正在等待 TF 卡挂载完成…", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->last_err == ESP_ERR_TIMEOUT) {
            ui_text(fb, 64, 344, 21, "TF 卡挂载超时，请检查卡后重试", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->last_err != ESP_OK) {
            snprintf(a, sizeof(a), "热点传书启动失败：%s", esp_err_to_name(ui->last_err));
            ui_text(fb, 64, 344, 21, a, EPD_DRAW_ALIGN_LEFT, false);
            ui_text(fb, 64, 404, 19, "可点击下方按钮重试，或重启返回阅读", EPD_DRAW_ALIGN_LEFT, false);
        } else {
            ui_text(fb, 64, 344, 21, "正在开启热点并等待连接…", EPD_DRAW_ALIGN_LEFT, false);
        }
        if (!ui->net.network_ready) {
            boot_button(fb, hotspot_retry_rect(),
                        ui->last_err != ESP_OK && !ui->sd_waiting ? "重试启动热点" : "重新启动热点",
                        true, ui->pressed_ctrl == CTRL_HOTSPOT_RETRY);
        }
    } else {
        const char *ssid = ui->net.wifi_ssid;
        if (!ui->net.wifi_configured && !ssid[0]) ssid = "尚未配置 WiFi 网络";
        sanitize_label(ssid, a, sizeof(a));
        ui_text(fb, 64, 220, 29, a, EPD_DRAW_ALIGN_LEFT, false);
        if (ui->net.network_ready) {
            sanitize_label(ui->net.url, b, sizeof(b));
            ui_text(fb, 64, 288, 21, b, EPD_DRAW_ALIGN_LEFT, false);
            snprintf(c, sizeof(c), "已完成 %u 本 · 手机需连接同一网络", (unsigned)ui->net.done_count);
            ui_text(fb, 64, 344, 21, c, EPD_DRAW_ALIGN_LEFT, false);
            ui_text(fb, 64, 404, 19, "浏览器打开上方地址上传，或使用下方按钮配网", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->ota_released && ui->ota.busy) {
            ui_text(fb, 64, 288, 21, "正在进行 OTA 更新，WiFi 传输暂歇", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->sd_waiting) {
            ui_text(fb, 64, 288, 21, "正在等待 TF 卡挂载完成…", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->last_err == ESP_ERR_TIMEOUT) {
            ui_text(fb, 64, 288, 21, "TF 卡挂载超时，请检查卡后重试", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->last_err != ESP_OK) {
            snprintf(a, sizeof(a), "WiFi 传书启动失败：%s", esp_err_to_name(ui->last_err));
            ui_text(fb, 64, 288, 21, a, EPD_DRAW_ALIGN_LEFT, false);
            ui_text(fb, 64, 344, 19, "请点击下方「配置网络」或「重试连接」", EPD_DRAW_ALIGN_LEFT, false);
        } else if (!ui->net.wifi_configured) {
            ui_text(fb, 64, 288, 21, "尚未配置 WiFi，请先选择网络", EPD_DRAW_ALIGN_LEFT, false);
            ui_text(fb, 64, 344, 19, "点击下方「配置网络」扫描并保存 WiFi", EPD_DRAW_ALIGN_LEFT, false);
        } else if (ui->net.state == READ_PICO_TRANSFER_ERROR) {
            ui_text(fb, 64, 288, 21, "连接失败，请检查密码或信号后重试", EPD_DRAW_ALIGN_LEFT, false);
        } else {
            ui_text(fb, 64, 288, 21, "正在连接已保存网络…", EPD_DRAW_ALIGN_LEFT, false);
        }
        if (ui->net.last_error != ESP_OK && ui->net.last_error != ESP_ERR_INVALID_STATE &&
            ui->last_err == ESP_OK && !ui->net.network_ready) {
            snprintf(c, sizeof(c), "原因：%s", esp_err_to_name(ui->net.last_error));
            ui_text(fb, 64, 404, 19, c, EPD_DRAW_ALIGN_LEFT, false);
        }
        boot_button(fb, config_rect(), "配置网络", true, ui->pressed_ctrl == CTRL_CONFIG);
        const char *retry_label = (ui->last_err != ESP_OK || ui->net.state == READ_PICO_TRANSFER_ERROR)
                                      ? "重试连接" : "重新连接";
        boot_button(fb, reconnect_rect(), retry_label, false, ui->pressed_ctrl == CTRL_RECONNECT);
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
        } else if (ui->ota.state == PICO_UPDATE_FAILED || ui->ota_note[0]) {
            char msg[128], safe[160];
            snprintf(msg, sizeof(msg), "%s", ui->ota_note[0] ? ui->ota_note :
                     (ui->ota.message[0] ? ui->ota.message : "OTA 检查失败"));
            sanitize_label(msg, safe, sizeof(safe));
            fit_label(safe, 19, 590);
            ui_text(fb, 48, 870, 19, safe, EPD_DRAW_ALIGN_LEFT, false);
        }
    }

    EpdRect exit = exit_rect();
    ui_fill_round_rect(fb, exit, 22, ui->pressed ? 0x60 : 0x38);
    ui_text_vc(fb, 342, exit.y + exit.height / 2, 25, "重启返回阅读", EPD_DRAW_ALIGN_CENTER, true);
    ui_text_vc(fb, 342, 1136, 18, "传输模式 · 退出后重启返回阅读系统", EPD_DRAW_ALIGN_CENTER, false);
}

static void clear_password(boot_prov_t *p) {
    volatile char *ptr = p->password;
    for (size_t i = 0; i < sizeof(p->password); ++i) ptr[i] = 0;
    ui_text_edit_init(&p->password_input, p->password, sizeof(p->password));
    p->password_visible = false;
    ui_keyboard_end();
}

static int boot_hit(const boot_ui_t *ui, const boot_prov_t *p, int x, int y) {
    if (ui->view == BOOT_VIEW_PASSWORD) {
        if (ui_rect_hit(password_control_rect(47), x, y)) return 47;
        for (int i = 44; i <= 46; ++i)
            if (ui_rect_hit(password_control_rect(i), x, y)) return i;
        if (y >= 560) return CTRL_KEYBOARD;
        return CTRL_NONE;
    }
    if (ui->view == BOOT_VIEW_NETWORKS) {
        if (p->forget_confirm) {
            for (int i = 11; i <= 12; ++i)
                if (ui_rect_hit(network_control_rect(i), x, y)) return i;
            return CTRL_NONE;
        }
        for (int i = 0; i < 12; ++i) {
            if (i < BOOT_NETWORK_ROWS &&
                (p->scan_pending || p->network_page * BOOT_NETWORK_ROWS + (size_t)i >= p->network_count))
                continue;
            if ((i == 6 || i == 11) && !p->saved_configured) continue;
            if (ui_rect_hit(network_control_rect(i), x, y)) return i;
        }
        if (ui_rect_hit(network_control_rect(13), x, y)) return 13;
        return CTRL_NONE;
    }
    if (ui_rect_hit(exit_rect(), x, y)) return CTRL_EXIT;
    if (ui->mode == APP_BOOT_WIFI) {
        if (ui_rect_hit(ota_rect(), x, y)) return CTRL_OTA;
        if (ui_rect_hit(config_rect(), x, y)) return CTRL_CONFIG;
        if (ui_rect_hit(reconnect_rect(), x, y)) return CTRL_RECONNECT;
    } else if (ui->mode == APP_BOOT_HOTSPOT) {
        if (ui_rect_hit(hotspot_retry_rect(), x, y)) return CTRL_HOTSPOT_RETRY;
    }
    return CTRL_NONE;
}

static void prov_enter_networks(boot_ui_t *ui, boot_prov_t *p, int64_t now) {
    pico_online_cancel_join();
    app_transfer_boot_stop();
    app_transfer_boot_status(&ui->net);
    ui->started_session = false;
    ui->need_start = false;
    ui->ready_sent = false;
    ui->last_err = ESP_OK;
    ui->sd_waiting = false;
    ui->sd_timed_out = false;
    ui->ota_note[0] = 0;
    ui->view = BOOT_VIEW_NETWORKS;
    p->network_count = 0;
    p->network_page = 0;
    p->forget_confirm = false;
    p->scan_pending = true;
    p->scan_at = now + 180;
    p->scan_error = ESP_OK;
    p->message[0] = 0;
    read_pico_transfer_get_saved_wifi(p->saved_ssid, &p->saved_configured);
    clear_password(p);
    ui->pressed_ctrl = CTRL_NONE;
}

static void prov_restart_transfer(boot_ui_t *ui, boot_prov_t *p, int64_t now) {
    pico_online_cancel_join();
    app_transfer_boot_stop();
    app_transfer_boot_status(&ui->net);
    clear_password(p);
    ui->view = BOOT_VIEW_MAIN;
    ui->last_err = ESP_OK;
    ui->ready_sent = false;
    ui->started_session = false;
    ui->sd_waiting = false;
    ui->sd_timed_out = false;
    ui->sd_begin_ms = now;
    ui->sd_remount_ms = 0;
    ui->next_try_ms = now;
    ui->need_start = true;
    ui->ota_note[0] = 0;
    ui->pressed_ctrl = CTRL_NONE;
}

static void prov_back(boot_ui_t *ui, boot_prov_t *p, int64_t now) {
    read_pico_transfer_get_saved_wifi(p->saved_ssid, &p->saved_configured);
    if (p->saved_configured) {
        prov_restart_transfer(ui, p, now);
    } else {
        clear_password(p);
        ui->view = BOOT_VIEW_MAIN;
        ui->pressed_ctrl = CTRL_NONE;
        ui->last_err = ESP_OK;
        ui->need_start = false;
    }
}

static void prov_finish_saved(boot_ui_t *ui, boot_prov_t *p, int64_t now) {
    read_pico_transfer_get_saved_wifi(p->saved_ssid, &p->saved_configured);
    prov_restart_transfer(ui, p, now);
}

static void prov_password_save(boot_ui_t *ui, boot_prov_t *p, int64_t now) {
    const size_t len = strlen(p->password);
    if (p->selected.requires_password && len < 8) {
        snprintf(p->message, sizeof(p->message), "加密网络密码至少 8 个字符");
        return;
    }
    const esp_err_t err = read_pico_transfer_save_wifi(p->selected.ssid,
                                                       p->selected.requires_password ? p->password : "");
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "wifi credentials saved ssid_len=%u", (unsigned)strlen(p->selected.ssid));
        prov_finish_saved(ui, p, now);
    } else {
        snprintf(p->message, sizeof(p->message), "%s",
                 err == ESP_ERR_INVALID_ARG ? "密码须 8–63 字符或 64 位十六进制"
                                            : "保存失败，输入已保留，请重试");
        ESP_LOGE(TAG, "wifi credentials save failed: %s", esp_err_to_name(err));
    }
}

static void prov_password_connect(boot_ui_t *ui, boot_prov_t *p, int64_t now) {
    prov_password_save(ui, p, now);
}

// 返回 true 表示需要离开模式（已在内部调用 leave_mode 的路径不返回）。
static void prov_action(boot_ui_t *ui, boot_prov_t *p, int id, int64_t now) {
    if (ui->view == BOOT_VIEW_NETWORKS) {
        if (p->forget_confirm) {
            if (id == 12) {
                p->forget_confirm = false;
                p->message[0] = 0;
            } else if (id == 11) {
                const esp_err_t err = read_pico_transfer_forget_wifi();
                if (err == ESP_OK) {
                    read_pico_transfer_get_saved_wifi(p->saved_ssid, &p->saved_configured);
                    app_transfer_boot_status(&ui->net);
                    p->forget_confirm = false;
                    snprintf(p->message, sizeof(p->message), "已遗忘网络");
                } else {
                    snprintf(p->message, sizeof(p->message), "遗忘失败，请重试或取消");
                    ESP_LOGE(TAG, "wifi forget failed: %s", esp_err_to_name(err));
                }
            }
            return;
        }
        if (id < BOOT_NETWORK_ROWS) {
            const size_t index = p->network_page * BOOT_NETWORK_ROWS + (size_t)id;
            if (index >= p->network_count) return;
            p->selected = p->networks[index];
            if (!p->selected.supported) {
                snprintf(p->message, sizeof(p->message), "此网络认证暂不支持，请选择其他网络");
                return;
            }
            if (!p->selected.requires_password) {
                const esp_err_t err = read_pico_transfer_save_wifi(p->selected.ssid, "");
                if (err == ESP_OK) {
                    prov_finish_saved(ui, p, now);
                } else {
                    snprintf(p->message, sizeof(p->message), "开放网络保存失败，请重试");
                    ESP_LOGE(TAG, "open wifi save failed: %s", esp_err_to_name(err));
                }
                return;
            }
            clear_password(p);
            p->message[0] = 0;
            ui_keyboard_begin(&p->password_input, true);
            ui->view = BOOT_VIEW_PASSWORD;
            ui->pressed_ctrl = CTRL_NONE;
            return;
        }
        if (id == 6) {
            // 配网页里服务已停，点「连接」直接回主页面按已保存凭据重连。
            prov_back(ui, p, now);
        } else if (id == 7 && p->network_page) {
            --p->network_page;
        } else if (id == 8) {
            p->scan_pending = true;
            p->scan_at = now + 180;
            p->scan_error = ESP_OK;
            p->network_page = 0;
            p->message[0] = 0;
            ui->pressed_ctrl = CTRL_NONE;
        } else if (id == 9 && (p->network_page + 1) * BOOT_NETWORK_ROWS < p->network_count) {
            ++p->network_page;
        } else if (id == 11) {
            p->forget_confirm = true;
            p->message[0] = 0;
        } else if (id == 13) {
            prov_back(ui, p, now);
        }
        return;
    }
    if (ui->view == BOOT_VIEW_PASSWORD) {
        if (id == 44) {
            clear_password(p);
            p->message[0] = 0;
            ui->view = BOOT_VIEW_NETWORKS;
        } else if (id == 45) {
            p->password_visible = !p->password_visible;
        } else if (id == 46) {
            prov_password_save(ui, p, now);
        }
        return;
    }
    if (id == CTRL_CONFIG) {
        prov_enter_networks(ui, p, now);
    } else if (id == CTRL_RECONNECT || id == CTRL_HOTSPOT_RETRY) {
        prov_restart_transfer(ui, p, now);
    }
}

static void leave_mode(app_boot_mode_t mode) {
    ESP_LOGI(TAG, "transfer mode exit: %s", app_boot_mode_name(mode));
    boot_mem("exit-before-stop");
    if (mode == APP_BOOT_USB) {
        (void)usb_storage_stop();
    } else {
        pico_online_cancel_join();
        app_transfer_boot_stop();
    }
    // 64 修复：退出重启前等挂载探测收尾并干净卸载 FAT，避免 esp_restart 打断挂载把卡留在中间态。
    // 64 fix: wait for the mount probe and cleanly unmount FAT before restart, so a reset never
    // interrupts an in-flight mount and leaves the card in an intermediate state.
    read_pico_sd_info_t info = {0};
    for (int i = 0; i < 150; ++i) {
        if (read_pico_sd_get_info(&info) != ESP_ERR_NOT_FINISHED) break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (info.present) {
        const esp_err_t serr = read_pico_sd_sync();
        ESP_LOGI(TAG, "transfer mode exit: sd present=%d mounted=%d sync=%s",
                 (int)info.present, (int)info.mounted, esp_err_to_name(serr));
    } else {
        ESP_LOGI(TAG, "transfer mode exit: sd present=0");
    }
    app_boot_mode_clear();
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

void app_transfer_boot_run(EpdiyHighlevelState *hl, uint8_t *fb, cst836u_handle_t tp, app_boot_mode_t mode) {
    // 固定内建字体：不读取用户 SD 字库路径。
    app_font_activate_builtin();
    boot_ui_t ui;
    memset(&ui, 0, sizeof(ui));
    memset(&s_prov, 0, sizeof(s_prov));
    ui.mode = mode;
    ui.view = BOOT_VIEW_MAIN;
    ui.last_err = ESP_OK;
    ui.pressed_ctrl = CTRL_NONE;
    ui.ota_prev = -1;
    const int64_t t_start = esp_timer_get_time() / 1000;
    ui.sd_begin_ms = t_start;
    ui.next_try_ms = t_start;
    if (mode == APP_BOOT_WIFI) {
        ui.need_start = true;
        read_pico_transfer_get_saved_wifi(s_prov.saved_ssid, &s_prov.saved_configured);
    } else if (mode == APP_BOOT_HOTSPOT) {
        ui.need_start = true;
    }
    boot_mem("boot-entry");
    boot_mem("after-font");

    bool was_touched = false;
    bool first = true;
    bool dirty = true;
    int64_t last_poll = 0, last_ota_poll = 0;
    int64_t last_try = 0;

    while (true) {
        const int64_t now = esp_timer_get_time() / 1000;
        cst836u_touch_t t = {0};
        if (cst836u_read(tp, &t) == ESP_OK) {
            const bool down = t.touched && !was_touched;
            const bool up = !t.touched && was_touched;
            if (down) {
                ui.pressed_ctrl = boot_hit(&ui, &s_prov, t.x, t.y);
                ui.pressed = (ui.pressed_ctrl == CTRL_EXIT);
                dirty = true;
            } else if (up) {
                const int ctrl = ui.pressed_ctrl;
                const int hit_up = boot_hit(&ui, &s_prov, t.x, t.y);
                ui.pressed_ctrl = CTRL_NONE;
                ui.pressed = false;
                dirty = true;
                if (ctrl == CTRL_KEYBOARD) {
                    if (ui.view == BOOT_VIEW_PASSWORD) {
                        const ui_keyboard_result_t kr = ui_keyboard_tap(t.x, t.y, 560, now);
                        if (kr == UI_KEYBOARD_DONE) {
                            prov_password_connect(&ui, &s_prov, now);
                        }
                    }
                } else if (ctrl == CTRL_EXIT && hit_up == CTRL_EXIT) {
                    const bool on_exit = true;
                    if (on_exit) leave_mode(mode);
                } else if (ctrl >= 0 && ctrl == hit_up) {
                    if (ui.view == BOOT_VIEW_PASSWORD && ctrl == 47) {
                        ui_text_input_tap(&s_prov.password_input, password_control_rect(47),
                                          UI_PX_BODY, !s_prov.password_visible, NULL, t.x, t.y);
                    } else if (ctrl == CTRL_OTA && ui.ota.busy) {
                        ESP_LOGW(TAG, "ota: button ignored (busy)");
                    } else if (ctrl == CTRL_OTA) {
                        // OTA 前先停完整传书会话：释放 HTTP 任务栈与 WiFi/LwIP 内部连续块，
                        // 仅由 OTA 的 network_only STA 会话持有射频；完成后在轮询里恢复传输。
                        if (!ui.net.wifi_configured && !s_prov.saved_configured) {
                            snprintf(ui.ota_note, sizeof(ui.ota_note), "请先配置 WiFi 网络");
                            dirty = true;
                        } else {
                            ui.ota_note[0] = 0;
                            pico_online_cancel_join();
                            app_transfer_boot_stop();
                            app_transfer_boot_status(&ui.net);
                            ui.started_session = false;
                            ui.need_start = false;
                            ui.ready_sent = false;
                            ui.ota_released = true;
                            ttf_font_cache_clear_all();
                            boot_mem("before-ota");
                            const esp_err_t oerr = ui.ota.state == PICO_UPDATE_AVAILABLE
                                ? pico_online_download() : pico_online_check();
                            ESP_LOGI(TAG, "ota: button state=%d result=%s",
                                     (int)ui.ota.state, esp_err_to_name(oerr));
                            pico_online_get_status(&ui.ota);
                            if (oerr != ESP_OK) {
                                ESP_LOGE(TAG, "ota: start failed %s", esp_err_to_name(oerr));
                                ui.ota_released = false;
                                prov_restart_transfer(&ui, &s_prov, now);
                            }
                        }
                    } else if (ui.ota_released && ui.ota.busy) {
                        ESP_LOGW(TAG, "transfer action ignored during OTA");
                    } else if (ctrl == CTRL_CONFIG) {
                        if (mode == APP_BOOT_WIFI) prov_enter_networks(&ui, &s_prov, now);
                    } else if (ctrl == CTRL_RECONNECT || ctrl == CTRL_HOTSPOT_RETRY) {
                        prov_restart_transfer(&ui, &s_prov, now);
                    } else if (ui.view == BOOT_VIEW_NETWORKS || ui.view == BOOT_VIEW_PASSWORD) {
                        prov_action(&ui, &s_prov, ctrl, now);
                    }
                }
            }
            was_touched = t.touched;
        }

        if (mode == APP_BOOT_USB) {
            if (!ui.started_session && now - last_try >= 250) {
                last_try = now;
                read_pico_sd_info_t info = {0};
                if (read_pico_sd_get_info(&info) == ESP_OK && info.mounted) {
                    ui.capacity = info.capacity_bytes;
                    esp_err_t err = usb_storage_start();
                    if (err == ESP_OK) {
                        ui.started_session = true;
                        ui.usb_ready = true;
                        ui.last_err = ESP_OK;
                        app_boot_mode_ready(APP_BOOT_USB);
                    } else {
                        ui.last_err = err;
                    }
                    dirty = true;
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
            // ---- 64 修复：TF 卡挂载等待 + 启动（仅在主视图且需要启动时） ----
            if (ui.need_start && ui.view == BOOT_VIEW_MAIN && now >= ui.next_try_ms) {
                ui.next_try_ms = now + 250;
                read_pico_sd_info_t sdin = {0};
                const esp_err_t sde = read_pico_sd_get_info(&sdin);
                const bool mounted = (sde == ESP_OK && sdin.mounted);
                const bool absent = (!sdin.present && sde == ESP_ERR_NOT_FOUND);
                if (!mounted && !absent) {
                    ui.sd_waiting = true;
                    if (now - ui.sd_remount_ms >= 1200) {
                        ui.sd_remount_ms = now;
                        ESP_LOGW(TAG, "sd wait: present=%d mounted=%d err=%s -> remount",
                                 (int)sdin.present, (int)sdin.mounted, esp_err_to_name(sde));
                        (void)read_pico_sd_remount();
                    }
                    if (!ui.sd_timed_out && now - ui.sd_begin_ms > 8000) {
                        ui.sd_timed_out = true;
                        ui.last_err = ESP_ERR_TIMEOUT;
                        ESP_LOGE(TAG, "sd wait timeout: present=%d mounted=%d err=%s",
                                 (int)sdin.present, (int)sdin.mounted, esp_err_to_name(sde));
                    }
                    dirty = true;
                } else {
                    ui.sd_waiting = false;
                    if (ui.sd_timed_out) {
                        ui.sd_timed_out = false;
                        ui.last_err = ESP_OK;
                    }
                    ttf_font_cache_clear_all();
                    boot_mem("before-start");
                    esp_err_t serr;
                    if (mode == APP_BOOT_HOTSPOT)
                        serr = app_transfer_boot_start(READ_PICO_TRANSFER_MODE_AP);
                    else
                        serr = app_transfer_boot_start(READ_PICO_TRANSFER_MODE_STA);
                    ui.need_start = false;
                    ui.started_session = serr == ESP_OK;
                    ui.last_err = serr;
                    ui.ready_sent = false;
                    ui.ota_released = false;
                    app_transfer_boot_status(&ui.net);
                    boot_mem("after-start");
                    ESP_LOGI(TAG, "transfer start mode=%s result=%s sd_present=%d sd_mounted=%d",
                             app_boot_mode_name(mode), esp_err_to_name(serr),
                             (int)sdin.present, (int)sdin.mounted);
                    dirty = true;
                    if (mode == APP_BOOT_WIFI && serr == ESP_ERR_NOT_FOUND &&
                        ui.view == BOOT_VIEW_MAIN) {
                        ESP_LOGW(TAG, "wifi: no saved credentials, open provisioning");
                        ui.last_err = ESP_OK;
                        prov_enter_networks(&ui, &s_prov, now);
                    }
                }
            }
            // ---- 网络状态轮询 ----
            if (now - last_poll >= 500) {
                last_poll = now;
                if (!(ui.ota_released && ui.ota.busy)) read_pico_transfer_service_poll();
                const read_pico_transfer_status_t prev = ui.net;
                app_transfer_boot_status(&ui.net);
                if (ui.net.state != prev.state || ui.net.network_ready != prev.network_ready ||
                    ui.net.last_error != prev.last_error || ui.net.done_count != prev.done_count ||
                    ui.net.sta_count != prev.sta_count ||
                    strcmp(ui.net.url, prev.url) != 0 ||
                    strcmp(ui.net.wifi_ssid, prev.wifi_ssid) != 0 ||
                    ui.net.wifi_configured != prev.wifi_configured ||
                    strcmp(ui.net.ssid, prev.ssid) != 0) {
                    dirty = true;
                }
                if (ui.net.network_ready && !ui.ready_sent) {
                    ui.ready_sent = true;
                    app_boot_mode_ready(mode);
                    ESP_LOGI(TAG, "transfer network ready: %s", app_boot_mode_name(mode));
                    dirty = true;
                }
            }
            // ---- 配网扫描（提示页先呈现，下一拍同步扫描） ----
            if (ui.view == BOOT_VIEW_NETWORKS && s_prov.scan_pending && now >= s_prov.scan_at) {
                s_prov.scan_pending = false;
                s_prov.network_count = 0;
                s_prov.network_page = 0;
                ttf_font_cache_clear_all();
                boot_mem("before-scan");
                const esp_err_t err = read_pico_transfer_scan_wifi(s_prov.networks, &s_prov.network_count);
                s_prov.scan_error = err;
                ESP_LOGI(TAG, "wifi scan result=%s count=%u",
                         esp_err_to_name(err), (unsigned)s_prov.network_count);
                if (err != ESP_OK) {
                    s_prov.network_count = 0;
                    snprintf(s_prov.message, sizeof(s_prov.message), "%s",
                             err == ESP_ERR_NO_MEM ? "内存不足，请点下方按钮重试"
                                                   : "扫描失败，请点下方按钮重试");
                } else if (!s_prov.network_count) {
                    snprintf(s_prov.message, sizeof(s_prov.message), "未发现网络，请靠近路由器后重扫");
                } else {
                    s_prov.message[0] = 0;
                }
                boot_mem("after-scan");
                dirty = true;
            }
            // ---- OTA 状态轮询（日志与工作结束后的传输恢复） ----
            if (mode == APP_BOOT_WIFI && now - last_ota_poll >= 300) {
                last_ota_poll = now;
                pico_online_get_status(&ui.ota);
                const int st = (int)ui.ota.state;
                if (st != ui.ota_prev) {
                    ui.ota_prev = st;
                    if (st == PICO_UPDATE_AVAILABLE) {
                        ESP_LOGI(TAG, "ota: state=available version=%s", ui.ota.release.version);
                    } else if (st == PICO_UPDATE_LATEST) {
                        ESP_LOGI(TAG, "ota: state=latest");
                    } else if (st == PICO_UPDATE_READY) {
                        ESP_LOGI(TAG, "ota: state=ready");
                    } else if (st == PICO_UPDATE_FAILED) {
                        ESP_LOGI(TAG, "ota: state=failed %s", ui.ota.message);
                    }
                    dirty = true;
                }
                if (ui.ota_released && !ui.ota.busy) {
                    ui.ota_released = false;
                    ESP_LOGI(TAG, "ota: work done state=%d, restore wifi transfer", st);
                    boot_mem("after-ota");
                    if (ui.mode == APP_BOOT_WIFI) prov_restart_transfer(&ui, &s_prov, now);
                    dirty = true;
                }
            }
        }

        if (dirty || first) {
            dirty = false;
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
