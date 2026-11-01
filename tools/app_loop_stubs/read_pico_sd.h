/* 中文：调度测试替身。/ English: Scheduler test shim. */
#pragma once
#include "common.h"
// E-2（§19.4）：挂载代号。桩头只声明，值由 runner 按拍查表给出。
uint32_t read_pico_sd_mount_epoch(void);
