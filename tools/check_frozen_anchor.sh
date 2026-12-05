#!/bin/bash
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
#
# 中文：34 批续 —— 固件冻结锚的显式校验（不再扫描目录）。
#
# 背景：34 批在 /workspace 下先后留下 firmware-32batch-frozen.sha256 与
# firmware-34batch-frozen.sha256。若校验脚本用 `firmware-*-frozen.sha256` 扫描，
# 旧 13 件锚会一起参与校验，而其中 push_sink.c/.h 的哈希在 34 批解冻后已过期——
# 结果是「明明按新锚全过，却被旧锚判红」。
#
# 本脚本只认一个路径：默认 ../firmware-37batch-frozen.sha256（相对仓库根），
# 可用第一个参数显式覆盖。绝不 glob、绝不合并多份锚。
#
# 37 批切换点（解冻条款要求写明）：push_sink.h / push_sink.c / remote_evt.h 三件
# 因体感 param 通道解冻，34 批锚对这三件已过期 → 默认锚切到 37 批新锚。旧锚仍
# 可显式传入做历史对照（12 件应逐字节同、3 件应不同），但不作默认。
#
# 用法 / usage:
#   bash tools/check_frozen_anchor.sh
#   bash tools/check_frozen_anchor.sh /path/to/firmware-34batch-frozen.sha256
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
ANCHOR="${1:-$ROOT/../firmware-37batch-frozen.sha256}"

if [ ! -f "$ANCHOR" ]; then
    echo "FAIL: anchor not found: $ANCHOR" >&2
    exit 1
fi

# 只允许这一份锚参与校验（文件名固定，防误传旧锚）。
case "$(basename "$ANCHOR")" in
    firmware-37batch-frozen.sha256) ;;
    firmware-34batch-frozen.sha256)
        echo "note: 34 批锚为历史对照（本批解冻三件后对那三件必然过期）" >&2
        ;;
    *)
        echo "FAIL: refusing unknown anchor: $ANCHOR" >&2
        echo "      只认 firmware-37batch-frozen.sha256（当前）/ firmware-34batch-frozen.sha256（历史）" >&2
        exit 1
        ;;
esac

COUNT="$(grep -c '[^[:space:]]' "$ANCHOR")"
if [ "$COUNT" -ne 15 ]; then
    echo "FAIL: anchor must list 15 files, got $COUNT: $ANCHOR" >&2
    exit 1
fi

echo "anchor: $ANCHOR ($COUNT files, explicit path, no glob)"
cd "$ROOT"
sha256sum -c --strict "$ANCHOR"
