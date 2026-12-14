#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""64 批 · 传输功能模式隔离（boot 标志分流 + 界面裁剪 + USB 场终审）结构牙。

判据覆盖 64A1–A6 / 64B1–B6 / 64C1–C5 / 64D1–D4 / 64E1–E2 / 64F1–F7；28 条变异各红其对应判据。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MAIN = ROOT / "main/app_main.c"
MODE = ROOT / "main/apps/app_mode.c"
MODEH = ROOT / "main/apps/app_mode.h"
BOOT = ROOT / "main/apps/app_transfer_boot.c"
BOOTH = ROOT / "main/apps/app_transfer_boot.h"
FILES = ROOT / "main/apps/app_files.c"
BOOK = ROOT / "main/apps/app_book.c"
SET = ROOT / "main/apps/app_device_settings.c"
TRANS = ROOT / "main/apps/app_transfer.c"
USB = ROOT / "main/apps/usb_storage.c"
SD = ROOT / "components/read_pico/read_pico_sd.c"
SDH = ROOT / "components/read_pico/include/read_pico_sd.h"
FONT = ROOT / "main/font/app_font_context.c"
FONTH = ROOT / "main/font/app_font_context.h"
LOOP = ROOT / "main/app/app_loop.c"
CMAKE = ROOT / "CMakeLists.txt"
DEF = ROOT / "sdkconfig.defaults"
SDK = ROOT / "sdkconfig"
TRANSFER = ROOT / "components/read_pico_transfer/read_pico_transfer.c"
OTA = ROOT / "main/ota_online.c"
LQ = ROOT / "components/epdiy/src/output_common/line_queue.c"
RENDER = ROOT / "components/epdiy/src/render.c"
HIGHLEVEL = ROOT / "components/epdiy/src/highlevel.c"
RENDER_LCD = ROOT / "components/epdiy/src/output_lcd/render_lcd.c"

results = []


def check(cid, desc, cond):
    results.append((cid, desc, bool(cond)))


def body(text, start, end=None):
    i = text.find(start)
    if i < 0:
        return ""
    if end is None:
        return text[i:]
    j = text.find(end, i + len(start))
    return text[i:j if j >= 0 else len(text)]


def load():
    main_dir = ROOT / "main"
    wifi_init = []
    for p in main_dir.rglob("*.c"):
        txt = p.read_text(encoding="utf-8", errors="ignore")
        if re.search(r"esp_wifi_init\s*\(", txt):
            wifi_init.append(str(p.relative_to(ROOT)))
    return {
        "main": MAIN.read_text(encoding="utf-8"),
        "mode": MODE.read_text(encoding="utf-8"),
        "modeh": MODEH.read_text(encoding="utf-8"),
        "boot": BOOT.read_text(encoding="utf-8"),
        "booth": BOOTH.read_text(encoding="utf-8"),
        "files": FILES.read_text(encoding="utf-8"),
        "book": BOOK.read_text(encoding="utf-8"),
        "set": SET.read_text(encoding="utf-8"),
        "trans": TRANS.read_text(encoding="utf-8"),
        "usb": USB.read_text(encoding="utf-8"),
        "sd": SD.read_text(encoding="utf-8"),
        "sdh": SDH.read_text(encoding="utf-8"),
        "font": FONT.read_text(encoding="utf-8"),
        "fonth": FONTH.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
        "def": DEF.read_text(encoding="utf-8"),
        "sdk": SDK.read_text(encoding="utf-8") if SDK.exists() else "",
        "transfer": TRANSFER.read_text(encoding="utf-8"),
        "ota": OTA.read_text(encoding="utf-8"),
        "lq": LQ.read_text(encoding="utf-8"),
        "render": RENDER.read_text(encoding="utf-8"),
        "highlevel": HIGHLEVEL.read_text(encoding="utf-8"),
        "render_lcd": RENDER_LCD.read_text(encoding="utf-8"),
        "wifi_init": wifi_init,
    }


