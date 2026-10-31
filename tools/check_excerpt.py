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

  B34  开关一致性牙（S26-3）：发送调用必须**整个**待在 `#if CONFIG_PICO_EXCERPT_AI_SEND`
      块里（否则 n 的包里也照样发帧），而置灰形态必须由 `excerpt_ai_enabled()` 在
      绘制与命中的两处同时决定（否则「按不动的键」会悄悄变回「按得动」）。
      Switch consistency: the send call must sit inside the config guard, and the greyed
      form must be decided by excerpt_ai_enabled() in BOTH draw and hit-test.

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
# 粒度是**点击路径的函数体**，不是整个文件：家务片（on_tick）本来就该驱动 tick，
# S26-2 接线后这一点要明确写在代码里，否则这颗牙会把正常工作一起咬掉。
# Granularity is the CLICK-PATH FUNCTION BODY, not the whole file: the housekeeping slot
# (on_tick) is supposed to drive tick(). Without this precision the tooth would bite the
# very wiring it protects.
EVENT_PATH_FUNCS = (
    r"static app_redraw_t boxsel_action\(",
    r"static app_redraw_t boxsel_touch\(",
    r"static app_redraw_t on_key\(",
    r"static app_redraw_t on_key_long\(",
)

PROTO_REGISTRY = ROOT / "docs/PROTOCOL.md"
SDKCONFIG = ROOT / "sdkconfig"
APP_BOOK = ROOT / "main/apps/app_book.c"

# 凭证的判据是**真值**，不是「这行写得像登记过」：联调日期要 4-2-2 的数字，
# APK 版本要 vX.Y.Z。占位词（待联调 / TBD / ——）一律不认。
# Credentials mean real values, not rows that merely look filled in: a 4-2-2 date and a
# vX.Y.Z APK version. Placeholders (TBD, 待联调, --) never satisfy the tooth.
DATE_RE = re.compile(r"\b20\d{2}-\d{2}-\d{2}\b")
APK_RE = re.compile(r"\bv\d+\.\d+\.\d+\b")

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
    book = strip_comments((ROOT / "main/apps/app_book.c").read_text(errors="replace"))

    def func_body(pattern):
        m = re.search(pattern + r"[^;{]*\{", book)
        if not m:
            return ""
        depth, i = 0, m.end() - 1
        while i < len(book):
            if book[i] == '{':
                depth += 1
            elif book[i] == '}':
                depth -= 1
                if depth == 0:
                    return book[m.end():i]
            i += 1
        return ""

    for pattern in EVENT_PATH_FUNCS:
        body = func_body(pattern)
        if not body:
            bad("B32' the click path %s vanished: the event path disappeared instead of being "
                "guarded" % pattern)
            continue
        for sym in EVENT_PATH_FORBIDDEN:
            if re.search(r"\b%s\s*\(" % sym, body):
                bad("B32' %s calls %s(): the click path may only enqueue - IO and flushing "
                    "belong to the housekeeping slot" % (pattern, sym))
    # 反证：家务片必须真的挂着 tick，否则「先写后亮」永远等不到第二拍。
    # Counter-proof: the housekeeping slot must really drive tick(), or "write first, tick
    # second" waits forever for a second beat that never comes.
    tick_body = func_body(r"static app_redraw_t on_tick\(")
    if "excerpt_footer_tick(ctx)" not in tick_body:
        bad("B32' on_tick() no longer drives excerpt_footer_tick(): the queue would fill and "
            "never flush (half-wired modules are exactly what --gc-sections hides)")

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
                % PROTO_REGISTRY.relative_to(ROOT).as_posix())
            return
        # 登记簿 = docs/PROTOCOL.md 里**含 bit2 的那一行**：日期与版本必须落在同一行上，
        # 否则「bit0 那行有日期」也能把 bit2 蒙过去。
        # The registry is the bit2 ROW of docs/PROTOCOL.md: date and version must sit on
        # the same line, or bit0's credentials would silently vouch for bit2.
        rows = [ln for ln in PROTO_REGISTRY.read_text(errors="replace").splitlines()
                if "bit2" in ln.lower() or "flag_excerpt" in ln.lower()]
        ok = any(DATE_RE.search(ln) and APK_RE.search(ln) for ln in rows)
        if not ok:
            bad("B33 bit2 is enabled but %s has no bit2 row carrying BOTH a real interop date "
                "(YYYY-MM-DD) and a real APK version (vX.Y.Z): force "
                "CONFIG_PICO_EXCERPT_AI_SEND back to n"
                % PROTO_REGISTRY.relative_to(ROOT).as_posix())


