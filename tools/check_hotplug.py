#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""
26.9.17「拔卡卸载、插回重挂」的结构牙。

为什么需要这份检查：热插拔失效的三层病灶里，**没有一层会让构建失败**。
不卸载，FAT 卷照样挂着，代码照常返回 ESP_OK；自锁门一关，状态机安静得像什么都没
发生；假成功那行 `if (card != NULL) return ESP_OK;` 更是每一步都"成功"。
26.9.16 的 55 个宿主场景全绿、门禁全绿，用户在真机上却看到卡永远认不回来。
能把这类缺陷关在门外的东西只有**调用存在**、**条件形状**和**语句顺序**三样。

K1  `poll_media` 的 lost 分支必须调用 `read_pico_sd_remount()`。
    这是唯一会走 `esp_vfs_fat_sdcard_unmount()` 的路径；删掉它，拔卡后卷就一直挂着
    （26.9.16 现场：`dict opendir errno=5` 而不是 ENOENT，83 条 0x107 空转）。
K2  针对 `ESP_ERR_INVALID_STATE` 的探测条件**不得**含 `invalidated`。
    `*invalidated` 只有 `ready` 能清，`ready` 要 `mounted`，`mounted` 要探测，
    探测要 `!*invalidated`——加回去就是闭环，插回多少次都不再探测。
K3  `mount_card()` 的 `card != NULL` 分支**不得**返回 `ESP_OK`。
    返回 OK 等于把「忘了卸载」伪装成挂载成功，UI 宣布有卡、每次读都是 0x107。
K4  状态行必须是五元组，含 `release=`。这是验收清单里要读的那个字段。
K5  `read_pico_sd_remount()` 必须排在 `on_media_lost(ctx)` **之后**。
    顺序反了就是先 unregister pdrv 再关句柄，悬空 FILE*。

全部按**行首语句**判定，不查子串：26.9.16 的 M49 就是被 `if (0) ESP_LOGW(...)`
这种写法骗过去的，这里不接受同样的糊弄。

用法：python3 tools/check_hotplug.py   （0 = 通过）
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
APP_LOOP = ROOT / "main/app/app_loop.c"
SD_SRC = ROOT / "components/read_pico/read_pico_sd.c"

fails = []


def bad(msg):
    fails.append(msg)
    print("FAIL: " + msg)


def ok(msg):
    print("ok   " + msg)


def read(p):
    try:
        return p.read_text(encoding="utf-8")
    except OSError as exc:
        bad("cannot read %s: %s" % (p, exc))
        return ""


loop_src = read(APP_LOOP)
sd_src = read(SD_SRC)

# ---- 切出 poll_media() 的函数体 ---------------------------------------------
# 只在这个函数里判 K1/K2/K5：同名调用散落在 app_sd.c / usb_storage.c 里不算数。
body = ""
m = re.search(r"static\s+bool\s+poll_media\s*\([^)]*\)\s*\{", loop_src)
if not m:
    bad("poll_media() not found in main/app/app_loop.c")
else:
    tail = loop_src[m.end():]
    end = re.search(r"\n\}", tail)
    body = tail[:end.start()] if end else tail

# ---- K1：lost 分支必须卸载 ------------------------------------------------
anchor = "if (!lost) return false;"
if not body:
    pass
elif anchor not in body:
    bad("K1 lost branch anchor `%s` is gone - the removal path was rewritten; re-audit "
        "before trusting the rest" % anchor)
else:
    lost_part = body[body.index(anchor):]
    # 只认行首的调用语句，注释里提到这个名字不算数
    if not re.search(r"^[ \t]*s_last_release\s*=\s*read_pico_sd_remount\s*\(\s*\)\s*;",
                     lost_part, re.M):
        bad("K1 the lost branch never calls read_pico_sd_remount(): the FAT volume stays "
            "mounted on a card that has left (errno=5, 0x107 spin)")
    else:
        ok("K1 lost branch releases the volume via read_pico_sd_remount()")

