/* SPDX-License-Identifier: Apache-2.0
 * 中文：一个有界低优先级封面工作队列；UI只收取结果，旧代次不写入新页面。
 * English: One bounded low-priority cover queue; the UI takes results and stale generations never alter a new page.
 */
#include "book_cover_jobs.h"
#include "book_cover_auto.h"
#include "book_title.h"
#include "ui_image_dither.h"
#include "read_pico_sd.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum { EMPTY,QUEUED,RUNNING,AUTO,READY,FAILED,TAKEN };
typedef struct { book_cover_job_t request;book_cover_result_t result;int state;bool auto_cache;uint8_t *automatic; } cover_job_slot_t;
static cover_job_slot_t *s_jobs;
static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static unsigned s_generation;
static bool s_running,s_paused;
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
static void prepare(cover_job_slot_t *job,unsigned generation) {
    book_cover_job_t *q=&job->request;unsigned sw=BOOK_COVER_W,sh=BOOK_COVER_H;
    struct stat st;if(!current(generation)||stat(q->path,&st)||!S_ISREG(st.st_mode))return;
    if(job->automatic&&(job->result.size!=st.st_size||job->result.modified!=st.st_mtime))return;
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
        if(heap_caps_get_free_size(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)<need+1536u*1024u)return;
        gray=heap_caps_malloc(need,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!gray)return;
        int result=book_cover_load_io(q->path,q->title,q->author,gray,q->list,&sw,&sh,&job->auto_cache);
        if(result<0){free(gray);return;}
        if(!current(generation)){free(gray);return;}
        if(!result){job->result.pixels=gray;job->state=AUTO;return;}
    }
    if(!q->fast){job->result.pixels=gray;q->width=sw;q->height=sh;goto ready;}
    if(q->natural){q->width=sw;q->height=sh;q->stride=(sw+7)/8;}
    uint8_t *bits=heap_caps_calloc(q->height,q->stride,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!bits){free(gray);return;}
    book_crop_t crop=book_cover_crop(sw,sh,q->width,q->height);
    for(unsigned y=0;y<q->height;++y){
        if(!(y&15)&&!current(generation)){free(bits);free(gray);return;}
        unsigned sy=crop.y+(uint64_t)y*crop.height/q->height;
        for(unsigned x=0;x<q->width;++x){
            unsigned sx=crop.x+(uint64_t)x*crop.width/q->width;
            uint8_t tone=contrast_gray(gray[(size_t)sy*sw+sx],q->contrast);
            bool white=q->natural?ui_image_dither_bw(tone,x,y):ui_image_dither_cover_bw((tone>>4)*17u,q->x+x,q->y+y);
            if(white)bits[(size_t)y*q->stride+x/8]|=1u<<(x&7);
        }
    }
    job->result.white_edge=q->natural?false:white_edge(gray,sw,sh,q);free(gray);
    if(!current(generation)){free(bits);return;}
    book_fast_cover_key_t key={q->width,q->height,q->stride,q->contrast,q->phase};
    if(job->auto_cache||!from_auto)book_cover_fast_cache_write_checked(q->path,q->title,q->author,key,bits,job->result.white_edge,st.st_size,st.st_mtime);
    job->result.pixels=bits;job->result.fast=true;
ready:
    job->result.width=q->width;job->result.height=q->height;
    struct stat after;
    if(stat(q->path,&after)||after.st_size!=st.st_size||after.st_mtime!=st.st_mtime){free(job->result.pixels);job->result.pixels=NULL;}
}
static void worker(void *unused) {
    (void)unused;
    unsigned handled=0;
    // 62b：整批作业期间按住后台的 FAT 全表扫描（f_getfree 实测 3.68 s 占卷锁）。
    // 62b: hold the whole-FAT free-space scan for the lifetime of this batch.
    read_pico_sd_space_hold(true);
    ESP_LOGI("covers", "cover jobs: worker begin");
    for(;;){
        cover_job_slot_t job={0};int slot=-1;unsigned generation;
        portENTER_CRITICAL(&s_lock);
        if(!s_paused&&s_jobs)for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS;++i)if(s_jobs[i].state==QUEUED){slot=(int)i;break;}
        if(slot<0){if(s_worker_task==xTaskGetCurrentTaskHandle())s_running=false;portEXIT_CRITICAL(&s_lock);break;}
        job=s_jobs[slot];s_jobs[slot].automatic=NULL;s_jobs[slot].state=RUNNING;generation=s_generation;
        s_progress_us=esp_timer_get_time();
        portEXIT_CRITICAL(&s_lock);
        const int64_t t0=esp_timer_get_time();
        prepare(&job,generation);
        const int64_t dt=esp_timer_get_time()-t0;
        const bool ok=job.result.pixels!=NULL;
        s_progress_us=esp_timer_get_time();
        portENTER_CRITICAL(&s_lock);
        if(!s_paused&&generation==s_generation){
            s_jobs[slot].auto_cache=job.auto_cache;s_jobs[slot].result=job.result;s_jobs[slot].state=job.result.pixels?(job.state==AUTO?AUTO:READY):FAILED;
            job.result.pixels=NULL;
        }
        portEXIT_CRITICAL(&s_lock);
        // 62b：一张一行。dt 是判读「卡在哪」的唯一入口——毫秒级失败是 stat/内存，
        // 秒级是 FAT 读，十几秒以上是卷锁等待。
        // 62b: one line per cover. dt is the only way to tell where it stopped: a
        // millisecond failure is stat/memory, seconds is the FAT read, tens of seconds
        // is waiting on the volume lock.
        ESP_LOGI("covers", "cover job: slot=%d %s dt=%lldus fast=%d", slot, ok ? "ok" : "fail",
                 (long long)dt, (int)job.request.fast);
        free(job.result.pixels);free(job.automatic);++handled;vTaskDelay(1);
    }
    read_pico_sd_space_hold(false);
    ESP_LOGI("covers", "cover jobs: worker end handled=%u", handled);
    vTaskDelete(NULL);
}
static void start_worker(void) {
    portENTER_CRITICAL(&s_lock);bool queued=false;
    if(s_jobs)for(unsigned i=0;i<BOOK_COVER_JOB_SLOTS;++i)queued|=s_jobs[i].state==QUEUED;
    bool start=queued&&!s_running&&!s_paused;if(start)s_running=true;portEXIT_CRITICAL(&s_lock);
    if(!start)return;
    s_progress_us=esp_timer_get_time();
    TaskHandle_t task=NULL;
    if(xTaskCreate(worker,"covers",12288,NULL,1,&task)!=pdPASS){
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
        s_jobs[slot].state = EMPTY;
    }
    portEXIT_CRITICAL(&s_lock);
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
