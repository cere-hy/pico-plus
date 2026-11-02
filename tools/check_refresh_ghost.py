#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""
B79 结构牙：阅读页的刷新档位必须是「整页 = 整屏/整区全像素 GC16，局部 = 快刷」。

为什么需要它：26.11.4 真机报「开书、翻页、AI 解析页严重残影」，照片上是一整页
上一屏的字形叠在新字后面。排查结果是**路径结构**，不是配置，也不是谁把全刷改成了
局刷——`display.c` 与两张波形表自 initial release 起一次没动，`APP_PAGE_FORCE_FULL`
一直是 1。真正的问题是阅读页的整页出口压根没走那个档：

    else err = s_view == READING ? update_display_mode_diff(...) : update_display_fast_page(...);

一条从 26.9.26 之前就在的**整屏差分**。差分只驱动变化像素、不做白底复位，旧墨没人擦。
帧数账把「差分省时间」证伪了：GL16 37 帧 ≈ 467 ms，GC16 36 帧 ≈ 452 ms——每翻一页
都在付全刷的钱，买不到白底。

这类缺陷不会崩、不会报错、宿主测试全绿，只有真机上人眼能看出来。所以必须由结构牙
咬住**三个出口**，缺一个就是「改了整页出口、漏了翻页分支」的半修：

B79a  阅读视图的**整页出口**必须 `update_display_full(`，且该分支内不得出现
      `update_display_mode_diff(`（整屏差分）。承接开书首屏、跳章、AI 解析页翻页。
B79b  **正文翻页**必须显式 `update_display_area_full_with(..., MODE_GC16, s_area)`。
      必须显式 `_area_full`：GC16 模式下驱动层 `epd_hl_update_area` 仍是差分的，
      只有 `_area_full` 会让未变化像素也走一遍波形——这是刀 B 成败的一半。
B79c  **跨视图进出阅读**必须升到 `APP_REDRAW_FULL`（整屏 GC16）。判据是视图边沿，
      不是「点了哪个按钮」，这样书架/文件页/首页卡/推送/resume 五条入口一次覆盖。
B79d  反向判据（防误伤）：页脚与状态栏这些小面积路径**必须保持**快刷
      （`progress_rect()` 走 DU、时钟走 GL16 差分）。把气泡/chip 也卷进全刷，
      换来的只是「更慢」，不是「更清楚」——按功能判档位就是下一处 bit2。

全部在切出来的 `present()` 函数体内判，不是整文件子串：`app_book.c` 里
`update_display_mode_diff(` 在灰度插图分支上还有一处**合法**调用，整文件匹配会把它
误判成缺陷，也会让「有人把它挪进阅读整页出口」这类改动查不出来。

用法：python3 tools/check_refresh_ghost.py   （0 = 通过）
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
APP_BOOK = ROOT / "main/apps/app_book.c"

fails = []


def bad(msg):
    fails.append(msg)
    print("FAIL: " + msg)


def ok(msg):
    print("ok   " + msg)


def strip_comments(src):
    """把注释替换成等长空格（保留换行），字符串/字符字面量原样保留。

    两个理由：① 本仓库注释极密，且注释里常出现 `{`/`}`（坐标、集合写法），
    按大括号切片会切歪；② 判据只该认**代码**，注释里写着 `update_display_full(`
    不算修好了——「在场 ≠ 生效」在牙自己身上同样成立。
    Two reasons: comments here are dense and carry braces (coordinates, set notation),
    which derails brace slicing; and only code counts - a comment mentioning
    `update_display_full(` is not a fix. "Present is not effective" applies to teeth too.
    """
    out = []
    i, n = 0, len(src)
    state = None  # None | 'line' | 'block' | 'str' | 'chr'
    while i < n:
        c = src[i]
        nxt = src[i + 1] if i + 1 < n else ""
        if state is None:
            if c == "/" and nxt == "/":
                state = "line"
                out.append("  ")
                i += 2
                continue
            if c == "/" and nxt == "*":
                state = "block"
                out.append("  ")
                i += 2
                continue
            if c == '"':
                state = "str"
            elif c == "'":
                state = "chr"
            out.append(c)
            i += 1
            continue
        if state == "line":
            if c == "\n":
                state = None
                out.append(c)
            else:
                out.append(" ")
            i += 1
            continue
        if state == "block":
            if c == "*" and nxt == "/":
                state = None
                out.append("  ")
                i += 2
                continue
            out.append(c if c == "\n" else " ")
            i += 1
            continue
        if c == "\\":
            out.append(c)
            if nxt:
                out.append(nxt)
            i += 2
            continue
        if (state == "str" and c == '"') or (state == "chr" and c == "'"):
            state = None
        out.append(c)
        i += 1
    return "".join(out)


def slice_function(text, name):
    """按大括号配对切出一个函数体（含签名）。找不到返回空串。

    `text` 必须是去注释后的代码：注释里的 `{`/`}` 会把配对算歪，切出一段鬼东西
    ——那正是「靶子是假的」。
    `text` must have comments blanked: braces inside comments skew the pairing and
    the slice becomes a fake target.
    """
    for m in re.finditer(r"^(?:static\s+)?[^\n;{}]*\b" + re.escape(name) + r"\s*\([^;{}]*?\)\s*\{",
                         text, re.M):
        at, depth, quote, escape = m.end(), 1, None, False
        while at < len(text) and depth:
            c = text[at]
            if quote:
                if escape:
                    escape = False
                elif c == "\\":
                    escape = True
                elif c == quote:
                    quote = None
            elif c in "\"'":
                quote = c
            elif c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
            at += 1
        return text[m.start():at]
    return ""


