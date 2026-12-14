/* SPDX-License-Identifier: Apache-2.0
 * 中文：一个有界低优先级封面工作队列；UI只收取结果，旧代次不写入新页面。
 * English: One bounded low-priority cover queue; the UI takes results and stale generations never alter a new page.
 */
#include "book_cover_jobs.h"
#include "book_cover_auto.h"
#include "book_title.h"
#include "ui_image_dither.h"
#include "read_pico_sd.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// 62c：失败两分法。瞬态（NO_MEM/读超时/卷锁）可退避重投，确定性（stat 失败/文件不在/
// 格式坏）走 app 侧同页 2 次上限后落 dead。两者**绝不合并处理**——把确定性失败也无限
// 重投，只会把 62b 那种 229 次全败的日志洪泛搬回来；把瞬态失败当确定性，则会因为一次
// 临时内存不足就永久放弃一格封面。
// 62c: failures split in two. Transient (NO_MEM / read timeout / volume lock) may back
// off and retry; permanent (stat fail / missing file / bad format) goes through the
// page-level two-strike cap and then `dead`. Never merge them: retrying a permanent
// failure forever reproduces the 62b 229-line flood, while treating a transient one as
// permanent gives up a cell over one temporary allocation miss.
enum { EMPTY,QUEUED,RUNNING,AUTO,READY,FAILED,TAKEN };
typedef struct {
    book_cover_job_t request;
    book_cover_result_t result;
    int state;
    bool auto_cache;
    uint8_t *automatic;
    // 62c 重投账本 / 62c retry ledger
    int transient_n;      // 连续瞬态失败次数 / consecutive transient failures
    int perm_n;           // 连续确定性失败次数 / consecutive permanent failures
    int8_t log_tier;      // 已落过日志的退避档位（1=250ms 2=1s 3=2s）
    bool exhausted;       // gave-up：本格放弃，等翻页/重进复活 / gave up until page turn
    int last_err;         // 最近一次失败的错误码 / last failure code
    int64_t retry_at_us;  // 最早允许重投的时刻 / earliest retry time
} cover_job_slot_t;
static cover_job_slot_t *s_jobs;
static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static unsigned s_generation;
static bool s_running,s_paused;
// 63c C：USB 读卡独占期间**只停派发**，不动已排队的请求。worker 因此可以退出，
// 队列原样留着；退出 USB 后 resume 重新拉起 worker 继续，封面不会因为一次 USB 就丢。
// 注意不能用「阻塞等信号量」实现：worker 不跑就没有心跳，62c 的 recover(8000) 会把
// 它误判成停摆。这里让 worker 直接退出，心跳归零是事实且可解释（没有任务在跑）。
// 63c C: while USB owns the card only dispatch stops - queued requests stay untouched.
// The worker may exit; resume restarts it after USB, so one USB session loses no cover.
// Deliberately NOT a blocking semaphore: no worker means no heartbeat, and 62c's
// recover(8000) would read that as a stall. Exiting is a fact and it is explainable.
static bool s_usb_hold;
// 62b：进退两处心跳 + 任务句柄。为什么需要：worker 若卡在某次 FAT 读里，`s_running`
// 会永远停在 true，此后每次 submit 都因为「已经在跑」而不再新建任务，队列整体静默——
// 62 批真机就是这样：进书架 48 s，一格封面没出，一行日志没有。有了心跳，主循环能
// 在 8 s 内判定停摆并重建队列，而不是等用户退出重进。
// 62b: a heartbeat at job entry/exit plus the task handle. If the worker blocks inside a
// FAT read, `s_running` stays true forever, every later submit is skipped as "already
// running", and the queue goes silent - exactly what the 62 build did on hardware: 48 s
// on the shelf, zero covers, zero log lines. With a heartbeat the loop can declare a
// stall in 8 s and rebuild the queue instead of waiting for a page turn.
static volatile int64_t s_progress_us;
static TaskHandle_t s_worker_task;
static uint8_t contrast_gray(uint8_t value,unsigned contrast) {
    int v=128+((int)value-128)*(int)contrast/100;
    return (uint8_t)(v<0?0:v>255?255:v)&0xf0;
}
static bool white_edge(const uint8_t *gray,unsigned sw,unsigned sh,book_cover_job_t *q) {
    book_crop_t crop=book_cover_crop(sw,sh,q->width,q->height);unsigned sum=0,count=0;
    for(unsigned y=9;y<39;y+=5)for(unsigned x=11;x<35;x+=4){
        unsigned sx=crop.x+(uint64_t)x*crop.width/q->width,sy=crop.y+(uint64_t)y*crop.height/q->height;
        if(sx>=sw)sx=sw-1;
        if(sy>=sh)sy=sh-1;
        sum+=contrast_gray(gray[(size_t)sy*sw+sx],q->contrast);++count;
    }
    return sum<count*145;
}
static bool current(unsigned generation) {
    portENTER_CRITICAL(&s_lock);bool ok=!s_paused&&generation==s_generation;portEXIT_CRITICAL(&s_lock);return ok;
}
// 62c：prepare 返回失败类别而不是只留 NULL 像素。
// 0 = 成功/取消（无像素但不是失败，例如代次已换）；1 = 瞬态（内存/读卡）；2 = 确定性。
// 62c: prepare reports the failure class instead of only leaving a NULL result.
// 0 = ok/aborted (no pixels but not a failure, e.g. generation moved); 1 = transient; 2 = permanent.
enum { PREP_OK, PREP_TRANSIENT, PREP_PERMANENT };
static int prepare(cover_job_slot_t *job,unsigned generation) {
    book_cover_job_t *q=&job->request;unsigned sw=BOOK_COVER_W,sh=BOOK_COVER_H;
    struct stat st;
    if(!current(generation))return PREP_OK;
    if(stat(q->path,&st)||!S_ISREG(st.st_mode))return PREP_PERMANENT;
    if(job->automatic&&(job->result.size!=st.st_size||job->result.modified!=st.st_mtime))return PREP_PERMANENT;
    job->result.size=st.st_size;job->result.modified=st.st_mtime;
    if(!job->automatic&&q->fast&&(!q->natural||book_cover_list_cache_dimensions(q->path,q->title,q->author,&sw,&sh))){
        if(q->natural){q->width=sw;q->height=sh;q->stride=(sw+7)/8;}
        size_t bytes=(size_t)q->stride*q->height;
        uint8_t *bits=heap_caps_malloc(bytes,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);bool edge=false;
        book_fast_cover_key_t key={q->width,q->height,q->stride,q->contrast,q->phase};
        if(bits&&book_cover_fast_cache_read(q->path,q->title,q->author,key,bits,&edge)){
            job->result.pixels=bits;job->result.fast=true;job->result.white_edge=edge;goto ready;
        }free(bits);
    }
    bool from_auto=job->automatic!=NULL;
    uint8_t *gray=job->automatic;job->automatic=NULL;
    if(gray&&job->auto_cache){book_cover_store_generated(q->path,q->title,q->author,gray,q->list,st.st_size,st.st_mtime);}
    if(!gray) {
        const size_t need=BOOK_COVER_W*BOOK_COVER_H;
        if(heap_caps_get_free_size(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)<need+1536u*1024u)return PREP_TRANSIENT;
        gray=heap_caps_malloc(need,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!gray)return PREP_TRANSIENT;
        errno=0;
        int result=book_cover_load_io(q->path,q->title,q->author,gray,q->list,&sw,&sh,&job->auto_cache);
        if(result<0){
            // 62c：读卡失败把错误码留在 errno。EIO/ENOMEM/ETIMEDOUT/EBUSY 是瞬态
            // （NO_MEM 经 FATFS 映射成 EIO）；errno 未置位说明文件读到了但解码不成
            // （格式坏）——那才是确定性失败。fast=0 的毫秒级失败不再自动归确定性：
            // 62b 那 229 次正是 NO_MEM 造成的毫秒级失败，归错类会永久放弃整页。
            // 62c: a card read leaves its code in errno. EIO/ENOMEM/ETIMEDOUT/EBUSY are
            // transient (NO_MEM surfaces through FATFS as EIO); an untouched errno means
            // the bytes were read but decoding failed (bad format) - that is permanent.
            int e=errno;free(gray);
            if(e==ENOMEM||e==EIO||e==ETIMEDOUT||e==EBUSY)return PREP_TRANSIENT;
            return PREP_PERMANENT;
        }
        if(!current(generation)){free(gray);return PREP_OK;}
        if(!result){job->result.pixels=gray;job->state=AUTO;return PREP_OK;}
    }
    if(!q->fast){job->result.pixels=gray;q->width=sw;q->height=sh;goto ready;}
    if(q->natural){q->width=sw;q->height=sh;q->stride=(sw+7)/8;}
    uint8_t *bits=heap_caps_calloc(q->height,q->stride,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!bits){free(gray);return PREP_TRANSIENT;}
    book_crop_t crop=book_cover_crop(sw,sh,q->width,q->height);
    for(unsigned y=0;y<q->height;++y){
        if(!(y&15)&&!current(generation)){free(bits);free(gray);return PREP_OK;}
        unsigned sy=crop.y+(uint64_t)y*crop.height/q->height;
        for(unsigned x=0;x<q->width;++x){
            unsigned sx=crop.x+(uint64_t)x*crop.width/q->width;
            uint8_t tone=contrast_gray(gray[(size_t)sy*sw+sx],q->contrast);
            bool white=q->natural?ui_image_dither_bw(tone,x,y):ui_image_dither_cover_bw((tone>>4)*17u,q->x+x,q->y+y);
            if(white)bits[(size_t)y*q->stride+x/8]|=1u<<(x&7);
        }
    }
    job->result.white_edge=q->natural?false:white_edge(gray,sw,sh,q);free(gray);
    if(!current(generation)){free(bits);return PREP_OK;}
    book_fast_cover_key_t key={q->width,q->height,q->stride,q->contrast,q->phase};
    if(job->auto_cache||!from_auto)book_cover_fast_cache_write_checked(q->path,q->title,q->author,key,bits,job->result.white_edge,st.st_size,st.st_mtime);
    job->result.pixels=bits;job->result.fast=true;
ready:
    job->result.width=q->width;job->result.height=q->height;
    struct stat after;
    if(stat(q->path,&after)||after.st_size!=st.st_size||after.st_mtime!=st.st_mtime){
        free(job->result.pixels);job->result.pixels=NULL;return PREP_PERMANENT;
    }
    return PREP_OK;
}
// 62c：退避链 250ms → 1s → 2s 封顶。档位只用于日志可辨，不与真实等待时长解耦。
// 62c: backoff chain 250 ms -> 1 s -> 2 s cap. Tier exists for readable logs only.
static int backoff_ms(int n){return n<=1?250:(n==2?1000:2000);}
static int backoff_tier(int n){return n<=1?1:(n==2?2:3);}
static void worker(void *unused) {
    (void)unused;
    unsigned handled=0;
    int64_t last_summary_us=0;
    ESP_LOGI("covers", "cover jobs: worker begin");
    for(;;){
        cover_job_slot_t job={0};int slot=-1;unsigned generation;int64_t wait_us=-1;
        const int64_t now=esp_timer_get_time();
        portENTER_CRITICAL(&s_lock);
        if(!s_paused&&!s_usb_hold&&s_jobs)for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS;++i){
            if(s_jobs[i].state!=QUEUED)continue;
            if(s_jobs[i].retry_at_us<=now){slot=(int)i;break;}
            const int64_t d=s_jobs[i].retry_at_us-now;
            if(wait_us<0||d<wait_us)wait_us=d;
        }
        if(slot<0){
            // 没有到期的，但可能还有在退避里的：睡一小段再来看，不退出、不重建任务。
            // 心跳同步更新，避免 recover() 把「退避等待」误判成「卡死」。
            // Nothing due; some may still be backing off: sleep briefly and re-check.
            // The heartbeat moves too, so recover() cannot mistake a backoff for a stall.
            bool more=false;
            if(!s_paused&&!s_usb_hold&&s_jobs)for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS;++i)
                if(s_jobs[i].state==QUEUED){more=true;break;}
            if(!more){if(s_worker_task==xTaskGetCurrentTaskHandle())s_running=false;}
            s_progress_us=esp_timer_get_time();
            portEXIT_CRITICAL(&s_lock);
            if(!more)break;
            unsigned ms=wait_us>0?(unsigned)(wait_us/1000)+1:5;
            if(ms>100)ms=100;
            vTaskDelay(pdMS_TO_TICKS(ms));
            continue;
        }
        job=s_jobs[slot];s_jobs[slot].automatic=NULL;s_jobs[slot].state=RUNNING;generation=s_generation;
        job.last_err=0;
        s_progress_us=esp_timer_get_time();
        portEXIT_CRITICAL(&s_lock);
        // 62c：空间扫描的互斥只罩住真正的读卡窗口。退避睡眠期间放开——否则一个
        // 重投超过 10 次的槽位会把 space scan 推迟到十几秒后（批令红线 ≤40 s）。
        // 62c: the scan hold covers the actual card-read window only. Released while
        // backing off; otherwise a slot retrying past 10 times delays the space scan.
        read_pico_sd_space_hold(true);
        const int64_t t0=esp_timer_get_time();
        const int rc=prepare(&job,generation);
        const int64_t dt=esp_timer_get_time()-t0;
        read_pico_sd_space_hold(false);
        const bool ok=job.result.pixels!=NULL;
        s_progress_us=esp_timer_get_time();
        int log_tier=0,gave_up=0,dead=0;int retry_n=0;
        portENTER_CRITICAL(&s_lock);
        if(!s_paused&&generation==s_generation){
            if(ok){
                s_jobs[slot].auto_cache=job.auto_cache;s_jobs[slot].result=job.result;
                s_jobs[slot].state=(job.state==AUTO?AUTO:READY);
                s_jobs[slot].transient_n=0;s_jobs[slot].perm_n=0;s_jobs[slot].log_tier=0;
                job.result.pixels=NULL;
            }else if(rc==PREP_TRANSIENT){
                retry_n=++s_jobs[slot].transient_n;
                s_jobs[slot].last_err=job.last_err;
                if(retry_n>10){
                    s_jobs[slot].state=FAILED;s_jobs[slot].exhausted=true;gave_up=1;
                }else{
                    const int tier=backoff_tier(retry_n);
                    s_jobs[slot].state=QUEUED;
                    s_jobs[slot].retry_at_us=esp_timer_get_time()+(int64_t)backoff_ms(retry_n)*1000;
                    if(tier!=s_jobs[slot].log_tier){s_jobs[slot].log_tier=(int8_t)tier;log_tier=tier;}
                }
            }else if(rc==PREP_PERMANENT){
                retry_n=++s_jobs[slot].perm_n;
                s_jobs[slot].last_err=job.last_err;
                if(retry_n>=2){s_jobs[slot].state=FAILED;s_jobs[slot].exhausted=true;dead=1;}
                else{s_jobs[slot].state=QUEUED;s_jobs[slot].retry_at_us=esp_timer_get_time()+250000;}
            }else{
                // PREP_OK 但无像素 = 代次已换/被暂停。正常路径下 cancel()/begin() 已把
                // 整槽 memset，这里只是兜底把 RUNNING 放回空态，绝不让它永远卡在 RUNNING。
                // PREP_OK without pixels = generation moved / paused. cancel()/begin()
                // already clear the slot; this only prevents a permanent RUNNING wedge.
                s_jobs[slot].state=EMPTY;
            }
        }
        portEXIT_CRITICAL(&s_lock);
        if(ok){
            ESP_LOGI("covers", "cover job: slot=%d ok dt=%lldus fast=%d", slot, (long long)dt, (int)job.request.fast);
        }else if(gave_up){
            ESP_LOGW("covers", "cover slot=%d gave-up n=%d last_err=0x%x", slot, retry_n, job.last_err);
        }else if(dead){
            ESP_LOGW("covers", "cover slot=%d dead n=%d last_err=0x%x", slot, retry_n, job.last_err);
        }else if(rc==PREP_TRANSIENT&&log_tier){
            ESP_LOGI("covers", "cover backoff slot=%d n=%d delay=%dms last_err=0x%x",
                     slot, retry_n, backoff_ms(retry_n), job.last_err);
            // 每 5 s 一条汇总，替代「每次重投一行」的洪泛。
            // One summary every 5 s replaces one line per retry.
            const int64_t t=esp_timer_get_time();
            if(last_summary_us==0||t-last_summary_us>=5000000){
                last_summary_us=t;
                ESP_LOGI("covers", "cover retried slot=%d n=%d last_err=0x%x", slot, retry_n, job.last_err);
            }
        }
        free(job.result.pixels);free(job.automatic);++handled;vTaskDelay(1);
    }
    // 62c C：退出前报栈余量（High Water Mark = 历史最低剩余字节）。判据 62cC1 要求
    // ≥2048；不够则 63 批回 10240 并落档，不许裸跑。
    // 62c C: report the stack high-water mark before exit (lowest free bytes ever). 62cC1
    // requires >= 2048; otherwise 63 returns to 10240 with a written record, never a guess.
    ESP_LOGI("covers", "cover jobs: worker end handled=%u stack_free=%u", handled,
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
    vTaskDelete(NULL);
}
static void start_worker(void) {
    portENTER_CRITICAL(&s_lock);bool queued=false;
    if(s_jobs)for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS;++i)queued|=s_jobs[i].state==QUEUED;
    bool start=queued&&!s_running&&!s_paused&&!s_usb_hold;if(start)s_running=true;portEXIT_CRITICAL(&s_lock);
    if(!start)return;
    s_progress_us=esp_timer_get_time();
    TaskHandle_t task=NULL;
    // 62c C：栈 12288 → 8192。依据是 62b 的 31 条 `spawn failed`——`xTaskCreate` 也要
    // 内部 RAM，DMA floor 塌到 304 B 时连任务都建不出。减栈配合 A 降低峰值；余量靠
    // worker 结束行的 HWM 实测（判据要求 ≥2 KB）。
    // 62c C: stack 12288 -> 8192. The 62b log's 31 `spawn failed` lines show xTaskCreate
    // also needs internal RAM; at a 304 B DMA floor not even a task could start. A smaller
    // stack lowers the peak alongside A; the worker-end HWM line proves the margin (>=2 KB).
    if(xTaskCreate(worker,"covers",8192,NULL,1,&task)!=pdPASS){
        uint8_t *old[BOOK_COVER_JOB_SLOTS]={0};
        portENTER_CRITICAL(&s_lock);s_running=false;s_worker_task=NULL;
        for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS;++i)if(s_jobs[i].state==QUEUED){
            old[i]=s_jobs[i].automatic;s_jobs[i].automatic=NULL;s_jobs[i].state=FAILED;
        }
        portEXIT_CRITICAL(&s_lock);
        for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS;++i)free(old[i]);
        // 62b：创建失败不再静默——这一行就是「一张封面都出不来」的第一现场证据。
        // 62b: a failed spawn is no longer silent; this line is the first evidence of
        // "not a single cover appears".
        ESP_LOGW("covers", "cover jobs: spawn failed internal=%u largest=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        read_pico_sd_space_hold(false);
        return;
    }
    portENTER_CRITICAL(&s_lock);
    if(s_running)s_worker_task=task;
    portEXIT_CRITICAL(&s_lock);
    ESP_LOGI("covers", "cover jobs: spawn ok");
}
/* 63c C：USB 读卡的挂起/恢复。挂起只关派发闸门（worker 自然退出、队列原样保留），
 * 恢复时如果没有在跑的 worker 就把它拉起来——不重建、不清队、不动代次。
 * 63c C: suspend/resume around USB storage. Suspend only closes the dispatch gate (the
 * worker exits on its own, the queue stays intact); resume restarts a worker if none is
 * running - no rebuild, no queue wipe, no generation bump. */
