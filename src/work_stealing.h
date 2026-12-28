#pragma once

#include "types.h"
#include <pthread.h>
#include <stdatomic.h>

#define MAX_THREADS 64
extern size_t nthreads; // number of threads used
// ============================= JOB
typedef struct {
    void (*fn)(void *arg);
    void *arg;
    _Atomic i32 done;
} job;

// ============================= DEQUE
void push_ws(job *j);
job *pop_ws(void);

// ============================= WORKER
void ws_run_job(job *j);
bool ws_do_work(void);

// ============================= INIT/SHUTDOWN
void ws_init(size_t nthreads, void (*init)(size_t id));
void ws_shutdown(void);
