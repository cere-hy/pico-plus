/* SPDX-License-Identifier: Apache-2.0 */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include "book_cover.h"
#define BOOK_COVER_JOB_SLOTS 9
/// 请求只存快照，不借用页面字符串。/ Requests own snapshots instead of borrowing page strings.
typedef struct {
    char path[288],title[256],author[128];
    bool list,fast,natural;
    unsigned width,height,stride,contrast,phase;
    int x,y;
} book_cover_job_t;
typedef struct {
    uint8_t *pixels;
    unsigned width,height;
    bool fast,white_edge;
    off_t size;
    int64_t modified;
} book_cover_result_t;
/// 新页面代次取消旧结果；切页无需等待解码。/ A new page generation discards stale results without joining a decoder.
unsigned book_cover_jobs_begin(void);
bool book_cover_jobs_submit(unsigned generation,unsigned slot,const book_cover_job_t *request);
/// 0待处理，1完成并转交像素所有权，-1失败；无封面时仅在UI生成字形。
/// 0 pending,1 transfers pixels,-1 failed; missing artwork renders its glyphs only on the UI thread.
int book_cover_jobs_take(unsigned generation,unsigned slot,book_cover_result_t *result);
void book_cover_jobs_cancel(unsigned generation);
/// 62 A3：丢弃尚未开工的排队项并返回条数（正在解的那张跑完为止）。翻页时先问再换代次，
/// 日志才有「丢了几张」这个数，否则换页只是静默清空。
/// 62 A3: drop not-yet-started requests and report how many. A page turn asks first, then
/// bumps the generation, so "how many were dropped" is observable instead of silent.
unsigned book_cover_jobs_drop_queued(void);
/// 62 D1：把失败/已取走的槽位复位成空，允许同一请求重投；正在跑的不动。
/// 62 D1: clear a failed/taken slot so the same request can be re-queued; a running job is left alone.
void book_cover_jobs_retry_slot(unsigned slot);
/// 62c：该槽位是否已被队列判为放弃（gave-up / dead）。调用方见 true 就不再重投，
/// 等翻页或重进书架由 `book_cover_jobs_begin()` 整代清零后复活。
/// 62c: has this slot been given up (gave-up / dead)? When true callers stop retrying;
/// a page turn or shelf re-entry revives it as begin() clears the whole generation.
bool book_cover_jobs_slot_exhausted(unsigned slot);
/// 62b：有作业在等、心跳却超过 `stale_ms` 没动 → 判定停摆，清空全部槽位并换代次，
/// 返回被清掉的槽位数（0 = 没有停摆）。worker 卡死时 `s_running` 会永远为真，
/// 后续 submit 全部被挡；这条是唯一的自愈出口。
/// 62b: work is waiting while the heartbeat has not moved for `stale_ms` -> declare a
/// stall, clear every slot and bump the generation. Returns how many slots were cleared
/// (0 = healthy). A blocked worker leaves `s_running` true forever, so this is the only
/// self-healing exit.
unsigned book_cover_jobs_recover(unsigned stale_ms);
/// 作废当前代次的结果，**不等待解码器**。插拔/换页这类「只要旧结果消失」的场合用它；
/// `quiesce(0)` 不是它的替代——那是「宣布收口却不等」，B42 牙咬死这种写法。
/// / Drop the current generation's results without joining the decoder. Use this when
/// stale results must simply disappear; `quiesce(0)` is not a substitute.
void book_cover_jobs_discard(void);
/// 仅卸载/睡眠前收齐文件句柄，导航不等待。/ Join handles only before unmount/sleep; navigation never waits.
bool book_cover_jobs_quiesce(unsigned timeout_ms);
/// 63c C：USB 读卡独占期挂起封面派发（`on=true`）与退出后恢复（`on=false`）。
/// 挂起只关闸门：worker 退出、队列原样保留、代次不动；恢复时重新拉起 worker。
/// 日志 `usb suspend: covers` / `usb resume: covers` 各一行。
/// 63c C: hold cover dispatch while USB storage owns the card, release it on exit.
/// The hold only closes the gate - the worker exits, the queue and generation stay as
/// they are; resume restarts the worker. One log line each way.
void book_cover_jobs_usb_hold(bool on);