void book_cover_jobs_usb_hold(bool on) {
    portENTER_CRITICAL(&s_lock);
    const bool changed = s_usb_hold != on;
    s_usb_hold = on;
    portEXIT_CRITICAL(&s_lock);
    if (!changed) return;
    if (on) {
        ESP_LOGI("covers", "usb suspend: covers");
    } else {
        ESP_LOGI("covers", "usb resume: covers");
        start_worker();
    }
}
unsigned book_cover_jobs_begin(void) {
    if(!s_jobs)s_jobs=heap_caps_calloc(BOOK_COVER_JOB_SLOTS,sizeof(*s_jobs),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    uint8_t *old[BOOK_COVER_JOB_SLOTS*2]={0};
    portENTER_CRITICAL(&s_lock);unsigned generation=++s_generation;s_paused=false;
    if(s_jobs)for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS;++i){old[i*2]=s_jobs[i].result.pixels;old[i*2+1]=s_jobs[i].automatic;memset(&s_jobs[i],0,sizeof(s_jobs[i]));}
    portEXIT_CRITICAL(&s_lock);
    for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS*2;++i)free(old[i]);
    return generation;
}
static bool same_request(const book_cover_job_t *a,const book_cover_job_t *b) {
    return !strcmp(a->path,b->path)&&!strcmp(a->title,b->title)&&!strcmp(a->author,b->author)&&
        a->list==b->list&&a->fast==b->fast&&a->natural==b->natural&&a->width==b->width&&a->height==b->height&&
        a->stride==b->stride&&a->contrast==b->contrast&&a->phase==b->phase&&a->x==b->x&&a->y==b->y;
}
bool book_cover_jobs_submit(unsigned generation,unsigned slot,const book_cover_job_t *request) {
    if(!s_jobs||!request||slot>=BOOK_COVER_JOB_SLOTS||!request->path[0])return false;
    portENTER_CRITICAL(&s_lock);bool ok=generation==s_generation&&!s_paused;
    // 62c 契约：返回真 ⇒ 必然可被 take 到。已放弃（gave-up/dead）的槽位直接拒绝入队，
    // 让调用方走「占位到翻页」而不是以为已排队、再被 take 一直给 −1。
    // 62c contract: true => take() can eventually answer. An exhausted slot refuses
    // enqueue so callers keep the placeholder instead of believing it was queued.
    if(ok&&s_jobs[slot].exhausted)ok=false;
    if(ok&&s_jobs[slot].state!=EMPTY&&!same_request(&s_jobs[slot].request,request))ok=false;
    // 62b：同一请求在失败/被取走之后必须能重投。旧写法对 FAILED 返回 true 却不入队，
    // 调用方以为「已排队」，`take` 只会给 −1，这个槽位从此再也不会被解。
    // 62b: the same request must be re-queueable after FAILED/TAKEN. The old code
    // returned true for a FAILED slot without enqueuing, so the caller believed it was
    // queued while take() only ever answered -1 and that slot never decoded again.
    if(ok&&(s_jobs[slot].state==FAILED||s_jobs[slot].state==TAKEN)){
        memset(&s_jobs[slot].result,0,sizeof(s_jobs[slot].result));
        s_jobs[slot].state=EMPTY;
    }
    if(ok&&s_jobs[slot].state==EMPTY){s_jobs[slot].request=*request;s_jobs[slot].state=QUEUED;}
    portEXIT_CRITICAL(&s_lock);if(ok)start_worker();return ok;
}
int book_cover_jobs_take(unsigned generation,unsigned slot,book_cover_result_t *result) {
    if(!s_jobs||slot>=BOOK_COVER_JOB_SLOTS||!result)return -1;
    cover_job_slot_t automatic={0};int status=0;
    portENTER_CRITICAL(&s_lock);
    if(generation!=s_generation||s_paused)status=-1;
    else if(s_jobs[slot].state==READY){*result=s_jobs[slot].result;s_jobs[slot].result.pixels=NULL;s_jobs[slot].state=TAKEN;status=1;}
    else if(s_jobs[slot].state==AUTO){automatic=s_jobs[slot];s_jobs[slot].result.pixels=NULL;s_jobs[slot].state=RUNNING;}
    else if(s_jobs[slot].state==FAILED||s_jobs[slot].state==TAKEN)status=-1;
    portEXIT_CRITICAL(&s_lock);
    if(automatic.result.pixels){
        char canonical[256];const char *title=automatic.request.title;
        if(book_title_from_path(automatic.request.path,canonical,sizeof(canonical)))title=canonical;
        bool ok=book_auto_cover_render(automatic.request.path,title,automatic.request.author,BOOK_COVER_W,BOOK_COVER_H,automatic.result.pixels);
        portENTER_CRITICAL(&s_lock);
        if(generation==s_generation&&!s_paused){
            s_jobs[slot].state=ok?QUEUED:FAILED;
            if(ok){s_jobs[slot].automatic=automatic.result.pixels;automatic.result.pixels=NULL;}
        }
        portEXIT_CRITICAL(&s_lock);free(automatic.result.pixels);start_worker();
    }
    return status;
}
void book_cover_jobs_cancel(unsigned generation) {
    uint8_t *old[BOOK_COVER_JOB_SLOTS*2]={0};
    portENTER_CRITICAL(&s_lock);
    if(generation==s_generation){
        ++s_generation;s_paused=true;
        if(s_jobs)for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS;++i){
            old[i*2]=s_jobs[i].result.pixels;old[i*2+1]=s_jobs[i].automatic;
            memset(&s_jobs[i],0,sizeof(s_jobs[i]));
        }
    }
    portEXIT_CRITICAL(&s_lock);
    for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS*2;++i)free(old[i]);
}
// B42：作废当前代次的全部封面结果，**不等待**。
//
// 为什么它与 `quiesce` 必须分开：`quiesce` 的语义是「收齐文件句柄」，超时是失败；
// 传 0 等于「宣布收口、却一个 tick 都不等」，无论返回值是什么都是假收口——调用方
// 还会写 `(void)` 把失败扔掉。早先 app_loop 的插拔边沿就是这行写法：卡已经拔了，
// 它想要的其实是「别再给我上一页的封面」，不是「等解码器停」。
// 真正的收口在 lost 分支的三拍里（`push_sink_quiesce(2000)` 到 `remount`），
// 那里传的是 2000，不是 0。牙 B42 咬的就是「两者混用」。
// B42: discard the current generation's results WITHOUT waiting. `quiesce` means
// "join the file handles" and a timeout is a failure; passing 0 announces a
// quiesce while waiting for nothing, and callers discard the false anyway. The
// loop's hotplug edge wanted "drop the stale page", not "join the decoder".
void book_cover_jobs_discard(void) {
    book_cover_jobs_cancel(s_generation);
}

