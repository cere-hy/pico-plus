#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
#
# 37 批 · 出件判据（组 35a / 35h 的固件半）。
#
# 35a（开关关 = 无采样任务 + 传感器下电）是**代码级**判据：真机看电流要表，本环境
# 没有表，所以咬的是「路径存在且唯一」——任务只在 start 里建一次、stop 必走
# read_pico_sensor_sleep、三个强制关点（退页/断连/回首页）都在。
#
# 35h（既有帧路径字节零改）咬两个事实：
#   ① 新锚 15 件里只有解冻的三件变了，其余 12 件逐字节不动；
#   ② 自基线提交以来 push_sink.c 的**删除行**里没有出现任何一条既有帧路径的名字。
# 只比对「文件没变」是不够的：允许改的三件里照样可能顺手删掉别人的一行。
#
# 用法：bash tools/check_37tilt_delivery.sh [--base <commit>]

set -uo pipefail
cd "$(dirname "$0")/.."

BASE=988aa33
while [ $# -gt 0 ]; do
    case "$1" in
        --base) BASE="$2"; shift 2 ;;
        *) echo "unknown arg: $1" >&2; exit 2 ;;
    esac
done

NEW_ANCHOR=../firmware-37batch-frozen.sha256
OLD_ANCHOR=../firmware-34batch-frozen.sha256
TILT_C=main/apps/app_remote_tilt.c
REMOTE_C=main/apps/app_remote.c
PUSH_C=components/push_sink/src/push_sink.c

fail=0
ok()  { printf '  35%s PASS  %s\n' "$1" "$2"; }
red() { printf '  35%s FAIL  %s\n' "$1" "$2"; fail=1; }

# ── 35a ─────────────────────────────────────────────────────────────────────
n_task=$(grep -c 'xTaskCreate(' "$TILT_C" || true)
if [ "$n_task" = "1" ]; then
    ok a "采样任务只在 app_remote_tilt_start 里建一次（xTaskCreate ×1）"
else
    red a "xTaskCreate 出现 $n_task 次（期望 1：任务只允许有一个出生点）"
fi
if grep -q 'if (xTaskCreate(rm_tilt_task' "$TILT_C" && grep -q 'read_pico_sensor_sleep(acc);' "$TILT_C"; then
    ok a "建任务失败即下电（同一条返回路径）"
else
    red a "建任务失败没下电（会留传感器空转）"
fi
n_sleep=$(grep -c 'read_pico_sensor_sleep' "$TILT_C" || true)
if [ "$n_sleep" -ge 3 ]; then
    ok a "power-down 在位（$n_sleep 处：启动失败 / stop / 幂等 stop）"
else
    red a "power-down 只出现 $n_sleep 处（期望 ≥3）"
fi
if grep -q 'void app_remote_tilt_stop' "$TILT_C" && grep -q 'vTaskDelete' "$TILT_C"; then
    ok a "stop 删任务（vTaskDelete 在位）"
else
    red a "stop 没有删任务"
fi
if grep -q 's_tilt_on = false;' "$REMOTE_C" && grep -q 'app_remote_tilt_stop();' "$REMOTE_C"; then
    ok a "进页默认关（on_enter 里 s_tilt_on=false + stop）"
else
    red a "进页没有强制关（开关会跨会话残留）"
fi
if grep -q 'rm_tilt_force_off("link down")' "$REMOTE_C" \
   && grep -q 'rm_tilt_force_off("page exit")' "$REMOTE_C"; then
    ok a "断连 / 退页两个强制关点都在"
else
    red a "断连或退页缺强制关点"
fi

# ── 35h ─────────────────────────────────────────────────────────────────────
[ -f "$NEW_ANCHOR" ] || { red h "缺新锚 $NEW_ANCHOR"; echo "JUDGEMENT: 37TILT FAIL"; exit 1; }
n_new=$(grep -c '[^[:space:]]' "$NEW_ANCHOR")
n_old=$(grep -c '[^[:space:]]' "$OLD_ANCHOR")
if [ "$n_new" = "15" ] && [ "$n_old" = "15" ]; then
    ok h "新旧锚都是 15 件（件数不变）"
else
    red h "锚件数不对：新 $n_new / 旧 $n_old（期望 15/15）"
fi

# 逐个文件比：只按行排序做 comm 会把「同一文件两个哈希」判成两条独立记录。
changed=$(while read -r h f; do
    nh=$(awk -v f="$f" '$2 == f { print $1 }' "$NEW_ANCHOR")
    [ "$h" = "$nh" ] || echo "$f"
done < "$OLD_ANCHOR")
n_changed=$(printf '%s\n' "$changed" | grep -c . || true)
expected="components/push_sink/include/push_sink.h
components/push_sink/src/push_sink.c
components/push_sink/include/remote_evt.h"
if [ "$n_changed" = "3" ] && [ "$(printf '%s\n' "$changed" | sort)" = "$(printf '%s\n' "$expected" | sort)" ]; then
    ok h "只有解冻三件变了（12 件逐字节不动）"
else
    red h "变动件不是预期的三件：$(printf '%s ' $changed)"
fi

# 删除行扫描：既有帧路径的名字一条都不许出现在删除行里
deleted=$(git diff -U0 "$BASE" -- "$PUSH_C" | grep '^-' | grep -v '^---' || true)
bad=0
for name in 'notify_status' 'push_sink_ai_scene_send' 'push_status_encode' 'status_remember' 'BlePushGatt'; do
    if printf '%s\n' "$deleted" | grep -q "$name"; then
        red h "删除行里出现既有帧路径：$name"
        bad=1
    fi
done
[ "$bad" = 0 ] && ok h "既有帧路径删除行 = 0（五条路径逐条扫过）"

if grep -q 'return push_sink_remote_evt_send2(event, 0u);' "$PUSH_C"; then
    ok h "旧单参入口退化为 wrapper（param=0），签名与调用点零改"
else
    red h "旧单参入口不是 wrapper"
fi

[ "$fail" -eq 0 ] || { echo "JUDGEMENT: 37TILT FAIL"; exit 1; }
echo "JUDGEMENT: 37TILT PASS"
