#!/bin/sh
# 状态栏电量差刷：真值表宿主用例（26.11.16 电量修复批）。
# 只编纯逻辑模块，不碰任何硬件桩；判据在这里，I/O 在 app_loop。
set -eu
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
    -Imain/ui tools/nav_status_watch_host_test.c main/ui/nav_status_watch.c -o "$out/test"
"$out/test"
echo "JUDGEMENT: NAV_WATCH PASS"