unsigned book_cover_jobs_drop_queued(void) {
    unsigned dropped = 0;
    portENTER_CRITICAL(&s_lock);
    if (s_jobs) for (unsigned i = 0; i < BOOK_COVER_JOB_SLOTS; ++i) {
        if (s_jobs[i].state != QUEUED) continue;
        memset(&s_jobs[i].request, 0, sizeof(s_jobs[i].request));
        s_jobs[i].state = EMPTY;
        ++dropped;
    }
    portEXIT_CRITICAL(&s_lock);
    return dropped;
}

void book_cover_jobs_retry_slot(unsigned slot) {
    portENTER_CRITICAL(&s_lock);
    if (s_jobs && slot < BOOK_COVER_JOB_SLOTS && s_jobs[slot].state != RUNNING) {
        memset(&s_jobs[slot].request, 0, sizeof(s_jobs[slot].request));
        // 62c：外部（app 侧 62D1）显式重投时清掉重投账本，从第一档重新开始；
        // exhausted 不在这里清——那是队列内部判定，只能由 begin() 整代复活。
        // 62c: an explicit external retry resets the ledger to tier one; `exhausted`
        // is queue-internal and only begin() can clear it.
        s_jobs[slot].transient_n = 0;
        s_jobs[slot].perm_n = 0;
        s_jobs[slot].log_tier = 0;
        s_jobs[slot].retry_at_us = 0;
        s_jobs[slot].state = EMPTY;
    }
    portEXIT_CRITICAL(&s_lock);
}

