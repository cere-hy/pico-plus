#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# 中文：26.9.16 结构牙的变异验证。逐个把「启动顺序 / 开关 / 探测条件 / 日志」四条护栏
# 拆掉，确认 check_boot_order.py 擒得住（exit 1 = 擒住）。任何存活变异都说明结构牙有洞。
# English: mutation sweep for the 26.9.16 structural teeth. Each mutation removes one guard
# (order / switch / probe condition / logs) and check_boot_order.py must catch every one.
#
# 靶点漂移保护：锚点必须**存在且唯一**，否则直接判失败——重构后「变异根本没植入、
# 检查照过」会伪装成 SURVIVED，那种假绿灯比红灯危险。
# Target-drift guard: every anchor must exist AND be unique; otherwise the sweep fails.
# A mutation that never landed but still "passes" is a fake green, worse than a red.
set -uo pipefail
cd "$(dirname "$0")/.."

APP_MAIN=main/app_main.c
APP_LOOP=main/app/app_loop.c
KCFG=main/Kconfig.projbuild

BACKUPS=()
for f in "$APP_MAIN" "$APP_LOOP" "$KCFG"; do
    b=$(mktemp)
    cp "$f" "$b"
    BACKUPS+=("$b")
done
restore() {
    local i=0
    for f in "$APP_MAIN" "$APP_LOOP" "$KCFG"; do
        cp "${BACKUPS[$i]}" "$f"
        rm -f "${BACKUPS[$i]}"
        i=$((i + 1))
    done
}
trap restore EXIT

FAILED=0
CAUGHT=0

mutate() {
    local name="$1" file="$2" old="$3" new="$4" rc=0
    OLD="$old" NEW="$new" FILE="$file" python3 - <<'EOF' || rc=$?
import os, pathlib
p = pathlib.Path(os.environ['FILE'])
s = p.read_text(encoding='utf-8')
old, new = os.environ['OLD'], os.environ['NEW']
n = s.count(old)
if n == 0:
    raise SystemExit(3)
if n > 1:
    raise SystemExit(4)
p.write_text(s.replace(old, new, 1), encoding='utf-8')
EOF
    if [ "$rc" -eq 3 ]; then
        echo "TARGET MISSING: $name"
        FAILED=1
        return 1
    elif [ "$rc" -eq 4 ]; then
        echo "TARGET AMBIGUOUS: $name"
        FAILED=1
        return 1
    elif [ "$rc" -ne 0 ]; then
        echo "MUTATE ERROR: $name ($rc)"
        FAILED=1
        return 1
    fi
    return 0
}

run_mutation() {
    local name="$1" desc="$2"
    if python3 tools/check_boot_order.py >/dev/null 2>&1; then
        echo "SURVIVED: $name $desc"
        FAILED=1
    else
        echo "caught: $name $desc"
        CAUGHT=$((CAUGHT + 1))
    fi
    restore
    BACKUPS=()
    for f in "$APP_MAIN" "$APP_LOOP" "$KCFG"; do
        b=$(mktemp); cp "$f" "$b"; BACKUPS+=("$b")
    done
}

# 基线必须绿。基线红说明门禁本身坏了，先修门禁再谈变异。
if ! python3 tools/check_boot_order.py >/dev/null 2>&1; then
    echo "BASELINE RED: check_boot_order.py fails before any mutation"
    exit 1
fi

# ---- M46：黑匣子挪回 PHY 交还之前（26.9.15 原样）----------------------------
mutate "M46" "$APP_MAIN" \
    '    usb_storage_phy_init();
    REG_CLR_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);' \
    '    pico_bootbb_start(); /* MUTATION M46: back before the PHY hand-back */
    usb_storage_phy_init();
    REG_CLR_BIT(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);' || true
if [ "$FAILED" -eq 0 ]; then
    run_mutation "M46" "blackbox runs before the PHY hand-back (the 26.9.15 behaviour verbatim)"
fi

# ---- M47：拆掉开关守卫 --------------------------------------------------------
mutate "M47" "$APP_MAIN" \
    '#if CONFIG_PICO_BOOTBB
    pico_bootbb_start();
#endif' \
    '    pico_bootbb_start(); /* MUTATION M47: unguarded */' || true
if [ "$FAILED" -eq 0 ]; then
    run_mutation "M47" "call is no longer behind CONFIG_PICO_BOOTBB, so every build arms it"
fi

# ---- M48：探测条件加回 info.present（26.9.15 原样）--------------------------
# 26.9.17 T2 已把 `!*invalidated` 拆掉，锚点跟着改成新条件。
mutate "M48" "$APP_LOOP" \
    'if (err == ESP_ERR_INVALID_STATE && !*mounted) {' \
    'if (err == ESP_ERR_INVALID_STATE && info.present && !*mounted) { /* MUTATION M48 */' || true
if [ "$FAILED" -eq 0 ]; then
    run_mutation "M48" "probe gated on info.present again: never starts, never logs (26.9.15)"
fi

# ---- M49：状态变化日志删掉 ----------------------------------------------------
# 26.9.17 T4 把状态行扩成五元组，锚点跟着走。
mutate "M49" "$APP_LOOP" \
    '        ESP_LOGW(TAG, "sd: err=%s present=%d mounted=%d invalidated=%d release=%s retries=%u",' \
    '        if (0) ESP_LOGW(TAG, "sd: err=%s present=%d mounted=%d invalidated=%d release=%s retries=%u", /* MUTATION M49 */' || true
if [ "$FAILED" -eq 0 ]; then
    run_mutation "M49" "state changes go silent again: an empty shelf with no explanation"
fi

# ---- M50：自愈日志删掉 --------------------------------------------------------
mutate "M50" "$APP_LOOP" \
    '            ESP_LOGW(TAG, "sd: remount %u/%u after err=%s", (unsigned)s_retries,' \
    '            if (0) ESP_LOGW(TAG, "sd: remount %u/%u after err=%s", (unsigned)s_retries, /* MUTATION M50 */' || true
if [ "$FAILED" -eq 0 ]; then
    run_mutation "M50" "the retry goes silent, so a self-heal and a never-tried look identical"
fi

# ---- M51：Kconfig 默认翻成开 --------------------------------------------------
mutate "M51" "$KCFG" \
    '    bool "Arm the boot blackbox (26.9.15 B1, re-landed in 26.9.17)"
    default n' \
    '    bool "Arm the boot blackbox (26.9.15 B1, re-landed in 26.9.17)"
    default y' || true
if [ "$FAILED" -eq 0 ]; then
    run_mutation "M51" "switch defaults to y, so the module that killed the card slot ships on"
fi

echo "---- mutation sweep done ----"
echo "-- caught: $CAUGHT / 6 --"
if [ "$FAILED" -ne 0 ]; then
    echo "boot-order mutations: FAILED"
    exit 1
fi
echo "boot-order mutations: all killed"
