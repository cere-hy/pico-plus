#!/bin/sh
# 状态栏电量差刷：真值表宿主用例 + 区域常量守卫（26.11.16 电量修复批）。
# 只编纯逻辑模块，不碰任何硬件桩；判据在这里，I/O 在 app_loop。
set -eu
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT

# 判据 5 的牙：区域必须覆盖「最宽合法值」，不是当时测到的典型值。
# 520 = 三位数 `100%` 的左缘（22 px 字号实测量），653 = 电池笔帽右缘；
# 520+136 = 656，留 3 px 边距。审计稿的 {560,...} 就是把 100% 的百位切在框外的那种框：
# 99% 看着对，充到 100% 时左边多一个「1」。这条守卫拦的正是「按典型值收窄」。
# Constant guard: the rect must cover the widest legal value, not a typical one.
X=$(sed -n 's/^#define NAV_BATTERY_X \([0-9][0-9]*\)$/\1/p' main/app/app_loop.c)
W=$(sed -n 's/^#define NAV_BATTERY_W \([0-9][0-9]*\)$/\1/p' main/app/app_loop.c)
if [ -z "$X" ] || [ -z "$W" ]; then
    echo "FAIL 区域常量缺失（NAV_BATTERY_X / NAV_BATTERY_W 未在 app_loop.c 找到）"
    exit 1
fi
if [ "$X" -gt 527 ]; then
    echo "FAIL 区域左界 $X > 527：100% 的百位会掉在框外（清不掉也刷不到）"
    exit 1
fi
if [ $((X + W)) -le 653 ]; then
    echo "FAIL 区域右界 $((X + W)) <= 653：盖不住电池笔帽"
    exit 1
fi

cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -Imain/ui tools/nav_status_watch_host_test.c main/ui/nav_status_watch.c -o "$out/test"
"$out/test"
echo "JUDGEMENT: NAV_WATCH PASS (rect ${X}+${W} covers 527..653)"
