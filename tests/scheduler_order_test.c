/* Regression: choosing a later high-priority task must not reorder peers. */
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include "scheduler.h"

static void test_order(int pull)
{
    struct TaskManager manager = {0};
    struct WorkerPool pool = {0};
    struct WorkerRegistry registry = {0};
    struct Scheduler scheduler;
    struct Worker worker = {.id = 1, .resources = {
        .available_cpu_percent = 100, .available_memory_mb = 1024}};
    assert(initialize_task_queue(&manager.queue, 4));
    assert(initialize_worker_pool(&pool, 1));
    assert(initialize_worker_registry(&registry, 1));
    assert(add_worker(&pool, &worker));
    assert(register_worker(&registry, &worker));
    initialize_scheduler(&scheduler, &manager, &pool);
    scheduler.registry = &registry;

    /* Advance front and rear so the later insertion wraps the ring. */
    struct Task task = {0};
    for (int i = 0; i < 3; i++) {
        assert(enqueue_task(&manager.queue, &task));
        assert(dequeue_task(&manager.queue, &task));
    }
    const int ids[] = {11, 12, 13, 14};
    const int priorities[] = {0, 0, 5, INT_MIN};
    for (int i = 0; i < 4; i++) {
        task.id = ids[i];
        task.priority = priorities[i];
        assert(submit_task(&manager, &task));
    }
    const int expected[] = {13, 11, 12, 14};
    for (int i = 0; i < 4; i++) {
        struct Worker *selected = NULL;
        int ok = pull ? schedule_next_task_for_worker(&scheduler, &task, 1, &selected)
                      : schedule_next_task(&scheduler, &task, &selected);
        assert(ok && selected && selected->id == 1);
        assert(task.id == expected[i]);
        worker_release_slot(&registry, 1);
    }
    assert(manager.queue.count == 0);
    assert(manager.queue.front == manager.queue.rear);
    destroy_task_queue(&manager.queue);
    destroy_worker_pool(&pool);
    destroy_worker_registry(&registry);
}

int main(void)
{
    test_order(0);
    test_order(1);
    puts("PASS: global and worker-pull scheduling preserve FIFO, wrapped ring and INT_MIN priority");
    return 0;
}
