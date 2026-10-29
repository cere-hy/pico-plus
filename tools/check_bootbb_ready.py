#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""
26.9.18「黑匣子必须吐得出来、日志必须说人话」的结构牙。

为什么需要这份检查：26.9.17 真机暴露的两类问题，都属于「代码照样跑、结果照样对，
但证据链断了」——黑匣子 13.8 s 才吐，是因为它的出口被 `app_time_service_poll()`
的「10 s 无输入」门控卡住；`sd: probe start` 一行永远打不出来，是因为判据写反了，
成功启动恰恰进入不打印的分支。这两种缺陷都不会让任何断言变红，只能靠结构牙钉。

B6  `pico_bootbb_poll()` 必须被**主循环**调用，且**不得**再出现在
    `time_service.c` 的 `boot_probe()` 里。26.9.15 实测 13.8 s 才吐：出口挂在
    「无触摸且距上次输入 ≥ 10 s」的分支后面，用户一直摸屏就永远轮不到它。
B7  采样周期必须是 50 ms。200 ms 抓不住连续分配——26.9.17 现场那 1 KB 是 1 ms 内
    掉的，200 ms 只能看到「有过这么一回事」，看不到它和谁相邻。
B8  `delta` 必须**逐段**列，不能只报最大一次。26.9.17 的两块 1 KB 是先后两次掉的，
    只报最大那块等于把另一次藏起来，逼得账要手算才知道是 −2,048。
B9  `mount_card()` 必须有 SD_STAGE 三段打点（进入 / 进 VFS 挂载 / 返回）。插回到
    挂载完成固定 4.0 s，而驱动日志只到 `input line delay`，之后那段 3.5 s 是黑盒。
B10 `sd: probe start` 必须**无条件**打印（N1）。26.9.17 写成
    `if (perr != ESP_ERR_NOT_FINISHED)` 才打——而成功启动恰恰返回 NOT_FINISHED，
    于是这条日志只在失败时出现，验收清单却让人去找它。
B11 `release=` 必须映射成 ok/fail/`-`（N2）。26.9.17 直接印 `esp_err_to_name()`，
    插回成功后仍挂着上一轮的 NOT_FOUND，读起来像「卸载一直失败」。

用法：python3 tools/check_bootbb_ready.py   （0 = 通过）
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
APP_LOOP = ROOT / "main/app/app_loop.c"
TIME_SERVICE = ROOT / "main/time_service.c"
BOOTBB_C = ROOT / "components/pico_heapdiag/pico_bootbb.c"
BOOTBB_H = ROOT / "components/pico_heapdiag/include/pico_bootbb.h"
SD_C = ROOT / "components/read_pico/read_pico_sd.c"

fails = []


def bad(msg):
    fails.append(msg)
    print("FAIL: " + msg)


def read(p):
    try:
        return p.read_text(encoding="utf-8")
    except OSError as exc:
        bad("cannot read %s: %s" % (p, exc))
        return ""


app_loop = read(APP_LOOP)
time_service = read(TIME_SERVICE)
bootbb_c = read(BOOTBB_C)
bootbb_h = read(BOOTBB_H)
sd_c = read(SD_C)


# ---- B6：出口必须在主循环，且不许留在 idle 门控后面 ---------------------------
# 位置检查是序级的：`pico_bootbb_poll();` 必须出现在 500 ms 块（
# `ctx.now_ms - last_network_poll_ms >= 500`）内部，且在
# `app_time_service_poll(` 之前——那条调用带着 `!touch.touched && ... >= 10000`
# 的门控，排在它后面就等于又被门控一次。
m = re.search(r"ctx\.now_ms\s*-\s*last_network_poll_ms\s*>=\s*500\)\s*\{", app_loop)
if not m:
    bad("B6 cannot find the 500 ms poll block in app_loop.c")
else:
    tail = app_loop[m.end():]
    # 只留代码行：块里那段解释性注释本身就提到了 `app_time_service_poll()`，
    # 直接 find 会命中注释而不是调用。
    code_tail = "\n".join(ln for ln in tail.splitlines() if not ln.strip().startswith("//"))
    poll_at = code_tail.find("pico_bootbb_poll();")
    tsvc_at = code_tail.find("app_time_service_poll(")
    if poll_at < 0:
        bad("B6 pico_bootbb_poll() is not called from the main loop's 500 ms block")
    elif tsvc_at >= 0 and poll_at > tsvc_at:
        bad("B6 pico_bootbb_poll() sits AFTER app_time_service_poll(), which is gated on "
            "10 s without input - that is exactly the 13.8 s spill of 26.9.15")
    else:
        # 门控检查：poll 那一行本身不许带条件（`if (...) pico_bootbb_poll();`）。
        line_start = code_tail.rfind("\n", 0, poll_at) + 1
        line_end = code_tail.find("\n", poll_at)
        line = code_tail[line_start:line_end if line_end >= 0 else len(code_tail)].strip()
        if line != "pico_bootbb_poll();":
            bad("B6 pico_bootbb_poll() is not an unconditional statement (found: %r): a user "
                "who keeps touching the screen would starve the spill" % line)

if re.search(r"\bpico_bootbb_poll\(\)\s*;", time_service):
    bad("B6 pico_bootbb_poll() is still called from time_service.c; it must live in the "
        "main loop only, otherwise the idle gate can still starve it")


# ---- B7：采样周期 50 ms -------------------------------------------------------
m = re.search(r"#define\s+PICO_BOOTBB_PERIOD_US\s+(\d+)", bootbb_h)
if not m:
    bad("B7 PICO_BOOTBB_PERIOD_US is not defined")
