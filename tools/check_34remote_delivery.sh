#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
#
# 34 批续之三 · 出件判据（组 31，5 条）。
#
# 判据咬的是「已经出来的那个 bin」，不是源码意图：31a/31b 看仓库状态，
# 31c/31d/31e 看产物本身（符号表 / 内嵌版本 / 日志格式串）。
# 五条任何一条红即 exit 1 —— 出件批的绿必须能重复跑出来，不能靠人眼看日志。
#
# 用法：bash tools/check_34remote_delivery.sh [--bin <path>] [--elf <path>]
#   BIN=build/Read_Pico.bin  ELF=build/Read_Pico.elf

set -uo pipefail
cd "$(dirname "$0")/.."

BIN=build/Read_Pico.bin
ELF=build/Read_Pico.elf
while [ $# -gt 0 ]; do
    case "$1" in
        --bin) BIN="$2"; shift 2 ;;
        --elf) ELF="$2"; shift 2 ;;
        *) echo "unknown arg: $1" >&2; exit 2 ;;
    esac
done

NM=/root/.espressif/tools/xtensa-esp-elf/esp-15.2.0_20251204/xtensa-esp-elf/bin/xtensa-esp32s3-elf-nm
[ -x "$NM" ] || NM=$(command -v xtensa-esp32s3-elf-nm || true)

fail=0
red() { printf '  31%s FAIL  %s\n' "$1" "$2"; fail=1; }
ok()  { printf '  31%s PASS  %s\n' "$1" "$2"; }

[ -f "$BIN" ] || { echo "missing bin: $BIN"; exit 2; }
[ -f "$ELF" ] || { echo "missing elf: $ELF"; exit 2; }

# ── 31a 工作区干净 ───────────────────────────────────────────────────────────
dirty=$(git status --porcelain)
if [ -z "$dirty" ]; then
    ok a "工作区干净（git status --porcelain 为空）"
else
    red a "工作区有未提交改动："
    printf '%s\n' "$dirty" | sed 's/^/           /'
fi

# ── 31b 冻结锚 15/15，且锚 == HEAD 字节 ─────────────────────────────────────
ANCHOR=../firmware-34batch-frozen.sha256
anchor_ok=$(bash tools/check_frozen_anchor.sh 2>/dev/null | grep -c ': OK$')
anchor_n=$(grep -c . "$ANCHOR")
if [ "$anchor_ok" = "$anchor_n" ] && [ "$anchor_n" = 15 ]; then
    ok b "冻结锚 $anchor_ok/$anchor_n OK"
else
    red b "冻结锚 $anchor_ok/$anchor_n（期望 15/15）"
fi
drift=0
while read -r h f; do
    hh=$(git show "HEAD:$f" 2>/dev/null | sha256sum | cut -d' ' -f1)
    [ "$h" = "$hh" ] || { drift=$((drift + 1)); echo "           drift: $f"; }
done < "$ANCHOR"
if [ "$drift" = 0 ]; then
    ok b2 "锚文件 15 件与 HEAD blob 逐件同哈希（口径 = git HEAD，不含 WIP）"
else
    red b2 "$drift 件锚与 HEAD 不一致"
fi

# ── 31c 三组符号在包内 ──────────────────────────────────────────────────────
# 注意：不要写成 `nm | grep -q` —— grep -q 命中即退，nm 收 SIGPIPE，
# `set -o pipefail` 会把整条管线判成失败（假红）。先整体取回再匹配。
syms_missing=""
nm_out=$("$NM" "$ELF" 2>/dev/null)
for s in push_sink_remote_evt_send app_remote remote_evt_encode remote_evt_next_seq; do
    grep -qE "[TDRB] $s$" <<<"$nm_out" || syms_missing="$syms_missing $s"
done
if [ -z "$syms_missing" ]; then
    ok c "符号在包内：push_sink_remote_evt_send / app_remote / remote_evt_encode / remote_evt_next_seq"
else
    red c "缺符号:$syms_missing"
fi
# 发送入口的唯一调用点（remote_input_emit 是 static，会被内联；调用点仍在才算真接线）
OD=/root/.espressif/tools/xtensa-esp-elf/esp-15.2.0_20251204/xtensa-esp-elf/bin/xtensa-esp32s3-elf-objdump
[ -x "$OD" ] || OD=$(command -v xtensa-esp32s3-elf-objdump || true)
calls=$("$OD" -d "$ELF" 2>/dev/null | grep -cE "call8.*<push_sink_remote_evt_send>")
if [ "$calls" = "1" ]; then
    ok c2 "push_sink_remote_evt_send 恰 1 个调用点（remote_input_emit 已内联），无旁路直调"
else
    red c2 "push_sink_remote_evt_send 调用点 = $calls（期望 1）"
fi

# ── 31d 内嵌版本串 == CMakeLists 默认值 ─────────────────────────────────────
want=$(grep -E '^[[:space:]]*set\(PROJECT_VER "' CMakeLists.txt | grep -v 'ENV{PICO_PROJECT_VER}' | sed -E 's/.*set\(PROJECT_VER "([^"]+)".*/\1/' | head -1)
got=$(python3 tools/bin_identity.py "$BIN" 2>/dev/null | awk '$1=="version"{print $2}')
if [ -n "$want" ] && [ "$got" = "$want" ]; then
    ok d "bin 内嵌版本 = CMakeLists 默认值 = $got"
else
    red d "bin 版本 '$got' ≠ CMakeLists 默认值 '$want'"
fi

# ── 31e REMOTE_EVT 的 INFO 行未被裁 ────────────────────────────────────────
bin_str=$(strings -a "$BIN")
if grep -qF 'I (%lu) %s: REMOTE_EVT seq=%u event=%u len=%u' <<<"$bin_str"; then
    ok e "REMOTE_EVT INFO 格式串在包内（I 级，未被 CONFIG_LOG_MAXIMUM_LEVEL 裁掉）"
else
    red e "包内找不到 REMOTE_EVT 的 I 级格式串 —— 日志被裁，B 段执行卡失效"
fi

echo
if [ "$fail" = 0 ]; then
    echo "GATE31 5/5 PASS"
else
    echo "GATE31 FAIL"
fi
exit "$fail"