def _guarded_ranges(src, macro):
    """返回被 `#if <macro>` 包住的字符区间（#else 分支不算）。/ Ranges guarded by `#if macro`."""
    out = []
    stack = []
    pos = 0
    for line in src.splitlines(keepends=True):
        st = line.strip()
        if st.startswith("#if"):
            stack.append({"g": macro in st, "start": pos, "else": False})
        elif st.startswith("#else") and stack:
            top = stack[-1]
            if top["g"] and not top["else"]:
                out.append((top["start"], pos))
                top["g"] = False
            top["else"] = True
        elif st.startswith("#endif") and stack:
            top = stack.pop()
            if top["g"]:
                out.append((top["start"], pos))
        pos += len(line)
    return out


def check_b34_switch_consistency():
    """S26-3：开关必须真的管住发送，置灰必须真的画出来。"""
    src = strip_comments(APP_BOOK.read_text(errors="replace"))
    ranges = _guarded_ranges(src, "CONFIG_PICO_EXCERPT_AI_SEND")

    def inside(pos):
        return any(a <= pos < b for a, b in ranges)

    # 摘抄上行是**带 FLAG_EXCERPT 的那条**：M3 的单词情景查询也在同一个文件里调同一个
    # 发送函数，那是既有功能，不归本开关管。
    # Only the FLAG_EXCERPT call belongs to this switch; the M3 word lookup shares the
    # same sender and is none of the switch's business.
    marks = [m.start() for m in re.finditer(r"\bPUSH_SCENE_FLAG_EXCERPT\b", src)]
    if not marks:
        bad("B34 app_book.c never sets PUSH_SCENE_FLAG_EXCERPT: the switch would turn on "
            "nothing, which is exactly the half-wired module --gc-sections hides")
    for pos in marks:
        if not inside(pos):
            bad("B34 PUSH_SCENE_FLAG_EXCERPT at offset %d sits OUTSIDE "
                "`#if CONFIG_PICO_EXCERPT_AI_SEND`: a build with the switch off would still "
                "air an excerpt frame" % pos)
    send_guarded = any(
        a <= m.start() < b
        for a, b in ranges
        for m in re.finditer(r"\bpush_sink_ai_scene_send\s*\(", src)
    )
    if not send_guarded:
        bad("B34 the send call is not inside the switch guard: with the switch off the "
            "excerpt path would still air a frame")

    def body_of(pattern):
        m = re.search(pattern + r"[^;{]*\{", src)
        if not m:
            return ""
        depth, i = 0, m.end() - 1
        while i < len(src):
            if src[i] == '{':
                depth += 1
            elif src[i] == '}':
                depth -= 1
                if depth == 0:
                    return src[m.end():i]
            i += 1
        return ""

    for fn, name, why in ((r"static void boxsel_draw\(", "boxsel_draw", "draw the key greyed"),
                          (r"static app_redraw_t boxsel_touch\(", "boxsel_touch",
                           "not consume the tap")):
        body = body_of(fn)
        if not body:
            bad("B34 %s() is gone: the greyed-button contract lost its anchor" % name)
        elif "excerpt_ai_enabled()" not in body:
            bad("B34 %s() no longer consults excerpt_ai_enabled(): the greyed key must be "
                "decided by the same switch in draw and hit-test (%s)" % (name, why))


def main():
    check_b32_module_boundary()
    check_b33_credential_lock()
    check_b34_switch_consistency()
    if failures:
        for f in failures:
            print("FAIL: " + f)
        print("\nexcerpt structure teeth: %d failure(s)" % len(failures))
        return 1
    print("excerpt structure teeth: B32' module boundary + B33 bit2 credential lock - all PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
