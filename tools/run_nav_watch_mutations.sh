#!/bin/sh
# 状态栏电量差刷：变异套件（26.11.16 电量修复批）。
# 每把刀都打在「值变才刷」的判定行或去抖常数上；任何一刀跑绿，说明真值表有洞。
# Mutations for the battery-repaint gate. Each knife hits a decision line or the
# debounce constant; a survivor means the truth table has a hole.
set -eu

SRC=main/ui/nav_status_watch.c
HDR=main/ui/nav_status_watch.h
BAK=$(mktemp)
BAK_H=$(mktemp)
cp "$SRC" "$BAK"
cp "$HDR" "$BAK_H"
restore() { cp "$BAK" "$SRC"; cp "$BAK_H" "$HDR"; }
cleanup() { restore; rm -f "$BAK" "$BAK_H"; }
trap cleanup EXIT

pass=0
fail=0

run_mutation() {
    name=$1
    file=$2
    old=$3
    new=$4
    python3 - "$file" "$old" "$new" <<'PY'
import sys
p, old, new = sys.argv[1], sys.argv[2], sys.argv[3]
s = open(p, encoding='utf-8').read()
if old not in s:
    print("TARGET MISSING: %r" % old[:60])
    sys.exit(2)
open(p, 'w', encoding='utf-8').write(s.replace(old, new, 1))
PY
    if ! cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
        -Imain/ui tools/nav_status_watch_host_test.c "$SRC" -o /tmp/navwatch_mut 2>/tmp/navwatch_mut_cc.log; then
        echo "COMPILE FAIL  $name"
        tail -3 /tmp/navwatch_mut_cc.log
        fail=$((fail + 1))
        restore
        return
    fi
    if /tmp/navwatch_mut >/tmp/navwatch_mut.log 2>&1; then
        echo "SURVIVED      $name"
        fail=$((fail + 1))
    else
        echo "caught        $name"
        pass=$((pass + 1))
    fi
    restore
}

# M1 百分比比较失效：值变了也不刷。
run_mutation "M1 百分比比较恒假" "$SRC" \
    "if (percent != (int)w->shown_percent) {" \
    "if (0) {"

# M2 可见性守卫失效：看不见也刷（保留 visible 的读取，只让守卫恒假）。
run_mutation "M2 可见性守卫恒假" "$SRC" \
    "if (!visible) {" \
    "if (!visible && 0) {"

# M3 去抖常数归零：窗内第二次变化不再被吞。
run_mutation "M3 去抖常数 2000→1" "$HDR" \
    "#define NAV_WATCH_DEBOUNCE_MS 2000" \
    "#define NAV_WATCH_DEBOUNCE_MS 1"

# M4 挂起失效：charging 一变就刷，没有去抖。
run_mutation "M4 去掉挂起直接刷" "$SRC" \
    "    if (!w->pending) {
        w->pending = true;
        w->pending_since = now_ms;
        return NAV_WATCH_IDLE;
    }" \
    "    return NAV_WATCH_REPAINT;"

echo "---"
echo "caught=$pass survived_or_broken=$fail"
[ "$fail" -eq 0 ] || exit 1
echo "JUDGEMENT: NAV_WATCH MUTATIONS 4/4 caught"
