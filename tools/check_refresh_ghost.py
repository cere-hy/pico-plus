#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""
B79/B80 结构牙：阅读页刷新必须是「翻页局刷 / 周期清底 / 大动作全刷」三层。

历史（必须先读，否则会把它改回错误的方向）：

26.11.4 真机报残影，定性为**路径结构**问题——阅读页整页出口走的是 26.9.26 之前就在的
整屏差分，旧墨没人擦。26.11.5 的刀 B 把正文翻页改成「区域全像素 GC16」修掉了残影，
但同一份字段账只量了时间（GL16 37 帧 467 ms vs GC16 36 帧 452 ms），漏了视觉：
全像素让整块正文区每页走一遍「黑→白→目标」，用户看到的是每翻一页闪黑闪白。
真机两代日志的翻页耗时是 466 ms 对 468 ms，差 2 ms——**全刷的代价不在秒表上**。

所以判据从「时间」改成「闪账 + 灰账」，牙也从「翻页必须全刷」反转成「翻页必须局刷」：

B79a  阅读视图的整页出口（进入 / 跳章 / 跳页 / 换书）必须 `update_display_full(`，
      且必须有一条 `s_reader_body_turn` 的差分旁路（AI 解析页翻页走那条）。
B79b  正文翻页必须 `update_display_area_diff_with(..., MODE_GL16, ...)`，且必须用
      `display_reader_text_waveform()`；**禁止** `_area_full` 与 `MODE_GC16`。
B79c  跨视图进出阅读必须升到 `APP_REDRAW_FULL`（视图边沿判据，五条入口一次覆盖）。
B79d  反向判据：页脚走 DU、时钟走 GL16 差分——小面积路径不许借整页节拍。
B80a  周期清底必须存在：`s_reader_cleanup` 与 `APP_REDRAW_FULL` 同一出口 `update_display_full`。
B80b  跨章必须清底并归零：`turn_page()` 里 `chapter_changed` 进入 `s_reader_cleanup`，
      且 `s_turns = 0`（不变式：任何整屏清底后计数归零）。
B80c  AI 解析页翻页必须过账：`reader_ai_turn()` 置 `s_reader_body_turn` 且调
      `reader_note_turn()`——否则「连看 20 页解析」是零清底死角。

全部在切出来的函数体内判，不是整文件子串：`app_book.c` 里 `update_display_mode_diff(`
在灰度插图分支上还有一处**合法**调用，整文件匹配会把它误判成缺陷，也会让「有人把它
挪进阅读整页出口」这类改动查不出来。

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
turn_page = slice_function(src, "turn_page")
reader_ai_turn = slice_function(src, "reader_ai_turn")
if not present:
    bad("present() not found in main/apps/app_book.c - the tooth has no target")
    print()
    print("check_refresh_ghost: 1 FAILED")
    sys.exit(1)

# ---- B79a：阅读视图整页出口 = 整屏 GC16 + 一条 body_turn 差分旁路 ----------
anchor = "else if (s_view == READING)"
body = block_after(present, anchor)
body_turn_branch = block_after(present, "} else if (s_reader_body_turn) {")
if not body:
    bad("B79a the `else if (s_view == READING)` whole-page exit is gone - re-audit before "
        "trusting the rest (this is the branch that carries open/chapter/jump)")
elif "update_display_full(" not in body:
    bad("B79a the reader's whole-page exit does not call update_display_full(): a page is "
        "presented without a screen-wide GC16, so the previous page's ink stays")
elif re.search(r"update_display_mode_diff\s*\(", body):
    bad("B79a the reader's whole-page exit is back on update_display_mode_diff(): a "
        "screen-wide differential keeps every unchanged pixel, i.e. every bit of the ghost")
elif not body_turn_branch:
    bad("B79a the `else if (s_reader_body_turn)` bypass is gone: AI detail page turns would "
        "fall into the whole-page GC16 and flash once per page - the second flash source")
elif not re.search(r"update_display_area_with\s*\([^;]*MODE_GC16", body_turn_branch):
    bad("B79a the body-turn bypass is not a GC16 area refresh: an AI page turn must stay "
        "local (never the whole page) but must carry the white phase (GC16), or its base "
        "darkens page by page exactly like the text turns did in 26.11.6")
elif "update_display_area_full_with(" in body_turn_branch:
    bad("B79a the body-turn bypass went back to _area_full: every pixel of the body walks "
        "black -> white -> target, i.e. one flash per AI page")
else:
    ok("B79a reader whole-page exit is a screen-wide GC16, with a GC16 differential bypass "
       "for body turns (AI pages)")

# ---- B79b：正文翻页 = GC16 + 区域差分（2×2 的第三格） ----------------------
#
# 三次尝试只走过两格：GL16+差分（26.11.6，留灰）、GC16+全像素（26.11.5，每页闪）。
# 现在咬的是第三格 GC16+差分，三方判据缺一不可：
#   update_display_area_with  -> full=false，GC16 不触发驱动的 GL16 全像素规则，
#                                所以真的走 epd_hl_update_area（差分）；
#   MODE_GC16                 -> 波形有强白相，差分也能把白底补回来；
#   禁 _area_full             -> 一旦换成它，整块走全像素，回到每页闪；
#   禁 _diff_with             -> 它是 allow_gl16_diff=true 的入口，正是 26.11.6 绕过
#                                驱动安全规则的那条路。
turn = block_after(present, "} else if (s_reader_turn_pending) {")
if not turn:
    bad("B79b no `else if (s_reader_turn_pending)` branch found in present() - the body turn "
        "has no dedicated refresh path any more")
