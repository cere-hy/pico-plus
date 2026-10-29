# 内部堆取证（26.9.13 P0-d）。只依赖 heap / log / freertos：谁都能调，谁调都不会把
# NimBLE 或显示那一套拖进链接闭包。
# Internal-heap evidence (26.9.13 P0-d). Depends on heap, log and freertos only, so
# any component can call it without dragging NimBLE or the display stack along.
idf_component_register(
    SRCS "pico_heapdiag.c"
    INCLUDE_DIRS "include"
    REQUIRES heap log freertos
)
