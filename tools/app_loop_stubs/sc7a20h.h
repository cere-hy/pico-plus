/* SPDX-License-Identifier: Apache-2.0
 * 中文：37 批宿主桩 —— 只提供 sc7a20h_handle_t（common.h 里已有），让
 * app_remote_tilt.h 在不带 ESP-IDF / 驱动的宿主环境里可解析。
 * English: host shim exposing only the sensor handle type so app_remote_tilt.h
 * parses without the driver.
 */
#pragma once
#include "common.h"
