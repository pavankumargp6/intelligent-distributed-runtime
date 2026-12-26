#ifndef IDR_PERSISTENT_WORKER_H
#define IDR_PERSISTENT_WORKER_H
#include <sys/types.h>
#include "task.h"
#include "worker.h"
#include "gpu_memory.h"

struct PersistentWorker {
    pid_t pid;
    int fd, active;
    uint64_t deadline_ns;
    struct Task task;
    int stream_slots;
    uint64_t budget;
    struct { struct Task task; uint64_t deadline_ns, bytes; int occupied, timed_out; } stream[IDR_STREAM_MAX_SLOTS];
};
#define IDR_PERSISTENT_INIT { .pid=-1, .fd=-1 }

/* Only the agent owns/reaps this child. Never install the ordinary
 * task-child SIGCHLD reaper in persistent mode. */
int idr_persistent_start(struct PersistentWorker *p,const char *path,int inherited_fd,
                         uint64_t configured,uint64_t *budget);
void idr_persistent_stop(struct PersistentWorker *p);
int idr_persistent_begin(struct PersistentWorker *p,const struct Worker *w,const struct Task *task);
/* True when a terminal task can be reported; idle failures clear pid. */
double idr_persistent_wait(struct PersistentWorker *p,double interval);
int idr_persistent_poll(struct PersistentWorker *p,struct Task *result);
#endif
