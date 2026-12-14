#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""62b 批 · 封面队列停摆兜底 + SD 扫描互斥 + 诊断落行 的结构牙。

62 批真机判读（test.txt / 1,330 行）给出的时间线是这条缺陷的唯一证据：

  19.611 s 进书架，9 格全部 pending
  25.193 s `space scan: ESP_OK in 3680 ms`        ← 遍历整张 FAT，实测 3.68 s 占卷锁
  67.212 s 退出书架                               ← 中间 42 s 一行日志没有、一格没出
  72.845 s 再进书架，9 格 `cover retry n=1`        ← 说明 take 从头到尾没拿到过终态

对照组 61 批同一位置（63.188 s 进书架）在 68.754 s 就出现
`refresh: mode=GL16 area=245,176,193,276 ms=421`（一格封面）。两批 worker 代码逐字节
相同，差异只在「进书架时后台是否正在扫 FAT」。

因此本批三条牙各咬一件事，任何一条不成立，现场就回到「48 s 全灰、零日志」：

  A  封面队列开工期间按住后台 FAT 全表扫描（`read_pico_sd_space_hold`）。
  B  心跳 + 停摆判定 + 队列重建；同一请求在 FAILED/TAKEN 之后必须能重投。
  C  spawn / worker / 每张封面各落一行，下一次不必再靠推断。

