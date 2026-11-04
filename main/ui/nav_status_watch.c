#include "nav_status_watch.h"

void nav_watch_init(nav_watch_t *w) {
    w->shown_percent = NAV_WATCH_UNKNOWN;
    w->shown_charging = false;
    w->pending = false;
    w->pending_since = 0;
}

nav_watch_action_t nav_watch_step(nav_watch_t *w, int percent, bool charging,
                                  bool visible, uint32_t now_ms) {
    // 看不见就不刷，顺手清掉挂起：不可见期间的变化不该在回来时补刷一次旧值。
    // 同时把「上次上屏值」退回未知——覆盖层关掉或切页回来时，页面自己已经重绘过，
    // 这一拍只该登记，不该再补一刷。
    // Hidden: drop the pending edge and forget the painted value. When the overlay
    // closes or the page returns, that page has just repainted; record, don't replay.
    if (!visible) {
        w->pending = false;
        w->shown_percent = NAV_WATCH_UNKNOWN;
        return NAV_WATCH_IDLE;
    }

    // 首帧：页面 render 用的就是当前快照，这里只登记，不再多刷一次。
    // First frame: render already painted this snapshot; record it without repainting.
    if (w->shown_percent == NAV_WATCH_UNKNOWN) {
        nav_watch_commit(w, percent, charging);
        return NAV_WATCH_IDLE;
    }

    // 百分比是分钟级的事件，直接刷；charging 一并在这一刷里落定。
    // Percent moves on a minute scale: repaint at once, settling charging in the same pass.
    if (percent != (int)w->shown_percent) {
        w->pending = false;
        return NAV_WATCH_REPAINT;
    }

    // 抖动回到原值：窗内第二次变化被吞掉，不留尾巴。
    // Bounced back to the painted value: swallow the second edge inside the window.
    if (charging == w->shown_charging) {
        w->pending = false;
        return NAV_WATCH_IDLE;
    }

    if (!w->pending) {
        w->pending = true;
        w->pending_since = now_ms;
        return NAV_WATCH_IDLE;
    }
    // 无符号相减，回绕安全。
    if ((uint32_t)(now_ms - w->pending_since) < NAV_WATCH_DEBOUNCE_MS) return NAV_WATCH_IDLE;
    return NAV_WATCH_REPAINT;
}

void nav_watch_commit(nav_watch_t *w, int percent, bool charging) {
    w->shown_percent = (int16_t)percent;
    w->shown_charging = charging;
    w->pending = false;
}
