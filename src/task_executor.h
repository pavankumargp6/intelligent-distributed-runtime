#ifndef TASK_EXECUTOR_H
#define TASK_EXECUTOR_H

#include "task.h"

int start_task(struct Task *task);

int start_assigned_task(struct Task *task);

int wait_for_task(struct Task *task);

/* Cancel a started child and reap its process group. */
void abort_task(struct Task *task, enum TaskState state);

#endif