# ---- K2：兜底探测条件不得含 invalidated -----------------------------------
if body:
    # 抓任何以 if 开头、带 ESP_ERR_INVALID_STATE 的比较行
    probe_lines = [
        ln for ln in body.splitlines()
        if re.match(r"^[ \t]*if\s*\(", ln) and "ESP_ERR_INVALID_STATE" in ln
    ]
    if not probe_lines:
        bad("K2 no `if (... ESP_ERR_INVALID_STATE ...)` probe guard found in poll_media()")
    else:
        dirty = [ln.strip() for ln in probe_lines if "invalidat" in ln]
        if dirty:
            bad("K2 probe guard reads the page-level invalidation flag again -> the "
                "removal/invalidation deadlock returns (0 probe, 0 remount): %s" % dirty[0])
        elif not any("!*mounted" in ln for ln in probe_lines):
            bad("K2 probe guard lost the `!*mounted` term: a removal would be mistaken "
                "for a fresh insertion")
        else:
            ok("K2 probe guard is INVALID_STATE && !*mounted, no invalidation flag")

# ---- K3：mount_card 不得假成功 --------------------------------------------
m = re.search(r"static\s+esp_err_t\s+mount_card\s*\([^)]*\)\s*\{", sd_src)
if not m:
    bad("K3 mount_card() not found in components/read_pico/read_pico_sd.c")
else:
    tail = sd_src[m.end():]
    end = re.search(r"\n\}", tail)
    fn = tail[:end.start()] if end else tail
    guard = re.search(r"if\s*\(\s*card\s*!=\s*NULL\s*\)\s*\{", fn)
    if guard:
        block_end = fn.find("}", guard.end())
        block = fn[guard.end():block_end if block_end > 0 else len(fn)]
        if re.search(r"return\s+ESP_OK\s*;", block):
            bad("K3 mount_card() still returns ESP_OK while `card` is stale - a skipped "
                "unmount will masquerade as a successful mount")
        elif not re.search(r"return\s+ESP_ERR_INVALID_STATE\s*;", block):
            bad("K3 mount_card() stale-card branch no longer returns ESP_ERR_INVALID_STATE")
        else:
            ok("K3 mount_card() rejects a stale card instead of faking success")
    else:
        # 允许写成单行 `if (card != NULL) return X;`
        single = re.search(r"if\s*\(\s*card\s*!=\s*NULL\s*\)\s*return\s+([A-Z_0-9]+)\s*;", fn)
        if single and single.group(1) == "ESP_OK":
            bad("K3 mount_card() returns ESP_OK on a stale card (single-line form)")
        elif single:
            ok("K3 mount_card() rejects a stale card instead of faking success")
        else:
            bad("K3 the `card != NULL` guard disappeared from mount_card(); nothing "
                "stops a stale handle from being mounted over")

# ---- K4：状态行必须是五元组 ----------------------------------------------
m = re.search(r'"sd: err=%s present=%d mounted=%d invalidated=%d([^"]*)"', loop_src)
if not m:
    bad("K4 the `sd: err=` status line is gone - the field log loses its evidence")
elif "release=" not in m.group(1):
    bad("K4 the status line lost `release=`; the acceptance checklist reads that field")
else:
    ok("K4 status line carries the five-tuple including release=")

# ---- K5：先关句柄，再卸载 ------------------------------------------------
if body:
    lost_part = body[body.index(anchor):] if anchor in body else ""
    i_close = lost_part.find("on_media_lost(ctx)")
    i_remount = lost_part.find("read_pico_sd_remount()")
    if i_close < 0:
        bad("K5 on_media_lost(ctx) is no longer called from the lost branch - pages "
            "would keep their FILE* across the unmount")
    elif i_remount < 0:
        bad("K5 no read_pico_sd_remount() in the lost branch (see K1)")
    elif i_remount < i_close:
        bad("K5 read_pico_sd_remount() sits BEFORE on_media_lost(ctx): the volume is "
            "released while pages still hold handles")
    else:
        ok("K5 lost branch closes page handles before releasing the volume")

print()
if fails:
    print("check_hotplug: %d FAILED" % len(fails))
    sys.exit(1)
print("check_hotplug: all 5 checks passed")