elif int(m.group(1)) != 50000:
    bad("B7 PICO_BOOTBB_PERIOD_US is %s us, must be 50000 (50 ms): 200 ms cannot resolve "
        "consecutive allocations" % m.group(1))


# ---- B8：delta 逐段列 ---------------------------------------------------------
# 两条分支都必须存在（26.9.16 的 H9 教训：只查一个子串，改掉另一条仍然通过）。
if 'cut %u: largest' not in bootbb_c:
    bad("B8 pico_bootbb.c has no per-cut line ('cut %u: largest ...'); the 26.9.17 ledger "
        "needed two cuts and only got the biggest")
if "delta: none" not in bootbb_c:
    bad("B8 pico_bootbb.c lost the 'delta: none' branch")
# 旧的「只报最大一次」实现用一个 best 变量挑最大值，必须已经消失。
if re.search(r"\bbest\s*=\s*d\s*;", bootbb_c):
    bad("B8 the old largest-only delta (best = d) is still present")


# ---- B9：mount_card 三段打点 --------------------------------------------------
if not re.search(r"static\s+esp_err_t\s+mount_card\s*\(", sd_c):
    bad("B9 cannot find mount_card() in read_pico_sd.c")
else:
    body_start = sd_c.find("static esp_err_t mount_card(")
    body = sd_c[body_start:body_start + 6000]
    # stage 3 的写法是 `(uint8_t)(3u | (err == ESP_OK ? 0x80u : 0u))`——阶段号套在
    # 强制转换里，所以不能要求它紧跟逗号，只在该 note 的实参窗口里找这个数字。
    for stage in ("1", "2", "3"):
        pat = r"pico_bootbb_note\(\s*PICO_BOOTBB_NOTE_SD_STAGE\s*,"
        found = False
        for mm in re.finditer(pat, body):
            seg = body[mm.end():mm.end() + 140]
            if re.search(r"(?<![0-9a-fA-Fx])%su?(?![0-9a-fA-F])" % stage, seg):
                found = True
                break
        if not found:
            bad("B9 mount_card() has no SD_STAGE note for stage %s" % stage)
    if body.count("PICO_BOOTBB_NOTE_SD_STAGE") < 3:
        bad("B9 mount_card() carries fewer than 3 SD_STAGE notes")


# ---- B10：probe start 无条件 --------------------------------------------------
if "sd: probe start ok" not in app_loop:
    bad("B10 the 'sd: probe start ok' line is missing: NOT_FINISHED is the SUCCESS return "
        "of read_pico_sd_start_probe(), so a `!= NOT_FINISHED` guard makes the line dead")
else:
    # 行级：`read_pico_sd_start_probe()` 之后 14 行内，不许出现把它反过来的判据。
    # 认准 poll_media 里那一处：字体重试分支也调 start_probe()，只是不接返回值，
    # 从第一处开窗会截在完全无关的代码上（M62 第一版就是这么活下来的）。
    # Anchor on the poll_media call: the font-retry branch calls start_probe() too, and it
    # discards the result. Opening the window at the first hit lands in unrelated code -
    # which is exactly how v1 of M62 survived.
    idx = app_loop.find("esp_err_t perr = read_pico_sd_start_probe();")
    window = app_loop[idx:idx + 1400] if idx >= 0 else ""
    if idx < 0:
        bad("B10 cannot find `esp_err_t perr = read_pico_sd_start_probe();` in app_loop.c")
    # 注释里必须允许出现这个判据——26.9.18 就是靠那条注释记住 26.9.17 怎么错的。
    # 所以先剥掉整行注释，只在**可执行代码**里找。
    # The comment MUST be allowed to spell the wrong predicate out - that is how 26.9.18
    # remembers what 26.9.17 did. Strip comment lines and look at executable code only.
    window_code = "\n".join(ln for ln in window.splitlines()
                            if not ln.strip().startswith("//"))
    if idx >= 0 and re.search(r"perr\s*!=\s*ESP_ERR_NOT_FINISHED", window_code):
        bad("B10 the probe-start log is still gated on `perr != ESP_ERR_NOT_FINISHED`: "
            "that makes it print only on failure, never on success")
    if re.search(r"if\s*\(\s*!changed\s*\)", window_code):
        bad("B10 the probe-start log is inverted against `changed`")


# ---- B11：release= 映射 -------------------------------------------------------
if re.search(r"release=%s\"[^;]*esp_err_to_name\(s_last_release\)", app_loop, re.S):
    bad("B11 `release=` still prints esp_err_to_name(s_last_release): after a successful "
        "re-mount it keeps showing the previous NOT_FOUND, which reads like a failure")
# 三态必须都在格式串的实参窗口里：`-`（无记录）/ ok / fail。写成内联三元，
# 所以按字面量找，而不是找某个变量名。
if "release=%s" not in app_loop:
    bad("B11 the release= field is gone from the sd state line")
else:
    seg = app_loop[app_loop.find("release=%s"):][:1200]
    for lit, why in (('"-"', "no-record"), ('"ok"', "success"), ('"fail"', "failure")):
        if lit not in seg:
            bad("B11 release= does not map the %s state (%s)" % (lit, why))
    if not re.search(r"s_release_known", app_loop):
        bad("B11 s_release_known is missing: without it `release=` never returns to `-` "
            "once the card is back")


if fails:
    print("check_bootbb_ready: %d failure(s)" % len(fails))
    sys.exit(1)

print("check_bootbb_ready: PASS (B6 outlet in main loop, B7 50 ms, B8 per-cut delta, "
      "B9 three stage notes, B10 unconditional probe start, B11 release mapping)")
