#pragma once
#include <stdbool.h>
#include <stdint.h>

// 状态栏电量区的「值变才刷」判据（26.11.16 · 电量修复批）。
// 只做判定，不碰硬件：给定当前快照、可见性、时间，回答「这一拍要不要重绘那一小块」。
// 采样不在这里——值链本来每 200 ms 就是新的（app_loop 的按键通道顺手 poll），
// 这里补的是画闸门。
// Value-change gate for the status-bar battery area. Pure decision logic: given the
// current snapshot, visibility and time, answer "repaint that little rect this tick?".
// Sampling stays where it is - the value chain is already fresh every 200 ms.

/// 上次上屏值未知（页面刚进来，render 已经画过正确值）：首帧只记录，不刷。
#define NAV_WATCH_UNKNOWN (-2)

/// charging 变化后的去抖窗。插拔线电平会抖，不允许穿透成一串刷屏。
#define NAV_WATCH_DEBOUNCE_MS 2000

typedef struct {
    int16_t shown_percent;   // 上次真正上屏的百分比（NAV_WATCH_UNKNOWN = 未知）
    bool shown_charging;     // 上次真正上屏的充电位
    bool pending;            // charging 变化已挂起，等去抖窗
    uint32_t pending_since;  // 挂起起点（ms，允许回绕）
} nav_watch_t;

typedef enum {
    NAV_WATCH_IDLE = 0,
    NAV_WATCH_REPAINT = 1,
} nav_watch_action_t;

void nav_watch_init(nav_watch_t *w);

/// 每一拍调一次。返回 REPAINT 时调用方负责画那块并调用 nav_watch_commit()。
nav_watch_action_t nav_watch_step(nav_watch_t *w, int percent, bool charging,
                                  bool visible, uint32_t now_ms);

/// 上屏成功后调用，把「上次上屏值」落定为这一组值。
void nav_watch_commit(nav_watch_t *w, int percent, bool charging);
