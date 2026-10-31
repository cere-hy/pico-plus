#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
# S26-1 摘抄落盘宿主测试（在仓库根目录运行）。/ S26-1 excerpt host tests (run from the repo root).
set -euo pipefail
mkdir -p build/excerpt-tests
flags=(-std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer -Imain/book -Itools/excerpt_stubs)
gcc "${flags[@]}" tools/excerpt_store_host_test.c main/book/excerpt_store.c -o build/excerpt-tests/excerpt
build/excerpt-tests/excerpt

# S26-3：0x1A bit2 的黄金向量（手推字节 vs 固件编码器）。/ S26-3 golden vectors.
bash "$(dirname "$0")/run_excerpt_ai_golden.sh"