def block_after(src, anchor):
    """从 anchor 起取到与之配对的 `}`，用于判一个 else-if 分支体。"""
    i = src.find(anchor)
    if i < 0:
        return ""
    at = src.index("{", i) + 1
    depth, quote, escape = 1, None, False
    while at < len(src) and depth:
        c = src[at]
        if quote:
            if escape:
                escape = False
            elif c == "\\":
                escape = True
            elif c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
        at += 1
    return src[i:at]


src = strip_comments(APP_BOOK.read_text(encoding="utf-8"))
present = slice_function(src, "present")
if not present:
    bad("present() not found in main/apps/app_book.c - the tooth has no target")
    print()
    print("check_refresh_ghost: 1 FAILED")
    sys.exit(1)

# ---- B79a：阅读视图整页出口 = 整屏 GC16 -----------------------------------
anchor = "else if (s_view == READING)"
body = block_after(present, anchor)
if not body:
    bad("B79a the `else if (s_view == READING)` whole-page exit is gone - re-audit before "
        "trusting the rest (this is the branch that carries open/chapter/ai-page turns)")
elif "update_display_full(" not in body:
    bad("B79a the reader's whole-page exit does not call update_display_full(): a page is "
        "presented without a screen-wide GC16, so the previous page's ink stays")
elif re.search(r"update_display_mode_diff\s*\(", body):
    bad("B79a the reader's whole-page exit is back on update_display_mode_diff(): a "
        "screen-wide differential keeps every unchanged pixel, i.e. every bit of the ghost")
else:
    ok("B79a reader whole-page exit is a screen-wide GC16 (update_display_full)")

# ---- B79b：正文翻页 = 区域全像素 GC16 --------------------------------------
turn = ""
for m in re.finditer(r"if\s*\(\s*s_reader_turn_pending\s*\)\s*\{", present):
    turn = block_after(present[m.start():], "if (s_reader_turn_pending)")
    if "update_display_area_full_with(" in turn:
        break
if not turn:
    bad("B79b no `if (s_reader_turn_pending)` branch found in present() - the body turn "
        "has no dedicated refresh path any more")
elif "update_display_area_full_with(" not in turn:
    bad("B79b the body turn does not call update_display_area_full_with(): under GC16 the "
        "driver's epd_hl_update_area is still differential, so unchanged pixels never run "
        "the waveform and the white base never comes back")
elif not re.search(r"update_display_area_full_with\s*\([^;]*MODE_GC16", turn):
    bad("B79b the body turn calls _area_full but not with MODE_GC16 - the mode is the "
        "other half of the fix")
elif not re.search(r"update_display_area_full_with\s*\([^;]*s_area", turn):
    bad("B79b the body turn no longer targets s_area - a turn must not repaint the whole "
        "screen (footer/status bands are handled by their own strips)")
else:
    ok("B79b body turn is a full-pixel GC16 over s_area (explicit _area_full)")

# ---- B79c：跨视图进出阅读 = APP_REDRAW_FULL -------------------------------
edge = re.search(
    r"if\s*\(\s*s_presented_view\s*!=\s*\(int\)s_view\s*&&\s*\n?\s*"
    r"\(\s*s_view\s*==\s*READING\s*\|\|\s*s_presented_view\s*==\s*READING\s*\)\s*\)\s*"
    r"\n?\s*redraw\s*=\s*APP_REDRAW_FULL\s*;", present)
if not edge:
    bad("B79c the view-edge rule (s_presented_view != s_view AND READING on either side -> "
        "APP_REDRAW_FULL) is gone: entering or leaving the reader falls back to a "
        "differential and the first page keeps the shelf's ink")
else:
    ok("B79c crossing the reader's view edge forces APP_REDRAW_FULL")

# ---- B79d：反向判据——小面积路径必须保持快刷 ------------------------------
footer = block_after(present, "if (s_reader_footer_pending)")
if not footer:
    bad("B79d the footer strip branch is gone - the turn's progress band is unhandled")
elif not re.search(r"MODE_DU", footer) or "progress_rect()" not in footer:
    bad("B79d the footer strip no longer uses the DU fast waveform over progress_rect(): "
        "a 42 px band must not borrow the whole-page cadence")
else:
    ok("B79d footer strip keeps its DU fast path over progress_rect()")

clock = block_after(present, "if (s_reader_clock_pending)")
if not clock:
    bad("B79d the clock strip branch is gone")
elif not re.search(r"update_display_area_diff_with\s*\([^;]*MODE_GL16", clock):
    bad("B79d the clock no longer repaints as a GL16 differential strip: a minute tick must "
        "never pay for a full refresh")
else:
    ok("B79d clock keeps its GL16 differential strip")

print()
if fails:
    print("check_refresh_ghost: %d FAILED" % len(fails))
    sys.exit(1)
print("check_refresh_ghost: all 5 checks passed (B79)")
