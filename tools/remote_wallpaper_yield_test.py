#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
35 批 · 组 32g：壁纸不在遥控页上屏（延迟上屏）的源码结构判据。

判据来自「甲路线」的事实：app_loop 每帧无条件消费 take_wallpaper 时只写 NVS
（壁纸路径 + 锁屏样式），全链没有 display_* / present / 页切换；壁纸像素只在
锁屏绘制（ui_wallpaper_prepare_lock，唯一调用点在 sleep.c）时上屏。因此遥控页
期间壁纸不可能覆盖画面，15 件冻结件零改动。

本判据咬的是「以后有人往消费块里加一次刷屏/跳页」——那才会把遥控页顶掉。
先红方式：在消费块里插入 display_request_full_refresh()，本脚本必红。
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
APP_LOOP = ROOT / "main/app/app_loop.c"
APP_REMOTE = ROOT / "main/apps/app_remote.c"
SLEEP = ROOT / "main/sleep.c"

checks = 0
red = 0


def check(cond, msg):
    global checks, red
    checks += 1
    if cond:
        print("[PASS] " + msg)
    else:
        red += 1
        print("[FAIL] " + msg)


def read(p):
    return p.read_text(encoding="utf-8", errors="replace")


def strip_comments(text):
    """去 // 与 /* */ 注释（只看代码里的调用，注释里提到函数名不算调用）。"""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def block_after(text, needle):
    """取 `if (<needle>) {` 之后的配对花括号块（只处理本文件这一处，括号计数足够）。"""
    i = text.index(needle)
    j = text.index("{", i)
    depth = 0
    for k in range(j, len(text)):
        if text[k] == "{":
            depth += 1
        elif text[k] == "}":
            depth -= 1
            if depth == 0:
                return text[j : k + 1]
    raise AssertionError("unbalanced block for " + needle)


def main():
    loop = read(APP_LOOP)
    remote = read(APP_REMOTE)
    sleep = read(SLEEP)

    check(loop.count("push_sink_take_wallpaper()") == 1,
          "32g-1 app_loop 只有一处 consume（每帧无条件那条）")

    body = block_after(loop, "if (push_sink_take_wallpaper())")
    allowed = {"app_settings_set_wallpaper_path", "app_settings_set_lock_style"}
    calls = set(re.findall(r"\b([a-zA-Z_][a-zA-Z0-9_]*)\s*\(", body))
    calls -= {"if", "sizeof"}
    check(calls == allowed,
          "32g-2 消费块只调两个 setter（实际 %s）" % sorted(calls))

    banned = re.compile(
        r"\b(display_[a-zA-Z0-9_]*|epd_[a-zA-Z0-9_]*|update_display[a-zA-Z0-9_]*|"
        r"app_present|present_page|request_app|APP_REDRAW_[A-Z]+|"
        r"ui_wallpaper_[a-zA-Z0-9_]*|refresh_[a-zA-Z0-9_]*)\b"
    )
    hit = banned.findall(body)
    check(not hit,
          "32g-3 消费块内零刷屏/零跳页/零壁纸绘制（命中 %s）" % hit)

    check("take_wallpaper" not in remote and "wallpaper_path" not in remote,
          "32g-4 遥控页不读/不抢壁纸落盘旗，也不读壁纸路径")

    # 壁纸像素上屏的唯一入口：ui_wallpaper_prepare_lock。定义在 ui_wallpaper.c，
    # 调用点只允许 sleep.c（锁屏绘制）。其余任何 .c 出现即视为提前上屏。
    callers = []
    for p in (ROOT / "main").rglob("*.c"):
        if p.name == "ui_wallpaper.c":
            continue
        if re.search(r"ui_wallpaper_prepare_lock\s*\(", strip_comments(read(p))):
            callers.append(str(p.relative_to(ROOT)))
    check(callers == ["main/sleep.c"],
          "32g-5 壁纸像素只在锁屏绘制（调用文件 %s）" % callers)

    print("REMOTE_WALLPAPER_YIELD: %s (%d checks, %d red)" %
          ("PASS" if red == 0 else "FAIL", checks, red))
    return 0 if red == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
