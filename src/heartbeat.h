#pragma once

#include "work_stealing.h"
#include <stddef.h>

typedef struct thread_state thread_state;
thread_state *hb_state(void);

// ============================= PROMOTABLE JOB LIST
typedef struct jobref jobref;
struct jobref {
    job *j;
    jobref *next, *prev;
};
// ============================= HEARTBEAT
bool beat(thread_state *ts);
// ============================= FORK
void hb_fork(jobref *j, thread_state *ts);

// ============================= JOIN
bool hb_join(jobref *jr, thread_state *ts);

// ============================= INIT/SHUTDOWN
void hb_runtime_init(size_t nt, u64 interval);
void hb_runtime_shutdown();
