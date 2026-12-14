/*
 * SPDX-License-Identifier: Apache-2.0
 * 64：单功能传输模式（boot 标志分流后的三场页面 + 重启返回阅读）。
 * 页面固定 builtin.ttf；只跑面板/电源/输入/存储/传输栈，不加载阅读业务、BT 栈。
 */
#pragma once

#include <stdint.h>
#include "app_mode.h"
#include "cst836u.h"
#include "epd_highlevel.h"
#include "read_pico_transfer.h"

/// 传输模式主循环。不返回（退出走 esp_restart）。
void app_transfer_boot_run(EpdiyHighlevelState *hl, uint8_t *fb, cst836u_handle_t tp, app_boot_mode_t mode);

/// 复用 app_transfer.c 的书源注入与回调启动 WiFi/热点会话。
esp_err_t app_transfer_boot_start(read_pico_transfer_mode_t mode);
void app_transfer_boot_stop(void);
void app_transfer_boot_status(read_pico_transfer_status_t *out);
