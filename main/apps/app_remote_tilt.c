/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * 中文：37 批 —— 体感采集任务实现（唯一碰硬件的一层）。
 *
 * 采样 25 Hz：read_pico_accel_read 给出**设备坐标**的 mg（芯片轴到设备轴的转置
 * 在 read_pico_init.c 里做，本文件不再翻一次——翻两次等于没翻，35 批方向事故的
 * 近亲）。判定交给 rm_tilt_logic.h，本文件只负责上电/配置/节拍/回调/下电。
 *
 * 电源纪律：关 → 删任务 → sc7a20h_power_down（经 read_pico_sensor_sleep）。
 * 不留在「任务停了但传感器还在 25 Hz 空转」的状态：那是电流表一测就露的账。
 */

#include "app_remote_tilt.h"

#include <stddef.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "read_pico_init.h"
#include "settings.h"

#include "rm_tilt_logic.h"

#define TAG "app_remote_tilt"

/// 采样任务栈：一次 I2C 读（6 B + 寄存器地址）+ 浮点 atan2/sqrt，3 KB 有余。
#define RM_TILT_STACK 3072
#define RM_TILT_PRIO 3
/// 停任务时等它自己退出的上限。超时则直接删——宁可丢一拍读数，不许卡住退页。
#define RM_TILT_JOIN_MS 300

static TaskHandle_t s_task;
static volatile bool s_run;
static sc7a20h_handle_t s_acc;
static void (*s_cb)(uint8_t ev, float deg);
static rm_tilt_t s_state;
static uint32_t s_read_err;

static void rm_tilt_task(void* arg) {
    (void)arg;
    rm_tilt_init(&s_state, RM_TILT_DEG_DEFAULT);
    TickType_t last = xTaskGetTickCount();
    while (s_run) {
        sc7a20h_sample_t smp;
        if (read_pico_accel_read(s_acc, &smp) == ESP_OK) {
            const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
            const uint8_t ev = rm_tilt_step(&s_state, (float)smp.x_mg, (float)smp.y_mg,
                                            (float)smp.z_mg, now_ms);
            if (ev != 0u && s_cb != NULL) {
                // 与判定同源：用滤波后的三轴再算一次同一个式子，日志里的角度
                // 就是发帧依据，不是另取一拍原始值。
                const float deg = rm_tilt_roll_deg(s_state.ax, s_state.ay, s_state.az);
                s_cb(ev, deg);
            }
        } else if ((++s_read_err % 50u) == 1u) {
            // 每 2 s 一条就够：读失败多半是传感器被睡眠流程下了电，页面此时也该走了。
            ESP_LOGW(TAG, "read failed (n=%u)", (unsigned)s_read_err);
        }
        vTaskDelayUntil(&last, pdMS_TO_TICKS(RM_TILT_PERIOD_MS));
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

bool app_remote_tilt_start(sc7a20h_handle_t acc, void (*on_event)(uint8_t ev, float deg)) {
    if (acc == NULL || on_event == NULL) return false;
    if (s_task != NULL) return false; // 已在跑：不叠任务、不重置状态机

    read_pico_sensor_wake(acc);
    sc7a20h_sensor_config_t cfg = SC7A20H_CONFIG_IDLE;
    cfg.odr = SC7A20H_ODR_25;
    cfg.fs = SC7A20H_FS_2G;
    cfg.mode = SC7A20H_MODE_LP;
    const esp_err_t err = sc7a20h_apply_config(acc, &cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "start: apply_config failed err=%d", (int)err);
        read_pico_sensor_sleep(acc);
        return false;
    }

    s_acc = acc;
    s_cb = on_event;
    s_read_err = 0;
    s_run = true;
    if (xTaskCreate(rm_tilt_task, "rm_tilt", RM_TILT_STACK, NULL, RM_TILT_PRIO, &s_task) != pdPASS) {
        s_run = false;
        s_acc = NULL;
        s_cb = NULL;
        read_pico_sensor_sleep(acc);
        ESP_LOGW(TAG, "start: task create failed");
        return false;
    }
    ESP_LOGI(TAG, "tilt on: %u Hz threshold=%.0f deg hold=%u ms cd=%u ms",
             (unsigned)(1000u / RM_TILT_PERIOD_MS), (double)RM_TILT_DEG_DEFAULT,
             (unsigned)RM_TILT_HOLD_MS, (unsigned)RM_TILT_CD_MS);
    return true;
}

void app_remote_tilt_stop(void) {
    if (s_task == NULL) {
        // 幂等：没在跑也要保证传感器是下电的（退页路径可能比开关更快）。
        if (s_acc != NULL) read_pico_sensor_sleep(s_acc);
        return;
    }
    s_run = false;
    for (int waited = 0; waited < RM_TILT_JOIN_MS && s_task != NULL; waited += 10) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (s_task != NULL) {
        // 任务卡在 I2C 里没退：直接删，别让退页卡在等它。
        ESP_LOGW(TAG, "stop: task did not exit in %d ms, deleting", RM_TILT_JOIN_MS);
        vTaskDelete(s_task);
        s_task = NULL;
    }
    read_pico_sensor_sleep(s_acc);
    s_acc = NULL;
    s_cb = NULL;
    ESP_LOGI(TAG, "tilt off: task deleted, sensor powered down");
}

bool app_remote_tilt_running(void) {
    return s_task != NULL;
}

uint8_t app_remote_tilt_mode(void) {
    return app_settings_remote_mode();
}

void app_remote_tilt_set_mode(uint8_t mode) {
    app_settings_set_remote_mode(mode);
}
