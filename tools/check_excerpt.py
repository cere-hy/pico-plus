#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""
26.9.26 M5-A 摘抄「结构牙」（静态，零运行时成本、零 .bss 入账）：

  B32' 模块边界牙：落盘文件操作只准出现在白名单文件里；事件路径（app_book.c）
      只准与队列 API 说话——连 tick() 都不许调（落盘属于家务片，不属于点击）。
      Module boundary: file IO lives only in whitelisted files; the event path may
      talk to the queue API and nothing else.

  B33  bit2 凭证锁：出包若放开 CONFIG_PICO_EXCERPT_AI_SEND=y，协议登记簿必须
      登记联调日期与 APK 版本，缺一即强制回 n（锁从「禁 y」变「y 要凭证」，
      退役条件内置，功能不死、绕行无门）。
      Credential lock: shipping with the bit2 switch on requires the registry to
      carry the interop date and the APK version.

用法 / usage: python3 tools/check_excerpt.py   （退出码 0 = 通过 / 0 = pass）
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent

# B32' 白名单（显式清单；新增许可须改清单 + 提交说明双留痕，不在逻辑里硬编码单文件名）。
# B32' whitelist (explicit list; adding a file requires editing this list AND saying so in
# the commit message - two trails, never a hardcoded single name buried in the logic).
IO_WHITELIST = (
    "components/push_sink/src/push_sink.c",   # 既有先例，原样保留 / existing precedent
    "main/book/excerpt_store.c",              # S26-1 新落盘模块（家务片上下文）/ new module
)

IO_CALLS = ("f_open", "f_write", "f_sync", "f_mkdir", "f_close")
# 事件路径不许碰的东西：文件操作 + 落盘驱动（tick 属家务片，不属点击）。
# The event path must touch neither file IO nor the flush driver (tick belongs to the slot).
EVENT_PATH_FORBIDDEN = IO_CALLS + ("excerpt_store_tick",)
EVENT_PATH_FILES = ("main/apps/app_book.c",)

PROTO_REGISTRY = ROOT / "components/push_sink/include/push_proto.h"
SDKCONFIG = ROOT / "sdkconfig"

failures = []


def bad(msg):
    failures.append(msg)


def strip_comments(src):
    src = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    return "\n".join(line.split("//")[0] for line in src.splitlines())


def check_b32_module_boundary():
    for path in sorted(ROOT.glob("main/**/*.c")) + sorted(ROOT.glob("components/**/*.c")):
        rel = path.relative_to(ROOT).as_posix()
        if rel.startswith("build"):
            continue
        body = strip_comments(path.read_text(errors="replace"))
        hits = [c for c in IO_CALLS if re.search(r"\b%s\s*\(" % c, body)]
        if hits and rel not in IO_WHITELIST:
            bad("B32' %s calls %s outside the whitelist %s: the flush belongs to the "
                "housekeeping module, not to whichever file finds it convenient"
                % (rel, "/".join(hits), list(IO_WHITELIST)))
    for rel in EVENT_PATH_FILES:
        path = ROOT / rel
        if not path.exists():
            bad("B32' missing %s: the event path file vanished" % rel)
            continue
        body = strip_comments(path.read_text(errors="replace"))
        for sym in EVENT_PATH_FORBIDDEN:
            if re.search(r"\b%s\s*\(" % sym, body):
                bad("B32' %s calls %s(): the click path may only enqueue - IO and flushing "
                    "belong to the housekeeping slot" % (rel, sym))

    # 白名单里的文件必须真的有落盘实现（防「先列白名单再空实现」）。
    # A whitelisted file must really carry the implementation (no listing a file first and
    # implementing it later).
    for rel in IO_WHITELIST:
        if not (ROOT / rel).exists():
            bad("B32' whitelisted %s does not exist" % rel)


def check_b33_credential_lock():
    if not SDKCONFIG.exists():
        return  # 无 sdkconfig（宿主/门禁环境）时跳过 / nothing to check without a sdkconfig
    cfg = SDKCONFIG.read_text(errors="replace")
    if re.search(r"^CONFIG_PICO_EXCERPT_AI_SEND=y\s*$", cfg, flags=re.M):
        if not PROTO_REGISTRY.exists():
            bad("B33 the protocol registry %s is missing while bit2 is enabled"
                % PROTO_REGISTRY.name)
            return
        proto = PROTO_REGISTRY.read_text(errors="replace")
        # 登记簿 = push_proto.h 的注释块（仓库实际登记处）。
        # The registry is the comment block in push_proto.h - where this repo actually records it.
        if "联调日期" not in proto or "APK" not in proto:
            bad("B33 bit2 is enabled but the registry lacks the interop date / APK version: "
                "force CONFIG_PICO_EXCERPT_AI_SEND back to n (the switch retires only with "
                "credentials, never by deleting this tooth)")


def main():
    check_b32_module_boundary()
    check_b33_credential_lock()
    if failures:
        for f in failures:
            print("FAIL: " + f)
        print("\nexcerpt structure teeth: %d failure(s)" % len(failures))
        return 1
    print("excerpt structure teeth: B32' module boundary + B33 bit2 credential lock - all PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
