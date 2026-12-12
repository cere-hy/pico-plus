#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""54 批 · probe（bionic 单变量 / 蓝牙门 / bulk_io / Sidecar 退役）的结构牙。

只验结构与可复现的静态行为；四问的数值要真机日志。四组：
  A bionic：开书行与每帧 present 行都带状态，主读数帧不会"不知道是哪一档"；
  B 蓝牙：状态机四步都有留痕、壁纸未就绪可拒、拒绝可被基线文件关掉、修后 APK 等就绪；
  C 链路卫生：开书 bulk_io 成对（on 在开书、off 在首帧与关书）；
  D 退役：阅读路径不再启动生成，退役行在场，版本串是本批 probe。

变异模式每次只应精确红一条。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PUSH = ROOT / "components/push_sink/src/push_sink.c"
BOOK = ROOT / "main/apps/app_book.c"
CMAKE = ROOT / "CMakeLists.txt"
MAIN_ACT = ROOT / "tools/android/apk/src/dev/readpico/push/MainActivity.java"

results = []


def check(cid, desc, cond):
    results.append((cid, desc, bool(cond)))


def body(text, start, end):
    i = text.find(start)
    if i < 0:
        return ""
    j = text.find(end, i + len(start))
    return text[i:j if j >= 0 else len(text)]


def load():
    return {
        "push": PUSH.read_text(encoding="utf-8"),
        "book": BOOK.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
        "apk": MAIN_ACT.read_text(encoding="utf-8"),
    }


def run_all(d):
    push, book, cmake, apk = d["push"], d["book"], d["cmake"], d["apk"]

    # ---- A bionic 单变量 ----
    present = body(book, "present draw=%lld(glyph=%lld/other=%lld) display=%lld join=%lld ms bionic=%d",
                   "ttf_probe_glyph_reset();")
    check("54A1", "主读数帧 present 行带 bionic=0/1",
          "bionic=%d" in present and "app_settings_bionic() ? 1 : 0" in present)
    check("54A2", "开书行带 bionic，事件可与帧对表",
          "opened kind=%d chapters=%u pages=%u px=%d bionic=%d" in book)

    # ---- B 蓝牙状态机 + 壁纸门 ----
    check("54B1", "ble 状态机四步都有留痕（connected/mtu/ready/advertising）",
          'ESP_LOGI("ble", "advertising' in push and
          'ble_note(BLE_ST_CONNECTED' in push and
          'ble_note(BLE_ST_READY' in push and
          'BLE_GAP_EVENT_MTU' in push)
    check("54B2", "断开回 OFF，不继承上一轮 READY",
          re.search(r"s_status_subscribed = false;\s*\n\s*s_ble_state = BLE_ST_OFF;", push) is not None)
    check("54B3", "壁纸未 READY 即拒，并打 rejected 行",
          'b->type == PUSH_TYPE_WALLPAPER && ble_gate_on() && s_ble_state != BLE_ST_READY' in push and
          '"wallpaper rejected: not ready' in push and "return PUSH_ERR_BUSY;" in push)
    check("54B4", "同一固件可切修前基线（ble_gate_off 文件）",
          'access("/sdcard/.readpico/ble_gate_off", F_OK)' in push and
          '"gate=%s (%s)"' in push)
    check("54B5", "壁纸起点/终点各一行，字节数可对账",
          '"wallpaper begin bytes=%u' in push and '"wallpaper end ok=1' in push and
          '"wallpaper end ok=0' in push)
    check("54B6", "修后 APK：ready() 取决于本连接的 MTU+服务发现",
          "updateGattReady" in apk and "return gattReady && wpCtrl != null" in apk and
          "mtuDone && svcDone && svcStatus == BluetoothGatt.GATT_SUCCESS" in apk)
    check("54B7", "修后 APK：断连/重连清掉就绪与旧特征",
          apk.count("gattReady = false;") >= 3 and
          re.search(r"if \(newState == BluetoothGatt.STATE_DISCONNECTED\) \{\s*\n\s*// 54", apk) is not None)
    check("54B8", "修后 APK：不靠 sleep 猜时长",
          "Thread.sleep" not in body(apk, "private void updateGattReady()", "private void resetState()"))

    # ---- C 链路卫生 ----
    # 55 批修订：54 的「open_book 直接开表」正是 12 ms 空窗的成因，持有改挂标志后
    # 开表/关表都在首帧 present 内。这里断言的是 55 之后的语义（反向断言，同 52E4 先例）。
    # 55 revision: 54's direct hold in open_book caused the 12 ms window; the hold is now
    # armed as a flag and toggled inside the first frame's present. This asserts the 55
    # semantics (a reversed assertion, same precedent as 52E4).
    check("54C1", "开书只挂首帧标志、不再直接开表（55 修订）",
          "bulk_io_hold(true);" not in body(book, "static bool open_book(app_ctx_t *ctx, const char *path)", "static bool open_requested_book") and
          "if (ok) s_bulk_io_first_frame = true;" in book and
          "if (s_bulk_io_first_frame) {" in book and
          "bulk_io_hold(false);" in body(book, "static void free_book(void) {", "flush_ticket_stats") and
          book.count("bulk_io_hold(false);") >= 3)
    check("54C2", "bulk_io 日志成对可 grep（on/off 同一行格式）",
          '"bulk_io %s (prefill %d)"' in book)
    check("54C3", "首帧后释放，且不重复调用（幂等 guard）",
          "if (s_bulk_io_held == on) return;" in book)

    # ---- D 退役 ----
    check("54D1", "开书不再启动副文件生成，且留退役行",
          "book_sidecar_start(path, ttf_font_path())" not in book and
          "sidecar retired (54)" in book)
    check("54D2", "关书仍先停生成（52E5 的语义不被退役破坏）",
          "book_sidecar_stop();" in body(book, "static void free_book(void) {", "flush_ticket_stats"))
    # 55 起版本号随批次前移；本批只要求它仍在这条 probe 线上。
    # From 55 the version moves with each batch; this only requires staying on the probe line.
    check("54D3", "版本串在本批 probe 线上",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.12\.\d+-probe5\d"\)', cmake) is not None)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()
    run_all(d)

    if args.mutate:
        # 每条变异只动一处，用来证明判据真的咬住行为而不是咬住注释。
        m = {
            "bionic-label": ("book", 'display=%lld join=%lld ms bionic=%d"', 'display=%lld join=%lld ms"'),
            "no-gate": ("push", 'b->type == PUSH_TYPE_WALLPAPER && ble_gate_on() && s_ble_state != BLE_ST_READY',
                        'b->type == PUSH_TYPE_WALLPAPER'),
            "gate-always": ("push", 'ble_gate_on() && s_ble_state', '1 && s_ble_state'),
            "no-retire": ("book", '"sidecar retired (54): no generation on open"', '"open"'),
            "apk-old-ready": ("apk", 'return gattReady && wpCtrl != null && wpData != null && gatt != null;',
                              'return wpCtrl != null && gatt != null;'),
        }
        if args.mutate in m:
            k, old, new = m[args.mutate]
            d[k] = d[k].replace(old, new, 1)
            results.clear()
            run_all(d)

    bad = [r for r in results if not r[2]]
    for cid, desc, ok in results:
        print(("%s %s %s" % ("PASS" if ok else "FAIL", cid, desc)))
    print("\nJUDGEMENT: 54 %d checks, %d failed%s" %
          (len(results), len(bad), (" (mutate=%s)" % args.mutate) if args.mutate else ""))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
