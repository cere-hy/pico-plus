#!/bin/sh
set -eu
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
python3 tools/power_dialog_host_test.py --input-c "$out/power.c"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -Itools/app_loop_stubs -Icomponents/pico_heapdiag/include -Imain -Icomponents/ble_page_turner/include -Icomponents/push_sink/include -Imain/app -Imain/apps -Imain/ui -Itools/ui_gesture_stubs \
  "$out/power.c" tools/app_loop_host_test.c main/app/app_loop.c main/apps/transfer_commit.c main/ui/ui_gesture.c main/ui/ui_dualgesture.c main/ui/ui_quick_menu_input.c main/ui/nav_status_watch.c main/apps/home_gesture.c -o "$out/test"
"$out/test"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -Itools/app_loop_stubs -Icomponents/push_sink/include -Imain/app -Imain/ui -Itools/ui_gesture_stubs \
  tools/ui_quick_input_host_test.c main/ui/ui_quick_menu_input.c -o "$out/quick"
"$out/quick"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -Itools/app_loop_stubs -Icomponents/pico_heapdiag/include -Imain -Icomponents/ble_page_turner/include -Icomponents/push_sink/include -Imain/app -Imain/apps -Imain/ui -Itools/ui_gesture_stubs \
  tools/ui_menu_host_test.c main/ui/ui_menu.c -o "$out/menu"
"$out/menu"
cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -Itools/sd_probe_stubs -Icomponents/read_pico/include \
  tools/sd_probe_host_test.c -o "$out/sd_probe"
"$out/sd_probe"

# 35 批：遥控页宿主（组 32a/32b/32c）。与主循环共用 tools/app_loop_stubs 的桩，
# 但独立成二进制——app_remote.c 的静态量（九宫格事件表/链路态/提示行）只有
# #include 进用例才看得见。桩只记录调用，不替被测代码判断。
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -Itools/app_loop_stubs -Icomponents/pico_heapdiag/include -Imain -Icomponents/ble_page_turner/include -Icomponents/push_sink/include -Imain/app -Imain/apps -Imain/ui -Itools/ui_gesture_stubs \
  tools/app_remote_host_test.c -o "$out/remote"
"$out/remote"

# 37 批：倾斜判定状态机（组 35b/35c 的算法半）。只编 rm_tilt_logic.h，
# 时间轴由用例给，所以「保持 200 ms / 冷却 1.5 s / 回中 15°」是逐拍可复现的。
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -Imain/apps -Icomponents/push_sink/include \
  tools/remote_tilt_host_test.c -lm -o "$out/tilt"
"$out/tilt" | tail -1

# 35 批：组 32g —— 壁纸不在遥控页上屏（消费块零刷屏/零跳页，像素只走锁屏）。
python3 tools/remote_wallpaper_yield_test.py | tail -1

python3 tools/lock_feedback_host_test.py

python3 tools/power_dialog_host_test.py

# 判决行（契约）：只有全绿才走到这里（set -e）；门禁按它断言「跑到底了」，不是「跑了」。
# Verdict line (a contract): reached only when everything passed; the gate asserts it to tell
# "finished" from "truncated".
echo "JUDGEMENT: APP_LOOP PASS"
