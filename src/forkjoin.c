#include "forkjoin.h"
#include "util.h"

// ============================= FORK
/*
 * pushes a job onto the worker's deque
 */
void fj_fork(job *j) {
    j->done = 0;
    push_ws(j);
}

// ============================= JOIN

#define MAX_SPINS 128

/*
 * waits for job j to finish
 * if j is unclaimed, runs j
 * otherwise, runs other jobs while waiting
 */
void fj_join(job *j) {
    if (pop_ws()) {
        ws_run_job(j);
        return;
    }
    size_t spins = 1;

    while (!j->done) {
        if (ws_do_work()) {
            spins = 1;
            continue;
        }
        backoff(&spins, MAX_SPINS);
    }
}

// ============================= INIT/SHUTDOWN
void fj_init(size_t nt) { ws_init(nt, NULL); }

void fj_shutdown() { ws_shutdown(); }
