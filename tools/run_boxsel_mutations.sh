#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
#
# 中文：M5-A 框选变异扫描——打掉四条关键判定，必须条条被擒。
# English: M5-A mutation sweep - break four load-bearing decisions, all must be caught.
set -u
cd "$(dirname "$0")/.."

SEL_C=main/book/book_select.c
APP_C=main/apps/app_book.c
TMP=$(mktemp -d)
trap 'cp "$TMP/book_select.c" '"$SEL_C"' 2>/dev/null; cp "$TMP/app_book.c" '"$APP_C"' 2>/dev/null; rm -rf "$TMP"' EXIT
cp "$SEL_C" "$TMP/book_select.c"
cp "$APP_C" "$TMP/app_book.c"

fail=0
caught=0

run_case() {
    local name="$1"
    local ok=0
    if python3 tools/check_boxsel.py >/dev/null 2>&1; then
        if gcc -std=c11 -Wall -Wextra -I main/book tools/boxsel_host_test.c main/book/book_select.c \
               -o "$TMP/t" 2>/dev/null; then
            "$TMP/t" >/dev/null 2>&1 && ok=1
        fi
    fi
    if [ "$ok" -eq 0 ]; then
        echo "caught: $name"
        caught=$((caught + 1))
    else
        echo "SURVIVED: $name"
        fail=$((fail + 1))
    fi
    cp "$TMP/book_select.c" "$SEL_C"
    cp "$TMP/app_book.c" "$APP_C"
}

echo "== M5-A mutation sweep =="

# M1：框选态不再立即吞事件 → 结构牙 E-S2 必须报
python3 - <<'PY'
import pathlib
p = pathlib.Path('main/apps/app_book.c'); s = p.read_text()
s = s.replace("    if (boxsel_active()) return boxsel_touch(ctx, ev);\n", "", 1)
p.write_text(s)
PY
run_case "M1 去掉单指早退（事件漏到翻页/点词）"

# M2：反向选不再交换 → 宿主测试 E-R1 必须报
python3 - <<'PY'
import pathlib
p = pathlib.Path('main/book/book_select.c'); s = p.read_text()
s = s.replace("""        if (we <= sel->anchor_ws) {
            sel->off_start = ws;
            sel->off_end = sel->anchor_we;
        } else {""", """        if (0) {
            sel->off_start = ws;
            sel->off_end = sel->anchor_we;
        } else {""", 1)
p.write_text(s)
PY
run_case "M2 反向选不交换（先点后行再点前行）"

# M3：超时边界错成 <= → 宿主测试的「到点即过期」必须报
python3 - <<'PY'
import pathlib
p = pathlib.Path('main/book/book_select.c'); s = p.read_text()
s = s.replace("if (!sel->deadline_ms || now_ms < sel->deadline_ms) return false;",
              "if (!sel->deadline_ms || now_ms <= sel->deadline_ms) return false;", 1)
p.write_text(s)
PY
run_case "M3 超时边界错一格"

# M4：容量检查被删 → 宿主测试的「装不下就一个字不写」必须报
python3 - <<'PY'
import pathlib
p = pathlib.Path('main/book/book_select.c'); s = p.read_text()
s = s.replace("    if (n + 1 > cap) return 0;                        // 装不下（含 NUL）：不写半截 / need room for NUL\n", "", 1)
p.write_text(s)
PY
run_case "M4 去掉容量检查（允许截断拷贝）"

echo "-- caught: $caught / $((caught + fail)) --"
[ "$fail" -eq 0 ] || { echo "FAIL: $fail mutation(s) survived"; exit 1; }
echo "all mutations caught"
