/* Optional NuttX provider. Copy while the scheduler owns the TCBs. Never
 * format, draw, retain task pointers or invoke a UI callback inside foreach. */
#ifndef VK_RT_TASKS_H
#define VK_RT_TASKS_H
#include <nuttx/sched.h>
#include <string.h>
#include "viewkiln/workspace/vk_collection.h"

typedef struct {
    vk_collection_cell_t cells[3];
#if CONFIG_TASK_NAME_SIZE > 0
    char name[CONFIG_TASK_NAME_SIZE + 1];
#endif
} vk_rt_task_data_t;

typedef struct {
    vk_collection_row_t *rows;
    vk_rt_task_data_t *data;
    uint32_t capacity, total, priority, state, name;
} vk_rt_tasks_t;

static void vk_rt_copy_task(struct tcb_s *task, void *ctx)
{
    vk_rt_tasks_t *s = ctx;
    uint32_t i = s->total++;
    if(i >= s->capacity) return;
    vk_rt_task_data_t *d = &s->data[i];
    const char *state = task->task_state == TSTATE_TASK_RUNNING ? "Run" :
        task->task_state == TSTATE_TASK_READYTORUN ? "Ready" :
        task->task_state == TSTATE_TASK_PENDING ? "Pend" :
        task->task_state == TSTATE_TASK_INACTIVE ? "Idle" : "Wait";
    d->cells[0] = (vk_collection_cell_t){s->priority, task->sched_priority, NULL};
    d->cells[1] = (vk_collection_cell_t){s->state, 0, state};
    s->rows[i] = (vk_collection_row_t){task->pid, d->cells, 2};
#if CONFIG_TASK_NAME_SIZE > 0
    memcpy(d->name, task->name, CONFIG_TASK_NAME_SIZE);
    d->name[CONFIG_TASK_NAME_SIZE] = 0;
    d->cells[2] = (vk_collection_cell_t){s->name, 0, d->name};
    s->rows[i].count++;
#endif
}

static inline bool vk_rt_tasks_snapshot(vk_snapshot_t *out, vk_collection_row_t *rows,
                                     vk_rt_task_data_t *data, uint32_t capacity, uint32_t revision)
{
    if(!out || !rows || !data || !capacity) return false;
    vk_rt_tasks_t s = {rows, data, capacity, 0, vk_app_hash_name("priority"),
                       vk_app_hash_name("state"), vk_app_hash_name("name")};
    nxsched_foreach(vk_rt_copy_task, &s);
    uint32_t n = s.total < s.capacity ? s.total : s.capacity;
    *out = (vk_snapshot_t){rows, n, s.total, revision};
    return true;
}

/* Compatibility for hosts using the explicit collection API. */
static inline bool vk_rt_tasks_offer(vk_collection_t *list, vk_collection_row_t *rows,
                                     vk_rt_task_data_t *data, uint32_t capacity, uint32_t revision)
{
    vk_snapshot_t batch;
    return list && !list->queued && capacity >= list->capacity &&
           vk_rt_tasks_snapshot(&batch, rows, data, list->capacity, revision) &&
           vk_collection_offer(list, rows, batch.count, batch.total, revision);
}
#endif