def run_all(d):
    main, mode, modeh = d["main"], d["mode"], d["modeh"]
    boot, booth = d["boot"], d["booth"]
    files, book, st = d["files"], d["book"], d["set"]
    trans, usb = d["trans"], d["usb"]
    sd, sdh = d["sd"], d["sdh"]
    font, fonth = d["font"], d["fonth"]
    loop, cmake, sdkdef, sdk = d["loop"], d["cmake"], d["def"], d["sdk"]
    transfer, ota = d["transfer"], d["ota"]
    lq, render, highlevel, render_lcd = d["lq"], d["render"], d["highlevel"], d["render_lcd"]

    branch = body(main, "const app_boot_mode_t boot_mode", "const esp_reset_reason_t reset")
    files_gest = body(files, "static app_redraw_t on_gesture", "static app_redraw_t on_key")
    book_gest = body(book, "static app_redraw_t gesture_event", "// 26.11.3：感应区")
    leave = body(boot, "static void leave_mode", "void app_transfer_boot_run")
    begin = body(mode, "app_boot_mode_t app_boot_mode_begin", "bool app_boot_mode_set")
    setfn = body(mode, "bool app_boot_mode_set", "bool app_boot_mode_clear")
    clrfn = body(mode, "bool app_boot_mode_clear", "static EpdRect confirm_rect")
    ready = body(mode, "void app_boot_mode_ready", "// 64")
    deferred = body(sd, "static void probe_fill_space_deferred", "static void sd_probe_task")
    import_act = body(book, "    if (s_view == IMPORT) {\n        if (y < 160 && x < 120)", "    if (s_view == TOC) {")
    draw_import = body(book, "static void draw_import", "static void draw_batch_confirmation")
    boot_draw = body(boot, "static void draw_boot_page", "static void leave_mode")
    boot_run = body(boot, "void app_transfer_boot_run", None)
    upgrade_draw = body(st, "if (s_page == SETTINGS_UPGRADE) {", "if (s_page == SETTINGS_CONFIG) {")
    time_draw = body(st, "if (s_page == SETTINGS_TIME) {", "if (s_page == SETTINGS_AUTO_LOCK) {")
    conn_rows = body(st, "const char *connection_labels[]", "setting_group(fb,SETTINGS_WIRELESS_Y-49")
    row_dispatch = body(st, "if (y>=SETTINGS_WIRELESS_Y", "if(y>=SETTINGS_DISPLAY_Y")
    usb_start = body(usb, "esp_err_t usb_storage_start(void) {", "esp_err_t usb_storage_stop(void) {")

    # ---- A1：六个重启入口统一弹模态确认框（两按钮）→ 写标志 → 成功才重启 ----
    confirm_draw = body(mode, "void app_boot_confirm_draw", "int app_boot_confirm_hit")
    confirm_hit = body(mode, "int app_boot_confirm_hit", "void app_boot_mode_ready")
    files_gest_top = body(files, "static app_redraw_t on_gesture", "if (s_view == FILE_VIEW_ACTIONS) return action_gesture")
    book_gest_top = body(book, "static app_redraw_t gesture_event", "// 框选态独占输入")
    files_render = body(files, "static void render(app_ctx_t *ctx, uint8_t *fb) {", "static void on_enter")
    check("64A1", "六个重启入口必弹模态确认框（模式文案 + 取消/确认重启两按钮）；取消不写不重启，确认写标志成功才重启；日志 mode flag: set",
          "void app_boot_confirm_draw(uint8_t *fb, app_boot_mode_t mode);" in modeh and
          "int app_boot_confirm_hit(uint16_t x, uint16_t y);" in modeh and
          "EpdRect panel = {54, 396, 576, 330};" in confirm_draw and
          '"即将重启进入 %s"' in confirm_draw and
          '"USB 读卡模式"' in confirm_draw and '"热点传书模式"' in confirm_draw and
          '"WiFi 传输 / OTA 升级模式"' in confirm_draw and
          'ui_draw_button(fb, confirm_rect(0), "取消", false);' in confirm_draw and
          'ui_draw_button(fb, confirm_rect(1), "确认重启", true);' in confirm_draw and
          "if (ui_rect_hit(confirm_rect(0), x, y)) return 0;" in confirm_hit and
          "if (ui_rect_hit(confirm_rect(1), x, y)) return 1;" in confirm_hit and
          "return -1;" in confirm_hit and
          "app_boot_confirm_draw(fb, s_boot_confirm)" in files_render and
          "ui_nav_draw(fb, 1);\n    if (s_boot_confirm != APP_BOOT_NORMAL) app_boot_confirm_draw(fb, s_boot_confirm);" in book and
          files_gest_top[files_gest_top.find("{"):].startswith("{\n    if (s_boot_confirm != APP_BOOT_NORMAL) {") and
          book_gest_top[book_gest_top.find("{"):].startswith("{\n    if (s_boot_confirm != APP_BOOT_NORMAL) {") and
          "if (hit == 0) { s_boot_confirm = APP_BOOT_NORMAL; return APP_REDRAW_PAGE; }" in files_gest_top and
          "if (hit == 0) { s_boot_confirm = APP_BOOT_NORMAL; s_message[0] = 0; return APP_REDRAW_PAGE; }" in book_gest_top and
          files_gest_top.find("if (hit == 0)") < files_gest_top.find("if (hit == 1)") <
          files_gest_top.find("app_boot_mode_set(s_boot_confirm)") < files_gest_top.find("esp_restart();") and
          book_gest_top.find("if (hit == 0)") < book_gest_top.find("if (hit == 1)") <
          book_gest_top.find("app_boot_mode_set(s_boot_confirm)") < book_gest_top.find("esp_restart();") and
          "s_message" not in body(files, "for (int i = 0; !long_press && i < 3; ++i)", "if (ev->y0 >= 520") and
          "s_boot_confirm != APP_BOOT_NORMAL) {\n        s_boot_confirm = APP_BOOT_NORMAL;\n        s_message[0] = 0;\n        return APP_REDRAW_PAGE;\n    }" in body(book, "static app_redraw_t on_key(app_ctx_t* ctx, int key) {", "if (boxsel_active()) {") and
          "if (s_boot_confirm != APP_BOOT_NORMAL) return APP_REDRAW_NONE;" in body(book, "static app_redraw_t dual_gesture_event", "// 双指在框选态") and
          "s_boot_confirm = APP_BOOT_NORMAL;" in body(files, "static void on_media_lost", "static void on_media_ready") and
          '"mode flag: set %s"' in mode and "失败" in files_gest and "失败" in book_gest)

    # ---- A2：app_main 最早分流 + USB 场跳过 reserve ----
    check("64A2", "app_main 最早读 boot 标志：USB 场不预占 DMA、WiFi/热点/正常场保留；传输分支走白名单",
          "const app_boot_mode_t boot_mode = app_boot_mode_begin();" in main and
          "if (boot_mode != APP_BOOT_USB) read_pico_sd_reserve_dma();" in main and
          main.count("read_pico_sd_reserve_dma();") == 1 and
          main.find("nvs_flash_init()") < main.find("app_boot_mode_begin()") <
          main.find("read_pico_sd_reserve_dma();") < main.find("read_pico_init(&hw)") and
          "if (boot_mode != APP_BOOT_NORMAL) {" in main and
          "read_pico_sd_set_transfer_mode(true);" in branch and
          "read_pico_transfer_set_rf_blocked(false);" in branch and
          "app_transfer_boot_run(&thl, tfb, thw.touch, boot_mode);" in branch and
          "app_font_activate_system" not in branch and
          "app_loop_run" not in branch and "push_sink_init" not in branch and
          "pico_boot_take_resume" not in branch and "book_cover_jobs" not in branch and
          "ble_pt_sync" not in branch and "nimble" not in branch and
          "esp_bt_controller" not in branch)

    # ---- A3：显式退出清标志重启 ----
    check("64A3", "传输页「重启返回阅读」：停会话 → 清标志提交 → 重启；无换场互跳",
          '"重启返回阅读"' in boot_draw and
          "if (on_exit) leave_mode(mode);" in boot_run and
          '"transfer mode exit: %s"' in leave and
          "usb_storage_stop()" in leave and "app_transfer_boot_stop()" in leave and
          "app_boot_mode_clear();" in leave and
          leave.find("app_boot_mode_clear();") < leave.find("esp_restart();") and
          "app_boot_mode_set" not in boot and
          "nvs_erase_key(h, KEY_MODE)" in clrfn and
          '"mode flag: clear"' in clrfn)

    # ---- A4：逃生阀与提交语义 ----
    check("64A4", "进场计数：>=2 只清标志留计数(forced clear count=2)；否则 +1 提交；set/ready 计数清零且 set 先提交再打日志",
          "nvs_get_u8(h, KEY_MODE" in begin and "nvs_get_u8(h, KEY_COUNT" in begin and
          "if (count >= 2) {" in begin and
          "nvs_erase_key(h, KEY_MODE)" in begin and
          '"mode forced clear (count=2)"' in begin and
          "nvs_set_u8(h, KEY_COUNT, next)" in begin and "nvs_commit(h)" in begin and
          begin.find("nvs_commit(h)") < begin.find('"boot mode: transfer(%s)"') and
          "nvs_set_u8(h, KEY_COUNT, 0)" in setfn and "nvs_commit(h)" in setfn and
          setfn.find("nvs_commit(h)") < setfn.find('"mode flag: set %s"') and
          "nvs_set_u8(h, KEY_COUNT, 0)" in ready and "nvs_commit(h)" in ready and
          '"mode ready: %s"' in ready)

    # ---- A5：三段式内存行到传输场入口 ----
    check("64A5", "mem[transfer-<name>] 三段式内存行（internal free/largest + dma largest）",
          '"mem[transfer-%s]: internal free=%u largest=%u dma largest=%u"' in branch and
          "heap_caps_get_free_size(MALLOC_CAP_INTERNAL)" in branch and
          "heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)" in branch and
          "heap_caps_get_largest_free_block(MALLOC_CAP_DMA)" in branch and
          "app_boot_mode_name(boot_mode)" in branch)

    # ---- A6：自动扫卡禁用 + 无 BT controller ----
    check("64A6", "传输场禁用空闲 space scan 且无 esp_bt_controller 初始化",
          "void read_pico_sd_set_transfer_mode(bool on);" in sdh and
          "static volatile bool s_transfer_mode;" in sd and
          "if (s_transfer_mode) return;" in deferred and
          deferred.find("if (s_transfer_mode) return;") < deferred.find('"space scan:') and
          "s_transfer_mode = on;" in sd and "s_space_hold = true;" in sd and
          "esp_bt_controller" not in branch and "esp_bt_controller" not in boot and
          "esp_bt_controller" not in mode)

    # ---- B1：文件管理页三按钮统一确认重启；WiFi 文案改名 ----
    files_click = body(files, "for (int i = 0; !long_press && i < 3; ++i)", "if (ev->y0 >= 520")
    check("64B1", "文件管理页三卡：WiFi 传输 / OTA 升级；点击只进确认态，原地起栈删除",
          '"WiFi 传输 / OTA 升级"' in files and
          "static const char *const methods[] = {\"WiFi 传输 / OTA 升级\"" in files and
          "s_boot_confirm = i == 0 ? APP_BOOT_WIFI : i == 1 ? APP_BOOT_HOTSPOT : APP_BOOT_USB;" in files_click and
          "app_transfer_request_wifi_upload()" not in files_click and
          "app_transfer_request_hotspot_start()" not in files_click and
          "app_transfer_request_usb_start()" not in files_click and
          "request_app = &app_transfer" not in files_click)

    # ---- B2：系统升级页移除联网 OTA 卡片与检查更新，TF 卡升级保留 ----
    check("64B2", "升级页联网 OTA 卡片与检查更新清零；TF 卡升级卡/按钮/官网提示原样在位",
          '"联网 OTA"' not in st and '"检查更新"' not in st and
          "settings_card(fb, (EpdRect){36, 356, 612, 278}" not in st and
          '"TF 卡升级"' in upgrade_draw and
          "settings_card(fb, (EpdRect){36, 662, 612, 262}" in upgrade_draw and
          '"安装 TF 卡升级包"' in upgrade_draw and '"重新检查 TF 卡"' in upgrade_draw and
          '"首次安装或修复，请通过官网完整刷机"' in upgrade_draw)

    # ---- B3：传输三场页面 + builtin 字体 + 缺字 ? 占位 + 面板白名单 ----
    check("64B3", "传输页固定 builtin、缺字 ? 占位并打 transfer font 行；三场页面与返回按钮齐；面板驱动仍在",
          "app_font_activate_builtin();" in boot_run and
          "app_font_activate_system" not in boot and
          "ttf_codepoint_covered(cp)" in boot and "out[o++] = '?';" in boot and
          '"transfer font: missing U+%04X"' in boot and
          "ui->mode == APP_BOOT_USB ? \"USB 读卡\"" in boot_draw and
          "ui->mode == APP_BOOT_HOTSPOT ? \"热点传书\"" in boot_draw and
          '"WiFi 传输 / OTA 升级"' in boot_draw and
          "READ_PICO_TRANSFER_PASSWORD" in boot_draw and
          "检查 OTA 更新" in boot_draw and
          '"重启返回阅读"' in boot_draw and
          "read_pico_init(&thw)" in branch and "epd_poweron();" in branch and
          "epd_clear();" in branch and "update_display_from_white(&thl);" in branch and
          "ui_draw_full_image" in branch)

    # ---- B4：设置页连接与时间只留蓝牙/日期时间 ----
    check("64B4", "设置页连接组仅蓝牙/日期与时间；WiFi 行及子页、飞行模式行、时间页 WiFi 对时项移除；手动设置保留",
          "#define SETTINGS_WIRELESS_ROWS 2" in st and
          'const char *connection_labels[]={"蓝牙","日期与时间"};' in st and
          '"WiFi"' not in conn_rows and '"飞行模式"' not in conn_rows and
          "SETTINGS_WIFI" not in st and
          "flight_mode_toggle()" not in row_dispatch and
          '"通过 WiFi 对时"' not in st and '"立即同步"' not in st and
          '"自动同步"' not in st and
          'row(fb, 407, "手动设置"' in time_draw and
          '"蓝牙"' in conn_rows and '"日期与时间"' in conn_rows)

    # ---- B5：导入页三传书入口挂 64A1，浏览 TF 卡不动 ----
    check("64B5", "导入页 WiFi 文案与文件页一致；三传书入口写标志确认；浏览 TF 卡仍进 app_files；页底提示保留",
          '"WiFi 传输 / OTA 升级"' in draw_import and
          '"浏览 TF 卡"' in draw_import and
          '"图书放入 TF 卡的 books 文件夹后会自动出现在书架。"' in draw_import and
          "extern const app_desc_t app_files;" in import_act and
          "ctx->request_app = &app_files;" in import_act and
          "s_boot_confirm = i == 1 ? APP_BOOT_WIFI : i == 2 ? APP_BOOT_HOTSPOT : APP_BOOT_USB;" in import_act and
          "if (i == 0) {\n                extern const app_desc_t app_files;\n                ctx->request_app = &app_files;\n                return APP_REDRAW_NONE;\n            }" in import_act and
          "s_boot_confirm" not in body(import_act, "if (i == 0) {", "s_boot_confirm = i == 1") and
          "esp_restart" not in body(import_act, "if (i == 0) {", "s_boot_confirm = i == 1") and
          "app_transfer_request_wifi_upload()" not in import_act and
          "app_transfer_request_hotspot_start()" not in import_act and
          "app_transfer_request_usb_start()" not in import_act and
          "app_boot_confirm_draw(fb, s_boot_confirm)" in draw_import and
          "app_boot_confirm_hit" in book_gest)

    # ---- B6：界面清点恒绿项 ----
    check("64B6", "界面清点：TF 升级/蓝牙/日期时间在位，自动同步清零，阅读系统 esp_wifi_init 零调用点，need 断言在位",
          '"TF 卡升级"' in st and '"首次安装或修复，请通过官网完整刷机"' in st and
          '"蓝牙"' in st and '"日期与时间"' in st and
          '"自动同步"' not in st and
          d["wifi_init"] == [] and
          "#if CONFIG_TINYUSB_MSC_BUFSIZE != 4096" in usb and '#error' in usb)

    # ---- C1：USB 场终审 ----
    check("64C1", "MSC_BUFSIZE 两处 4096 + 编译期断言 + MSC_OBJ_META 48/NEED 公式/日志；USB 场复用 usb_storage 七步并 mode ready: usb",
          "CONFIG_TINYUSB_MSC_BUFSIZE=4096" in sdkdef and
          (not sdk or "CONFIG_TINYUSB_MSC_BUFSIZE=4096" in sdk) and
          "#if CONFIG_TINYUSB_MSC_BUFSIZE != 4096" in usb and
          '"CONFIG_TINYUSB_MSC_BUFSIZE must be 4096' in usb and
          "#define MSC_OBJ_META 48" in usb and
          "#define MSC_OBJ_SIZE (CONFIG_TINYUSB_MSC_BUFSIZE + MSC_OBJ_META)" in usb and
          "#define MSC_OBJ_NEED (MSC_OBJ_SIZE)" in usb and
          '"msc obj sizeof=%u need=%u"' in usb and
          all(('usb_step("%s"' % s) in usb_start for s in (
              "sdmmc_host_init", "sdmmc_host_init_slot", "card_alloc",
              "sdmmc_card_init", "msc_driver", "msc_storage", "tusb_install")) and
          "usb_storage_start()" in boot_run and "usb_storage_stop()" in leave and
          "tinyusb_msc_new_storage" not in boot and "sdmmc_host_init" not in boot and
          boot_run.find("usb_storage_start()") < boot_run.find("app_boot_mode_ready(APP_BOOT_USB)") and
          "usb_storage_connected()" in boot_run)

    # ---- C2：WiFi 场 ----
    check("64C2", "WiFi 场复用 NVS 配网（STA 不重输密码）、书源落 books、OTA 两态日志、网络就绪 mode ready",
          "READ_PICO_TRANSFER_MODE_STA" in boot_run and
          "app_transfer_boot_start(READ_PICO_TRANSFER_MODE_STA)" in boot_run and
          "book_store_upload_root(&s_root)" in trans and
          "read_pico_transfer_start(&cfg)" in trans and
          "read_pico_transfer_service_poll();" in boot_run and
          "if (ui.net.network_ready && !ui.ready_sent)" in boot_run and
          "app_boot_mode_ready(mode);" in boot_run and
          '"ota: state=available version=%s"' in boot_run and
          '"ota: state=latest"' in boot_run and
          "pico_online_check()" in boot_run and "pico_online_download()" in boot_run and
          '"ota: button state=%d result=%s"' in boot_run and
          "密码输入" not in boot)

    # ---- C3：热点场 ----
    check("64C3", "热点场以 AP 启动，页面显示热点名/口令/地址",
          "READ_PICO_TRANSFER_MODE_AP" in boot_run and
          "app_transfer_boot_start(READ_PICO_TRANSFER_MODE_AP)" in boot_run and
          "ui->net.ssid" in boot_draw and
          '"热点口令：" READ_PICO_TRANSFER_PASSWORD' in boot_draw and
          "ui->net.url" in boot_draw and
          "sanitize_label(ui->net.ssid" in boot_draw)

    # ---- C4：传输模式无 NimBLE/controller ----
    check("64C4", "传输分支与传输页无 NimBLE host / ble_pt 启动；阅读系统蓝牙常驻路径未动",
          "nimble" not in boot and "nimble" not in branch and
          "ble_pt_" not in boot and "ble_pt_sync" not in branch and
          "push_sink_init" not in boot and "push_sink_init" not in branch and
          "ble_pt_sync((app_settings_ble_turner()" in loop)

    # ---- C5：每场退出重启回阅读 ----
    check("64C5", "三场共用 leave_mode 清标志重启，模式内无换场互跳",
          "leave_mode(mode)" in boot_run and
          "APP_BOOT_WIFI" not in leave and "APP_BOOT_HOTSPOT" not in leave and
          "esp_restart();" in leave and
          "void app_transfer_boot_run" in boot and not re.search(r"app_boot_mode_set", boot))

    # ---- D1：62c 回归结构保留 ----
    check("64D1", "62c 预占/让渡/挂起代码保留，bootbb dma floor 仅记录不设门槛",
          "bool read_pico_sd_release_dma(void);" in sdh and
          "bool read_pico_sd_restore_dma(void);" in sdh and
          "void read_pico_sd_reserve_dma(void) {" in sd and
          "bool read_pico_sd_release_dma(void) {" in sd and
          "bool read_pico_sd_restore_dma(void) {" in sd and
          "book_cover_jobs_usb_hold(true);" in usb_start and
          "dma floor: largest=%u B" in (ROOT / "components/pico_heapdiag/pico_bootbb.c").read_text(encoding="utf-8") and
          "dma floor >= 8192" not in main and "dma_largest >= 8192" not in main)

    # ---- D2：63c 正文缺字回退回归 ----
    check("64D2", "63c 正文 fallback 链路在位（face_pick + font fallback glyphs=N (page)）",
          "static face_pick_t face_pick(uint32_t codepoint)" in (ROOT / "main/font/ttf_font.c").read_text(encoding="utf-8") and
          '"ttf_font: font fallback glyphs=%u (page)"' in book)

    # ---- D3：TF 卡升级路径未波及 ----
    check("64D3", "TF 卡升级路径（inspect/install/确认框）未被改动",
          "pico_ota_inspect(pico_ota_resolve_path(), &s_local_update)" in st and
          "pico_ota_install(pico_ota_resolve_path(), s_upgrade_notice" in st and
          's_local_pending = true;' in st and
          '"首次安装或修复，请通过官网完整刷机"' in st)

    # ---- D4：63c 代码保留 + USB 复用 ----
    check("64D4", "63c 让渡/诊断/挂起保留且 USB 场复用 usb_storage.c，不复制第二套 MSC 步骤",
          "static void usb_mem(const char* where)" in usb and
          "static esp_err_t usb_step(const char* name" in usb and
          "usb_mem(\"usb-entry\");" in usb_start and
          "read_pico_sd_release_dma();" in usb_start and
          "read_pico_sd_restore_dma();" in usb and
          "void book_cover_jobs_usb_hold(bool on)" in (ROOT / "main/book/book_cover_jobs.c").read_text(encoding="utf-8") and
          "tinyusb_driver_install" not in boot and "tinyusb_msc_install_driver" not in boot and
          "usb_storage_start()" in boot_run)

    # ---- F：64 批上机回归修复（热点/SD/配网/内存/OTA/退出） ----
    check("64F1", "热点/传书启动等 SD 挂载，失败干净收尾并可重试",
          "read_pico_sd_get_info(&sdin)" in boot and
          "read_pico_sd_remount();" in boot and
          "ESP_ERR_TIMEOUT" in boot and
          "sd wait timeout:" in boot and
          'ui->last_err == ESP_ERR_TIMEOUT)' in boot and
          "热点传书启动失败" in boot and
          "重试启动热点" in boot and
          "transfer mode start fail mode=%d root_err=%s result=%s" in trans and
          "read_pico_transfer_stop();" in body(trans, "esp_err_t app_transfer_boot_start", "void app_transfer_boot_stop"))

    check("64F2", "配网 UI：扫描/选网/密码/保存 NVS/遗忘/重连与失败重试",
          "read_pico_transfer_get_saved_wifi(" in boot and
          "read_pico_transfer_scan_wifi(s_prov.networks" in boot and
          "read_pico_transfer_save_wifi(" in boot and
          "read_pico_transfer_forget_wifi(" in boot and
          "ui_keyboard_begin(&p->password_input, true);" in boot and
          "BOOT_VIEW_NETWORKS" in boot and "BOOT_VIEW_PASSWORD" in boot and
          "配置网络" in boot and "重试连接" in boot and "重新连接" in boot and
          "扫描失败，请点下方按钮重试" in boot and "保存失败，输入已保留，请重试" in boot)

    check("64F3", "传书启动逐阶段 step 与 wifi step 日志、失败汇总日志",
          'transfer_mem_log("start-entry")' in transfer and
          'transfer_mem_log("start-before-wifi-start")' in transfer and
          'transfer_mem_log("start-ok")' in transfer and
          'wifi step=init' in transfer and 'wifi step=set_mode' in transfer and
          'wifi step=set_config' in transfer and 'wifi step=start' in transfer and
          "start fail step=%s" in transfer and
          "wifi connect step=connect" in transfer and
          "WIFI_EVENT_AP_START" in transfer and "WIFI_EVENT_STA_START" in transfer and
          'mem[%s]: internal free=%u largest=%u dma largest=%u' in transfer)

    check("64F4", "内部堆碎片治理：epdiy 行队列指针数组精确申请，行缓冲/LUT/脏行迁 PSRAM",
          "sizeof(*queue.bufs)" in lq and
          "MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT" in lq and
          "heap_caps_free(queue->bufs)" in lq and
          "queue.bufs = calloc(queue.size, elem_buf_size)" not in lq and
          "MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT" in render and
          "MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT" in highlevel and
          "MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT" in render_lcd and
          "esp_heap_caps.h" in render_lcd)

    check("64F5", "OTA 内存文案与门槛日志，先停传书会话释放连续内部块",
          "请退出传书后重试" not in ota and
          ota.count("连续内部内存不足，请重试") >= 3 and
          'log_ota_mem("worker-online")' in ota and
          'log_ota_mem("worker-gate")' in ota and
          'log_ota_mem("start-gate")' in ota and
          "ota_released" in boot and "prov_restart_transfer" in boot and
          'boot_mem("before-ota")' in boot and 'boot_mem("after-ota")' in boot)

    check("64F6", "退出重启前等探测收尾并卸载 FAT，避免 SD 挂载中间态",
          "read_pico_sd_get_info(&info) != ESP_ERR_NOT_FINISHED" in leave and
          "read_pico_sd_sync();" in leave and
          "transfer mode exit: sd present=%d mounted=%d sync=%s" in leave and
          leave.find("read_pico_sd_sync();") < leave.find("esp_restart();"))

    check("64F7", "传输页逐阶段 mem 日志覆盖启动/扫描/OTA/退出",
          'boot_mem("boot-entry")' in boot and 'boot_mem("after-font")' in boot and
          'boot_mem("before-start")' in boot and 'boot_mem("after-start")' in boot and
          'boot_mem("before-scan")' in boot and 'boot_mem("after-scan")' in boot and
          'boot_mem("before-ota")' in boot and 'boot_mem("exit-before-stop")' in boot and
          'mem[transfer-%s]: internal free=%u largest=%u dma largest=%u' in boot)

    # ---- E：版本与身份码 ----
    check("64E1", "版本 probe64（fw_tag 注释跟进 26 → 146）",
          re.search(r'-probe64"\)', cmake) is not None and
          "probe64" in loop and "26" in loop and "146" in loop)
    m = re.search(r'set\(PROJECT_VER "0\.3\.9-pico(\d+)\.(\d+)\.(\d+)-probe\w*"\)', cmake)
    tag = (int(m.group(2)) * 10 + int(m.group(3))) if m else -1
    check("64E2", "身份码 146（12*10+26），不撞 131–145", tag == 146)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", choices=[
        "flag-skip", "reserve-usb", "no-exit", "flag-lost", "flag-loop",
        "entry-inplace", "ota-remnant", "page-missing", "scan-on",
        "font-missing", "panel-off", "wifi-row-remnant", "airmode-remnant",
        "import-inplace", "tf-browse-touch", "ble-on", "bt-ctrl-on",
        "bufsize-keep", "need-hardcode", "ver-stale", "id-collide",
        "sd-no-wait", "fail-dirty", "prov-missing", "memlog-off",
        "lq-internal", "ota-oldtext", "exit-nosync",
    ])
    args = ap.parse_args()
    d = load()
    if args.mutate:
        m = {
            "flag-skip": ("main", "    if (boot_mode != APP_BOOT_NORMAL) {\n", "    if (false) {\n"),
            "reserve-usb": ("main", "    if (boot_mode != APP_BOOT_USB) read_pico_sd_reserve_dma();\n",
                            "    read_pico_sd_reserve_dma();\n"),
            "no-exit": ("boot", "    app_boot_mode_clear();\n", ""),
            "flag-lost": ("mode",
                          "    if (err == ESP_OK) err = nvs_set_u8(h, KEY_COUNT, 0);\n"
                          "    if (err == ESP_OK) err = nvs_commit(h);\n",
                          "    if (err == ESP_OK) err = nvs_set_u8(h, KEY_COUNT, 0);\n"),
            "flag-loop": ("mode", "    if (count >= 2) {\n", "    if (false) {\n"),
            "entry-inplace": ("files",
                              "        s_boot_confirm = i == 0 ? APP_BOOT_WIFI : i == 1 ? APP_BOOT_HOTSPOT : APP_BOOT_USB;\n"
                              "        return APP_REDRAW_PAGE;\n",
                              "        if (i == 0) app_transfer_request_wifi_upload();\n"
                              "        else if (i == 1) app_transfer_request_hotspot_start();\n"
                              "        else app_transfer_request_usb_start();\n"
                              "        return APP_REDRAW_NONE;\n"),
            "ota-remnant": ("set",
                            "            settings_card(fb, (EpdRect){36, 662, 612, 262}, 22, UI_GRAY_WHITE, 0x70);",
                            "            ui_text(fb, 60, 383, 29, \"联网 OTA\", EPD_DRAW_ALIGN_LEFT, false);\n"
                            "            settings_card(fb, (EpdRect){36, 662, 612, 262}, 22, UI_GRAY_WHITE, 0x70);"),
            "page-missing": ("boot",
                             "    const char *title = ui->mode == APP_BOOT_USB ? \"USB 读卡\" :\n"
                             "                        ui->mode == APP_BOOT_HOTSPOT ? \"热点传书\" : \"WiFi 传输 / OTA 升级\";",
                             "    const char *title = \"WiFi 传输 / OTA 升级\";"),
            "scan-on": ("sd", "    if (s_transfer_mode) return;\n", ""),
            "font-missing": ("boot", "            out[o++] = '?';", "            out[o++] = ' ';"),
            "panel-off": ("main",
                          "        EpdiyHighlevelState thl = thw.hl;\n"
                          "        uint8_t* tfb = thw.framebuffer;\n"
                          "        epd_poweron();\n",
                          "        EpdiyHighlevelState thl = thw.hl;\n"
                          "        uint8_t* tfb = thw.framebuffer;\n"),
            "wifi-row-remnant": ("set", 'const char *connection_labels[]={"蓝牙","日期与时间"};',
                                 'const char *connection_labels[]={"WiFi","蓝牙","日期与时间"};'),
            "airmode-remnant": ("set", 'const char *connection_labels[]={"蓝牙","日期与时间"};',
                                'const char *connection_labels[]={"蓝牙","飞行模式","日期与时间"};'),
            "import-inplace": ("book",
                               "            s_boot_confirm = i == 1 ? APP_BOOT_WIFI : i == 2 ? APP_BOOT_HOTSPOT : APP_BOOT_USB;\n"
                               "            return APP_REDRAW_PAGE;\n",
                               "            extern const app_desc_t app_transfer;\n"
                               "            if (i == 1) app_transfer_request_wifi_upload();\n"
                               "            else if (i == 2) app_transfer_request_hotspot_start();\n"
                               "            else app_transfer_request_usb_start();\n"
                               "            ctx->request_app = &app_transfer;\n"
                               "            return APP_REDRAW_NONE;\n"),
            "tf-browse-touch": ("book",
                                "            if (i == 0) {\n"
                                "                extern const app_desc_t app_files;\n"
                                "                ctx->request_app = &app_files;\n"
                                "                return APP_REDRAW_NONE;\n"
                                "            }\n",
                                "            if (i == 0) { s_boot_confirm = APP_BOOT_WIFI; return APP_REDRAW_PAGE; }\n"),
            "ble-on": ("boot", "    app_font_activate_builtin();\n",
                       "    app_font_activate_builtin();\n    nimble_port_init();\n"),
            "bt-ctrl-on": ("boot", "    app_font_activate_builtin();\n",
                           "    app_font_activate_builtin();\n    esp_bt_controller_init(NULL);\n"),
            "bufsize-keep": ("def", "CONFIG_TINYUSB_MSC_BUFSIZE=4096", "CONFIG_TINYUSB_MSC_BUFSIZE=8192"),
            "need-hardcode": ("usb", "#define MSC_OBJ_NEED (MSC_OBJ_SIZE)", "#define MSC_OBJ_NEED 8240"),
            "ver-stale": ("cmake", 'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe63")'),
            "id-collide": ("cmake", 'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                           'set(PROJECT_VER "0.3.9-pico26.12.25-probe64")'),
            "sd-no-wait": ("boot", "                        (void)read_pico_sd_remount();\n",
                           ""),
            "fail-dirty": ("trans", "        read_pico_transfer_stop();\n    }\n    s_start_pending = false;\n",
                           "    }\n    s_start_pending = false;\n"),
            "prov-missing": ("boot",
                             "            ui_keyboard_begin(&p->password_input, true);\n",
                             ""),
            "memlog-off": ("transfer",
                           '    ESP_LOGI("transfer", "mem[%s]: internal free=%u largest=%u dma largest=%u",',
                           '    ESP_LOGI("transfer", "mem-off[%s]: %u %u %u",'),
            "lq-internal": ("lq",
                            "        queue.bufs[i] = heap_caps_aligned_alloc(16, elem_buf_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);\n",
                            "        queue.bufs[i] = heap_caps_aligned_alloc(16, elem_buf_size, MALLOC_CAP_INTERNAL);\n"),
            "ota-oldtext": ("ota", 'state_mem_failed("连续内部内存不足，请重试"); goto failed;',
                            'state_mem_failed("请退出传书后重试"); goto failed;'),
            "exit-nosync": ("boot", "        const esp_err_t serr = read_pico_sd_sync();\n",
                            "        const esp_err_t serr = ESP_OK;\n"),
        }
        k, old, new = m[args.mutate]
        n = d[k].count(old)
        if n != 1:
            print("MUTATION TARGET %s: %d hits (need exactly 1)" % (args.mutate, n))
            return 2
        d[k] = d[k].replace(old, new, 1)

    run_all(d)
    for cid, desc, ok in results:
        print(("%s %s %s" % ("PASS" if ok else "FAIL", cid, desc)))
    bad = [r for r in results if not r[2]]
    print("\nJUDGEMENT: 64 %d checks, %d failed%s" %
          (len(results), len(bad), "" if not bad else " -> " + ", ".join(r[0] for r in bad)))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
