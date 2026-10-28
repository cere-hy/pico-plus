/* 中文：app_desc 替身——只提供 26.9.7 起 app_loop 需要的 version 字段。
 * 版本串故意写成与 CMakeLists 的 PROJECT_VER 同形（0.3.7-pico26.9.7），让 fw_tag()
 * 的解析路径在宿主上也真的跑一遍；解析失败的 `[??]` 分支由用例单独覆盖。
 * English: app_desc shim - only the `version` field app_loop needs since 26.9.7.
 * The string mirrors PROJECT_VER (0.3.7-pico26.9.7) so fw_tag()'s parser really runs
 * on the host too; the `[??]` fallback is covered by its own case. */
#pragma once

typedef struct {
    char version[32];
} esp_app_desc_t;

static inline const esp_app_desc_t *esp_app_get_description(void) {
    static const esp_app_desc_t desc = { "0.3.7-pico26.9.7" };
    return &desc;
}
