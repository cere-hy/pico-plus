#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 mindreset
# SPDX-License-Identifier: Apache-2.0
"""62c 批 · DMA 扇区缓冲预占 + 失败分类退避重投 + worker 减栈 的结构牙。

62b 真机判读（test.txt / 3,023 行，两次上电拼接）给出的证据链：

  第一段：t=6,100 ms `dma floor: largest=304 B`（MALLOC_CAP_DMA，SD 卡扇区缓冲来源）
          开机 7.2 s 进书架 → 151 次 `allocate_dma_buf: not enough mem, err=0x101`
          → 封面 0 张；20 s / 97–128 s 再进仍是 31 次 `spawn failed`
  第二段：同样在 7.6 s 进书架先失败 78 次，**59.6 s 再进则 13 张全 ok**
          → 「重启就好」的真相是「等得够久」，不是重启修了什么

所以本批三条牙各咬一件事：

  A  在协议栈初始化前预占一块 DMA 扇区缓冲并永久持有，挂到 sdmmc 的 dma_aligned_buffer
     （sdmmc_cmd.c:505 起：该字段非空时不 malloc 临时缓冲），饿死窗口内也永远有扇区。
  B  失败两分法：瞬态（NO_MEM/读超时/卷锁）退避 250 ms→1 s→2 s 封顶、单格 >10 次 gave-up；
     确定性（stat 失败/文件不在/格式坏）2 次即 dead。日志只记状态迁移 + 每 5 s 汇总。
  C  worker 栈 12,288 → 8,192，退出时报 HWM（判据要求余量 ≥2 KB）。

变异各红一条。A2/A3/A4 的「0 条 err=0x101 / spawn failed / 蓝牙实测」是上机判据，
本脚本只钉死它们成立所必需的**结构前提**（预占时机、挂接点、诊断保留）。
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
MAIN = ROOT / "main/app_main.c"
LOOP = ROOT / "main/app/app_loop.c"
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
        "main": MAIN.read_text(encoding="utf-8"),
        "loop": LOOP.read_text(encoding="utf-8"),
        "cmake": CMAKE.read_text(encoding="utf-8"),
    }


def run_all(d):
    book, jobs, jobsh = d["book"], d["jobs"], d["jobsh"]
    sd, sdh, main, loop, cmake = d["sd"], d["sdh"], d["main"], d["loop"], d["cmake"]

    reserve = body(sd, "void read_pico_sd_reserve_dma(void) {", "static void probe_unsupported_filesystem")
    mount = body(sd, "static esp_err_t mount_card(bool format_if_failed) {", "uint32_t read_pico_sd_mount_epoch(void) {")
    worker = body(jobs, "static void worker(void *unused) {", "static void start_worker(void) {")
    spawn = body(jobs, "static void start_worker(void) {", "unsigned book_cover_jobs_begin(void) {")
    submit = body(jobs, "bool book_cover_jobs_submit(", "int book_cover_jobs_take(")
    prepare = body(jobs, "static int prepare(cover_job_slot_t *job,unsigned generation) {", "static int backoff_ms")

    # ---- A 预占 ----
    check("62cA1", "导出预留 API；成功/失败两条日志；call 在 read_pico_init 之前（协议栈之前）",
          "void read_pico_sd_reserve_dma(void);" in sdh and
          '"dma reserve: ok bytes=%u ptr=%p"' in reserve and
          '"dma reserve: failed largest=%u"' in reserve and
          "read_pico_sd_reserve_dma();" in main and
          main.find("read_pico_sd_reserve_dma();") < main.find("read_pico_init(&hw)"))

    check("62cA2", "mount 把预占块挂到 host.dma_aligned_buffer，且块 ≥ 512 B 扇区",
          "host.dma_aligned_buffer = s_dma_reserve;" in mount and
          "SD_DMA_RESERVE_BYTES / 512u" in mount and
          re.search(r"#define SD_DMA_RESERVE_BYTES (\d+)u", sd) is not None and
          int(re.search(r"#define SD_DMA_RESERVE_BYTES (\d+)u", sd).group(1)) >= 512 and
          "MALLOC_CAP_DMA" in reserve)

    check("62cA3", "预占失败只降级不返回（启动继续），spawn 失败保留 internal/largest 诊断",
          "void read_pico_sd_reserve_dma(void)" in sd and
          "return;" not in body(reserve, "if (s_dma_reserve) {", "}") and
          '"cover jobs: spawn failed internal=%u largest=%u"' in spawn)

    check("62cA4", "预留函数 void 返回、不被 if 门控 → 蓝牙链路不因预占失败被跳过",
          "void read_pico_sd_reserve_dma(void) {" in sd and
          "if (read_pico_sd_reserve_dma()" not in main and
          "read_pico_sd_reserve_dma();" in main)

    # ---- B 失败两分法 ----
    check("62cB1", "瞬态退避链 250ms/1s/2s 封顶，retry_at_us 由 backoff_ms 计算",
          "static int backoff_ms(int n){return n<=1?250:(n==2?1000:2000);}" in jobs and
          "backoff_ms(retry_n)*1000" in worker and
          "s_jobs[slot].retry_at_us=esp_timer_get_time()+(int64_t)backoff_ms(retry_n)*1000;" in worker)

    check("62cB2", "确定性失败 2 次即 dead（perm_n>=2 → exhausted），且 PREP_PERMANENT 分类存在",
          "enum { PREP_OK, PREP_TRANSIENT, PREP_PERMANENT };" in jobs and
          "if(retry_n>=2){s_jobs[slot].state=FAILED;s_jobs[slot].exhausted=true;dead=1;}" in worker and
          '"cover slot=%d dead n=%d last_err=0x%x"' in worker)

    check("62cB3", "瞬态 gave-up 上限 10 次，超过即 exhausted",
          "if(retry_n>10){" in worker and
          '"cover slot=%d gave-up n=%d last_err=0x%x"' in worker and
          "s_jobs[slot].exhausted=true;gave_up=1;" in worker)

    check("62cB4", "日志收敛：档位变化才落重投行，另有每 5 s 汇总行（不每次重投一行）",
          "if(tier!=s_jobs[slot].log_tier)" in worker and
          "const int tier=backoff_tier(retry_n);" in worker and
          "t-last_summary_us>=5000000" in worker and
          '"cover retried slot=%d n=%d last_err=0x%x"' in worker and
          "last_summary_us=0" in worker)

    # ---- C 减栈 ----
    check("62cC1", "worker 栈 8,192 B，退出行带 stack_free（HWM）",
          'xTaskCreate(worker,"covers",8192,NULL,1,&task)' in spawn and
          '"cover jobs: worker end handled=%u stack_free=%u"' in worker and
          "uxTaskGetStackHighWaterMark(NULL)" in worker)

    # ---- 附加结构：submit 契约 + 放弃位贯通到调用方 ----
    check("62cS1", "submit 对 exhausted 槽拒绝入队；调用方入队前先挡（避免 begin() 复活）",
          "if(ok&&s_jobs[slot].exhausted)ok=false;" in submit and
          "if(book_cover_jobs_slot_exhausted((unsigned)row)){s_cover_pending_mask&=~bit;continue;}" in book and
          "bool book_cover_jobs_slot_exhausted(unsigned slot) {" in jobs)

    # ---- D 版本/身份码 ----
    # 63 沿用本线的「进位」规则：版本日 22 → 142，63 再进到 23 → 143。这里接受
    # probe62c 与 63（64 批起照此并名单），但后缀必须仍是 62c/63——62b 的 62cD1 变异
    # 仍要红，所以不写成泛化的 probe6[23][bc]。
    # Batch 63 continues this line's carry rule: day 22 -> 142, 63 carries to 23 -> 143.
    # Accept probe62c and 63 here (later batches extend the list), but the suffix must still
    # be 62c/63 so the 62b mutation keeps failing 62cD1.
    check("62cD1", "版本 probe62c 或 63，fw_tag 占位注释在位",
          re.search(r'set\(PROJECT_VER "0\.3\.9-pico26\.\d+\.\d+-(?:probe62c|probe63[abc]?|probe64)"\)', cmake) is not None and
          re.search(r"版本日向后进位到 2[234]", loop) is not None)
    m = re.search(r'pico26\.(\d+)\.(\d+)-', cmake)
    ident = (int(m.group(1)) * 10 + int(m.group(2))) if m else 0
    check("62cD2", "身份码 ≥142（12*10+22 起，不与 131–141 撞码）",
          ident >= 142 and ident not in range(131, 142))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mutate", default="")
    args = ap.parse_args()
    d = load()

    if args.mutate:
        m = {
            "reserve-off": ("sd",
                            "        host.dma_aligned_buffer = s_dma_reserve;\n",
                            "        host.dma_aligned_buffer = NULL;\n"),
            "buf-shrink": ("sd",
                           "#define SD_DMA_RESERVE_BYTES 4096u",
                           "#define SD_DMA_RESERVE_BYTES 128u"),
            "backoff-off": ("jobs",
                            "s_jobs[slot].retry_at_us=esp_timer_get_time()+(int64_t)backoff_ms(retry_n)*1000;",
                            "s_jobs[slot].retry_at_us=esp_timer_get_time();"),
            "retry-flood": ("jobs",
                            "if(tier!=s_jobs[slot].log_tier){s_jobs[slot].log_tier=(int8_t)tier;log_tier=tier;}",
                            "s_jobs[slot].log_tier=(int8_t)tier;log_tier=tier;"),
            "no-cap": ("jobs",
                       "if(retry_n>10){",
                       "if(retry_n>100000){"),
            "dead-loop": ("jobs",
                          "if(retry_n>=2){s_jobs[slot].state=FAILED;s_jobs[slot].exhausted=true;dead=1;}",
                          "if(false){s_jobs[slot].state=FAILED;s_jobs[slot].exhausted=true;dead=1;}"),
            "stack-restore": ("jobs",
                              'xTaskCreate(worker,"covers",8192,NULL,1,&task)',
                              'xTaskCreate(worker,"covers",12288,NULL,1,&task)'),
            # 63 起版本串已推进；目标跟着走，语义不变（后缀错 / 日期退位）。
            # Batch 63 moved the version on; targets follow, semantics unchanged.
            "ver-stale": ("cmake",
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                          'set(PROJECT_VER "0.3.9-pico26.12.26-probe61")'),
            "id-collide": ("cmake",
                           'set(PROJECT_VER "0.3.9-pico26.12.26-probe64")',
                           'set(PROJECT_VER "0.3.9-pico26.12.21-probe64")'),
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
    print("\nJUDGEMENT: 62c %d checks, %d failed%s" %
          (len(results), len(bad), "" if not bad else " -> " + ", ".join(r[0] for r in bad)))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())
