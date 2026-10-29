/* SPDX-License-Identifier: Apache-2.0
 * SD 探测主机测试的 esp_timer 替身。
 * 26.9.18 S3 起 `read_pico_sd.c` 在 `mount_card()` 里用 `esp_timer_get_time()` 给
 * 三个阶段打点。宿主测试只需要它可链接、单调递增；真正的时间轴由真机黑匣子负责。
 * Host esp_timer stub for the SD-probe tests. Since 26.9.18 S3 `mount_card()` stamps
 * three stages with `esp_timer_get_time()`; the host only needs it to link and to be
 * monotonic - the real timeline is the device blackbox's job.
 */
#pragma once

#include <stdint.h>

static inline int64_t esp_timer_get_time(void) { return 0; }