// 62c：这个槽位是否已经放弃（gave-up / dead）。调用方据此不再重投，等翻页或重进书架
// 由 `book_cover_jobs_begin()` 整体清零后复活。
// 62c: has this slot given up (gave-up / dead)? Callers stop retrying; a page turn or
// shelf re-entry revives it when `book_cover_jobs_begin()` clears every slot.
bool book_cover_jobs_slot_exhausted(unsigned slot) {
    bool exhausted = false;
    portENTER_CRITICAL(&s_lock);
    if (s_jobs && slot < BOOK_COVER_JOB_SLOTS) exhausted = s_jobs[slot].exhausted;
    portEXIT_CRITICAL(&s_lock);
    return exhausted;
}

// 62b：停摆判定与队列重建。判据只有一条——**有作业在等，但心跳超过 stale_ms 没动**。
// 这条路径存在的理由：worker 一旦阻塞在 FAT 读里，`s_running` 永远为真，后续 submit
// 全部被「已经在跑」挡掉，整页封面静默到底；而 `take` 永远返回 0，连重试都不会触发。
// 62b: stall detection and queue rebuild. One predicate only - work is waiting while the
// heartbeat has not moved for stale_ms. It exists because a worker blocked in a FAT read
// leaves `s_running` true forever: every later submit is skipped as "already running",
// take() never answers, and even the retry counter never fires.
unsigned book_cover_jobs_recover(unsigned stale_ms) {
    uint8_t *old[BOOK_COVER_JOB_SLOTS * 2] = {0};
    unsigned cleared = 0;
    int64_t idle_us = 0;
    portENTER_CRITICAL(&s_lock);
    bool busy = false;
    if (s_jobs) for (unsigned i = 0; i < BOOK_COVER_JOB_SLOTS; ++i) {
        const int st = s_jobs[i].state;
        if (st == QUEUED || st == RUNNING || st == AUTO) { busy = true; break; }
    }
    idle_us = esp_timer_get_time() - s_progress_us;
    if (s_jobs && busy && s_running && idle_us > (int64_t)stale_ms * 1000) {
        for (unsigned i = 0; i < BOOK_COVER_JOB_SLOTS; ++i) {
            if (s_jobs[i].state == EMPTY) continue;
            old[i * 2] = s_jobs[i].result.pixels;
            old[i * 2 + 1] = s_jobs[i].automatic;
            memset(&s_jobs[i], 0, sizeof(s_jobs[i]));
            ++cleared;
        }
        ++s_generation;     // 在飞的结果全部作废 / every in-flight result is void
        s_paused = false;
        s_running = false;
        s_worker_task = NULL;
    }
    portEXIT_CRITICAL(&s_lock);
    for (unsigned i = 0; i < BOOK_COVER_JOB_SLOTS * 2; ++i) free(old[i]);
    if (cleared) {
        read_pico_sd_space_hold(false);
        ESP_LOGW("covers", "cover jobs: stalled slots=%u idle=%lldms",
                 cleared, (long long)(idle_us / 1000));
    }
    return cleared;
}

bool book_cover_jobs_quiesce(unsigned timeout_ms) {
    book_cover_jobs_cancel(s_generation);
    int64_t deadline=esp_timer_get_time()+(int64_t)timeout_ms*1000;
    for(;;){portENTER_CRITICAL(&s_lock);bool active=s_running;portEXIT_CRITICAL(&s_lock);
        if(!active)return true;
        if(esp_timer_get_time()>=deadline)return false;
        vTaskDelay(pdMS_TO_TICKS(10));}
}
