#include <assert.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "line_queue.h"
#include "render_method.h"

static inline int ceil_div(int x, int y) {
    return x / y + (x % y != 0);
}

/// Initialize the line queue and allocate memory.
LineQueue_t lq_init(int queue_len, int element_size) {
    LineQueue_t queue;
    queue.element_size = element_size;
    queue.size = queue_len;
    queue.current = 0;
    queue.last = 0;

    int elem_buf_size = ceil_div(element_size, 16) * 16;

    // 64 内存归因：这里原来 calloc(queue.size, elem_buf_size) 把「指针数组」按
    // element_size 放大申请（2×64×176 = 22,528 B 内部堆，实际指针数组只需 512 B×2），
    // 且元素缓冲也全在内部堆，两项合计 ~45 KB，直接把内部最大连续块压到 7 KB。
    // 指针数组按 sizeof(*queue.bufs) 精确申请；元素缓冲迁 PSRAM，失败回落内部。
    // 64 memory attribution: the pointer array was calloc'd with element_size instead of
    // sizeof(pointer) (22.5 KB wasted internal), and all element buffers were internal too,
    // pushing the largest internal block down to 7 KB. Size the pointer array correctly and
    // move the movable element buffers to PSRAM with an internal fallback.
    queue.bufs = heap_caps_calloc(queue.size, sizeof(*queue.bufs), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (queue.bufs == NULL) queue.bufs = calloc(queue.size, sizeof(*queue.bufs));
    assert(queue.bufs != NULL);

    for (int i = 0; i < queue.size; i++) {
        queue.bufs[i] = heap_caps_aligned_alloc(16, elem_buf_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (queue.bufs[i] == NULL)
            queue.bufs[i] = heap_caps_aligned_alloc(16, elem_buf_size, MALLOC_CAP_INTERNAL);
        assert(queue.bufs[i] != NULL);
    }

    return queue;
}

/// Deinitialize the line queue and free memory.
void lq_free(LineQueue_t* queue) {
    for (int i = 0; i < queue->size; i++) {
        heap_caps_free(queue->bufs[i]);
    }

    heap_caps_free(queue->bufs);
}

uint8_t* IRAM_ATTR lq_current(LineQueue_t* queue) {
    int current = atomic_load_explicit(&queue->current, memory_order_acquire);
    int last = atomic_load_explicit(&queue->last, memory_order_acquire);

    if ((current + 1) % queue->size == last) {
        return NULL;
    }
    return queue->bufs[current];
}

void IRAM_ATTR lq_commit(LineQueue_t* queue) {
    int current = atomic_load_explicit(&queue->current, memory_order_acquire);

    if (current == queue->size - 1) {
        queue->current = 0;
    } else {
        atomic_fetch_add(&queue->current, 1);
    }
}

int IRAM_ATTR lq_read(LineQueue_t* queue, uint8_t* dst) {
    int current = atomic_load_explicit(&queue->current, memory_order_acquire);
    int last = atomic_load_explicit(&queue->last, memory_order_acquire);

    if (current == last) {
        return -1;
    }

    memcpy(dst, queue->bufs[last], queue->element_size);

    if (last == queue->size - 1) {
        queue->last = 0;
    } else {
        atomic_fetch_add(&queue->last, 1);
    }
    return 0;
}

void IRAM_ATTR lq_reset(LineQueue_t* queue) {
    queue->current = 0;
    queue->last = 0;
}