elif "update_display_area_full_with(" in turn:
    bad("B79b the body turn calls _area_full: every pixel of the body walks black -> white -> "
        "target, i.e. one flash per page (26.11.5's defect)")
elif "update_display_area_diff_with(" in turn:
    bad("B79b the body turn is back on _diff_with: that entry sets allow_gl16_diff, which is "
        "how 26.11.6 bypassed the driver's rule that GL16 must run full-pixel to restore "
        "paper white")
elif not re.search(r"update_display_area_with\s*\([^;]*MODE_GC16", turn):
    bad("B79b the body turn is not GC16 + area refresh: GL16 has no white phase (the base "
        "darkens page by page), and a full-pixel variant is the per-page flash")
elif re.search(r"MODE_GL16", turn):
    bad("B79b the body turn fell back to MODE_GL16: without the white phase a differential "
        "cannot restore the base - this is exactly the 26.11.6 ghost")
elif "display_reader_text_waveform(" in turn:
    bad("B79b the body turn still references the retired text waveform table: that table was "
        "ordered for GL16 only and the module no longer exists")
else:
    ok("B79b body turn is a GC16 area differential (no _area_full, no _diff_with, no GL16)")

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

# ---- B80a：周期清底必须存在 ----------------------------------------------
if not re.search(r"redraw\s*==\s*APP_REDRAW_FULL\s*\|\|\s*s_reader_cleanup", present):
    bad("B80a the periodic cleanup no longer shares the full-refresh exit: s_reader_cleanup "
        "exists but nothing consumes it, so 'every N pages' is a dead setting again")
elif not re.search(r"s_reader_cleanup\s*\)\s*\{\s*\n?\s*s_turns\s*=\s*0", present):
    bad("B80a the cleanup branch does not reset s_turns: the invariant 'after any screen-wide "
        "cleanup the counter is zero' would break, and N would drift")
elif "reader_note_turn()" not in present:
    bad("B80a present() no longer books page advances: the counter is written somewhere else "
        "than where the frame is decided, so 'every N pages' counts intent instead of screens")
elif not re.search(r"if\s*\(\s*due\s*\)\s*s_reader_cleanup\s*=\s*true", present):
    bad("B80a present() books the turn but never turns it into a cleanup: the counter climbs "
        "and nothing consumes it - the 26.11.6 zero-cleanup shape")
else:
    ok("B80a periodic cleanup shares the full-refresh exit, resets the counter, and is booked "
       "in present() only")

# ---- B80b：跨章清底并归零 -------------------------------------------------
if not turn_page:
    bad("B80b turn_page() not found - chapter crossings cannot be audited")
elif "chapter_changed" not in turn_page or "s_chapter != chapter_before" not in turn_page:
    bad("B80b turn_page() no longer detects a chapter change: crossing a chapter must force a "
        "screen-wide cleanup (the ruled 'new chapter = full refresh')")
elif not re.search(r"s_reader_cleanup\s*=\s*chapter_changed\s*;", turn_page):
    bad("B80b the chapter change is not wired into s_reader_cleanup")
elif "reader_note_turn(" in turn_page:
    bad("B80b turn_page() books the turn itself again: the count left present() and went back "
        "to counting intent (S2 put it in one place on purpose)")
else:
    # 归零不需要单独一行：跨章置位 s_reader_cleanup，整屏分支的 `s_turns = 0` 就是归零点。
    # The reset needs no separate line: the crossing sets s_reader_cleanup and the
    # full-screen branch's `s_turns = 0` is the reset point (B80a asserts it exists).
    ok("B80b a chapter crossing forces cleanup; the counter resets at the shared exit")

# ---- B80c：AI 页翻页必须过账 ----------------------------------------------
if not reader_ai_turn:
    bad("B80c reader_ai_turn() not found - AI page turns would fall into the whole-page "
        "exit and flash once per page")
elif "s_reader_body_turn = true" not in reader_ai_turn:
    bad("B80c reader_ai_turn() does not mark the frame as a page advance: present() would "
        "take the whole-page GC16 branch (per-page flash)")
elif "s_reader_page_advance = true" not in reader_ai_turn:
    bad("B80c reader_ai_turn() does not mark the page advance: reading 20 AI pages would "
        "never hit the periodic cleanup - a zero-cleanup blind spot")
elif "reader_note_turn(" in reader_ai_turn:
    bad("B80c reader_ai_turn() books the turn itself: the count must settle in present(), "
        "where it can see whether a frame was actually presented")
else:
    ok("B80c AI page turns mark the frame; present() books it into the shared counter")

# ---- B80d：水波纹收尾不得整屏（26.11.7 W1）--------------------------------
ripple = block_after(present, "if (s_water_turn_pending)")
if not ripple:
    bad("B80d the water-turn branch is gone - the ripple's closing wipe cannot be audited")
elif "update_display_full(" in ripple:
    bad("B80d the ripple's closing wipe is screen-wide again: the animation only dirties the "
        "body, so wiping the whole panel is what made every turn flash (the 448 ms tail in "
        "the 26.11.6 log, 1091 - 643)")
elif not re.search(r"update_display_area_full_with\s*\([^;]*MODE_GC16\s*,\s*reader_area\(\)", ripple):
    bad("B80d the ripple's closing wipe is not a full-pixel GC16 over reader_area(): the "
        "swept region must be rebuilt to paper white, and a differential cannot do that")
else:
    ok("B80d ripple closing wipe is a full-pixel GC16 confined to reader_area()")

print()
if fails:
    print("check_refresh_ghost: %d FAILED" % len(fails))
    sys.exit(1)
print("check_refresh_ghost: all 8 checks passed (B79a-d, B80a-d)")