变异每次只应精确红一条。
"""
import argparse
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BOOK = ROOT / "main/apps/app_book.c"
JOBS = ROOT / "main/book/book_cover_jobs.c"
JOBSH = ROOT / "main/book/book_cover_jobs.h"
SD = ROOT / "components/read_pico/read_pico_sd.c"
SDH = ROOT / "components/read_pico/include/read_pico_sd.h"
CMAKE = ROOT / "CMakeLists.txt"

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
        "book": BOOK.read_text(encoding="utf-8"),
        "jobs": JOBS.read_text(encoding="utf-8"),
        "jobsh": JOBSH.read_text(encoding="utf-8"),
        "sd": SD.read_text(encoding="utf-8"),
        "sdh": SDH.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, jobs, jobsh = d["book"], d["jobs"], d["jobsh"]
    sd, sdh, cmake = d["sd"], d["sdh"], d["cmake"]

    worker = body(jobs, "static void worker(void *unused) {", "static void start_worker(void) {")
    spawn = body(jobs, "static void start_worker(void) {", "unsigned book_cover_jobs_begin(void) {")
    recover = body(jobs, "unsigned book_cover_jobs_recover(unsigned stale_ms) {", "bool book_cover_jobs_quiesce")
    submit = body(jobs, "bool book_cover_jobs_submit(", "int book_cover_jobs_take(")
    prep = body(book, "static void prepare_covers(app_ctx_t* ctx) {",
                "void app_book_pack_idle_tick(")
    scan = body(sd, "static void probe_fill_space_deferred(", "static void probe_task(")

    # ---- A 与后台 FAT 扫描互斥 ----
    check("62bA1", "SD 组件导出 read_pico_sd_space_hold，扫描循环里认这个旗",
          "void read_pico_sd_space_hold(bool on);" in sdh and
          "void read_pico_sd_space_hold(bool on) {" in sd and
          "if (s_space_hold) {" in scan and
          "idle_ms = 0;" in scan)

    check("62bA2", "封面 worker 开工置位、收工清位（整批占用期间不让 f_getfree 插进来）",
          "read_pico_sd_space_hold(true);" in worker and
          "read_pico_sd_space_hold(false);" in worker)

    # ---- B 停摆判定与重投 ----
    check("62bB1", "停摆判据三件套：有作业在等 + s_running 仍为真 + 心跳超时",
          "unsigned book_cover_jobs_recover(unsigned stale_ms) {" in jobs and
          "if (st == QUEUED || st == RUNNING || st == AUTO) { busy = true; break; }" in recover and
          "if (s_jobs && busy && s_running && idle_us > (int64_t)stale_ms * 1000) {" in recover and
          "++s_generation;" in recover and
          "s_running = false;" in recover)

    check("62bB2", "主页面每帧先问一次停摆（8 s），停摆即把本页当新页重建",
          "if (book_cover_jobs_recover(8000)) {" in prep and
          "s_cover_retry[r] = 0;" in prep and
          "s_covers[r].index = -1;" in prep and
          "s_cover_pending_mask = s_cover_decode_mask = s_cover_warm_mask = 0;" in prep)

    check("62bB3", "同一请求在 FAILED/TAKEN 之后可以重投（旧写法返回 true 却不入队）",
          "if(ok&&(s_jobs[slot].state==FAILED||s_jobs[slot].state==TAKEN)){" in submit and
          "memset(&s_jobs[slot].result,0,sizeof(s_jobs[slot].result));" in submit and
          "s_jobs[slot].state=EMPTY;" in submit)

    # ---- C 诊断落行 ----
    check("62bC1", "spawn 成功/失败都落行，失败带 internal 与 largest",
          'ESP_LOGW("covers", "cover jobs: spawn failed internal=%u largest=%u",' in spawn and
          'ESP_LOGI("covers", "cover jobs: spawn ok");' in spawn and
          "heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)" in spawn)

    check("62bC2", "worker 进出各一行，每张封面一行（slot / ok / dt）",
          'ESP_LOGI("covers", "cover jobs: worker begin");' in worker and
          'ESP_LOGI("covers", "cover jobs: worker end handled=%u' in worker and
          ('ESP_LOGI("covers", "cover job: slot=%d %s dt=%lldus fast=%d"' in worker or
           'ESP_LOGI("covers", "cover job: slot=%d ok dt=%lldus fast=%d"' in worker))

    check("62bC3", "心跳在取作业与作业结束两处更新（62c 起退避等待处也多一次）",
          worker.count("s_progress_us=esp_timer_get_time();") >= 2)

    check("62bC4", "任务句柄比对后才清 s_running（避免老 worker 清掉新 worker 的旗）",
          "if(s_worker_task==xTaskGetCurrentTaskHandle())s_running=false;" in worker and
          "TaskHandle_t s_worker_task;" in jobs)

    # ---- D 版本/身份码 ----
    check("62bD1", "版本 probe62b 或更新（62c 沿用本线）",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.\d+\.\d+-probe(?:6[23][bc]?|64)"\)', cmake) is not None)
    m = re.search(r'pico26\.(\d+)\.(\d+)-', cmake)
    ident = (int(m.group(1)) * 10 + int(m.group(2))) if m else 0
    check("62bD2", "身份码 ≥141（不与 131–140 撞码）",
          ident >= 141 and ident not in range(131, 141))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "hold-off": ("jobs",
                         "    read_pico_sd_space_hold(true);\n",
                         "    (void)0;\n"),
            "recover-off": ("jobs",
                            "    if (s_jobs && busy && s_running && idle_us > (int64_t)stale_ms * 1000) {\n",
                            "    if (false) {\n"),
            "submit-failed": ("jobs",
                              "    if(ok&&(s_jobs[slot].state==FAILED||s_jobs[slot].state==TAKEN)){\n",
                              "    if(false){\n"),
            "spawn-silent": ("jobs",
                             '        ESP_LOGW("covers", "cover jobs: spawn failed internal=%u largest=%u",\n'
                             '                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),\n'
                             '                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));\n',
                             ""),
            "joblog-off": ("jobs",
                           '        ESP_LOGI("covers", "cover job: slot=%d %s dt=%lldus fast=%d", slot, ok ? "ok" : "fail",\n'
                           '                 (long long)dt, (int)job.request.fast);\n',
                           ""),
            "scan-ignore": ("sd",
                            "        if (s_space_hold) {\n",
                            "        if (false) {\n"),
            # 63 起版本串已推进；变异目标跟着走，否则 --mutate 找不到目标。
            # Batch 63 moved the version on; the mutation targets follow it, or --mutate
            # would fail to find its anchor.
            "ver-stale": ("cmake",
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe61")'),
            "id-collide": ("cmake",
                           'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                           'set(PROJECT_VER "0.3.9-pico26.12.18-probe64")'),
        }
        if args.mutate in m:
            k, old, new = m[args.mutate]
            n = d[k].count(old)
            if n != 1:
                print("MUTATION TARGET %s: %d hits (need exactly 1)" % (args.mutate, n))
                return 2
            d[k] = d[k].replace(old, new, 1)

    run_all(d)
    for cid, desc, ok in results:
        print(("%s %s %s" % ("PASS" if ok else "FAIL", cid, desc)))
    bad = [r for r in results if not r[2]]
    print("\nJUDGEMENT: 62b %d checks, %d failed%s" %
          (len(results), len(bad), "" if not bad else " -> " + ", ".join(r[0] for r in bad)))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
