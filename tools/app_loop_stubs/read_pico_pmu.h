/* 中文：调度测试替身。/ English: Scheduler test shim. */
#pragma once
#include "common.h"

// 26.11.16 电量修复批：主循环只读「百分比 + 充电位」两项，桩按最小面暴露。
// The loop reads only percent + charging; the shim exposes the minimum surface.
typedef struct {
    bool present;
    int soc;
    bool charging;
} pmu_snapshot_t;

const pmu_snapshot_t *read_pico_pmu_get(void);
int pmu_battery_percent(const pmu_snapshot_t *s);
bool pmu_battery_charging(const pmu_snapshot_t *s);
