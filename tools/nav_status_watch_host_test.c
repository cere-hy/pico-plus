// 状态栏电量差刷：纯逻辑真值表（26.11.16 电量修复批）。
// 本文件只测 nav_status_watch.c，不碰任何硬件；真机行为由 app_loop 侧负责。
// Truth table for the battery-area repaint gate. Logic only - the loop owns the I/O.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "nav_status_watch.h"

static nav_watch_t w;

// 首帧登记：init 后第一次 step 只记录当前值，不刷（页面 render 已经画过）。
static void seed(int percent, bool charging) {
    nav_watch_init(&w);
    assert(nav_watch_step(&w, percent, charging, true, 1000) == NAV_WATCH_IDLE);
}

int main(void) {
    // A. 值与充电位都不变：不许刷。跑 7 秒，每 200 ms 一拍。
    seed(84, false);
    for (uint32_t t = 1200; t < 8000; t += 200)
        assert(nav_watch_step(&w, 84, false, true, t) == NAV_WATCH_IDLE);

    // B. charging 置位：挂起，2000 ms 到点才刷一次；刷完落定，再不动。
    seed(84, false);
    assert(nav_watch_step(&w, 84, true, true, 2000) == NAV_WATCH_IDLE);
    assert(nav_watch_step(&w, 84, true, true, 3999) == NAV_WATCH_IDLE);
    assert(nav_watch_step(&w, 84, true, true, 4000) == NAV_WATCH_REPAINT);
    nav_watch_commit(&w, 84, true);
    for (uint32_t t = 4200; t < 8000; t += 200)
        assert(nav_watch_step(&w, 84, true, true, t) == NAV_WATCH_IDLE);

    // C. 去抖窗内第二次变化（回到原值）：吞掉，永远不刷。
    seed(84, false);
    assert(nav_watch_step(&w, 84, true, true, 2000) == NAV_WATCH_IDLE);
    assert(nav_watch_step(&w, 84, false, true, 2500) == NAV_WATCH_IDLE);
    for (uint32_t t = 2600; t < 10000; t += 200)
        assert(nav_watch_step(&w, 84, false, true, t) == NAV_WATCH_IDLE);

    // D. 不可见不刷；恢复可见后首拍只登记（页面已重绘），不补刷。
    seed(84, false);
    assert(nav_watch_step(&w, 84, true, false, 2000) == NAV_WATCH_IDLE);
    assert(nav_watch_step(&w, 84, true, true, 2100) == NAV_WATCH_IDLE);
    for (uint32_t t = 2200; t < 7000; t += 200)
        assert(nav_watch_step(&w, 84, true, true, t) == NAV_WATCH_IDLE);

    // E. 百分比变化：立即刷（分钟级，不走去抖）。
    seed(84, false);
    assert(nav_watch_step(&w, 83, false, true, 2000) == NAV_WATCH_REPAINT);

    // E2. 百分比变化时 charging 也在挂起：一次刷把它一起落定，不留第二刷。
    seed(84, false);
    assert(nav_watch_step(&w, 84, true, true, 2000) == NAV_WATCH_IDLE);
    assert(nav_watch_step(&w, 83, true, true, 2200) == NAV_WATCH_REPAINT);
    nav_watch_commit(&w, 83, true);
    assert(nav_watch_step(&w, 83, true, true, 2400) == NAV_WATCH_IDLE);

    // F. 首帧未知（-1 = 未测到）：只登记，不拿一次未知值去刷屏。
    nav_watch_init(&w);
    assert(nav_watch_step(&w, -1, false, true, 10) == NAV_WATCH_IDLE);
    assert(nav_watch_step(&w, -1, false, true, 210) == NAV_WATCH_IDLE);

    // G. ms 回绕：无符号相减，跨 0xFFFFFFFF 仍算得出 2000。
    nav_watch_init(&w);
    assert(nav_watch_step(&w, 84, false, true, 0xFFFFFF00u) == NAV_WATCH_IDLE);
    assert(nav_watch_step(&w, 84, true, true, 0xFFFFFF10u) == NAV_WATCH_IDLE);
    assert(nav_watch_step(&w, 84, true, true, 0x000006E0u) == NAV_WATCH_REPAINT);

    // H. 上屏失败不落定：窗到点 REPAINT 了，但调用方没 commit（err != SUCCESS）；
    //    下一拍必须继续要求重试，直到 commit 成功才安静。模块不碰 I/O，所以这条
    //    只能用「不调 commit」来模拟——它测的正是「落定权只在 commit」。
    //    H. A failed push must not settle: keep asking every tick until commit succeeds.
    seed(84, false);
    assert(nav_watch_step(&w, 84, true, true, 2000) == NAV_WATCH_IDLE);    // 挂起
    assert(nav_watch_step(&w, 84, true, true, 4000) == NAV_WATCH_REPAINT); // 窗到
    for (uint32_t t = 4200; t < 8000; t += 200)                            // 上屏一直失败
        assert(nav_watch_step(&w, 84, true, true, t) == NAV_WATCH_REPAINT);
    nav_watch_commit(&w, 84, true);                                        // 这一次成功
    for (uint32_t t = 8200; t < 12000; t += 200)
        assert(nav_watch_step(&w, 84, true, true, t) == NAV_WATCH_IDLE);

    // H2. 百分比路径同理：不 commit 就每拍重试，commit 后立刻安静。
    //     H2. Same for the percent path; retry until commit, then go quiet.
    seed(84, false);
    assert(nav_watch_step(&w, 83, false, true, 2000) == NAV_WATCH_REPAINT);
    for (uint32_t t = 2200; t < 4000; t += 200)
        assert(nav_watch_step(&w, 83, false, true, t) == NAV_WATCH_REPAINT);
    nav_watch_commit(&w, 83, false);
    assert(nav_watch_step(&w, 83, false, true, 4200) == NAV_WATCH_IDLE);

    // I. 清除方向对称：已上屏 charging=true，拔线后同样走满 2000 ms，不是立即刷。
    //    若实现只给置位去抖、清除放行，本组当场红。
    //    I. Clearing debounces like plugging in; a one-way debounce fails here.
    seed(84, true);
    assert(nav_watch_step(&w, 84, false, true, 2000) == NAV_WATCH_IDLE);
    assert(nav_watch_step(&w, 84, false, true, 3999) == NAV_WATCH_IDLE);
    assert(nav_watch_step(&w, 84, false, true, 4000) == NAV_WATCH_REPAINT);
    nav_watch_commit(&w, 84, false);
    for (uint32_t t = 4200; t < 8000; t += 200)
        assert(nav_watch_step(&w, 84, false, true, t) == NAV_WATCH_IDLE);

    // I2. 拔一次线只刷一下：拔线抖回、窗内回原值即吞，全程零刷。
    //     The "flash twice per unplug" failure mode, asserted from the clear side.
    seed(84, true);
    assert(nav_watch_step(&w, 84, false, true, 2000) == NAV_WATCH_IDLE); // 拔线挂起
    assert(nav_watch_step(&w, 84, true, true, 2500) == NAV_WATCH_IDLE);  // 窗内插回
    for (uint32_t t = 2600; t < 10000; t += 200)
        assert(nav_watch_step(&w, 84, true, true, t) == NAV_WATCH_IDLE);

    printf("nav_watch: 12 groups PASS\n");
    return 0;
}
