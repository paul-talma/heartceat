#include "work_stealing.h"
#include "util.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#define DEQUE_SIZE (1 << 16)
#define CLDEQUE_SIZE (1 << 16)
#define SLOT(i) ((i) & (DEQUE_SIZE - 1)) // same as i % deque_size

#define MAX_SPINS 1024

size_t nthreads;

// ============================= DEQUE
/*
 * A per-worker deque holding that worker's jobs.
 * Head points to first job, tail to one past last.
 */
typedef struct {
    job *jobs[DEQUE_SIZE];
    size_t head, tail;
    pthread_mutex_t mut;
} deque;

static deque deques[MAX_THREADS];
static pthread_t threads[MAX_THREADS];
static _Thread_local deque *self;
static _Atomic i32 stop;

/*
 * Add a job at the end of the deque.
 * Error out if deque is full.
 */
static void push(deque *d, job *j) {
    pthread_mutex_lock(&d->mut);
    // deque full
    if (d->tail - d->head == DEQUE_SIZE) {
        printf("Too many jobs on deque\n");
        exit(1);
    }
    d->jobs[SLOT(d->tail++)] = j;
    pthread_mutex_unlock(&d->mut);
}

/*
 * Pop a job from the end of the deque.
 * This function is for the deque owner. Thieves `steal()` instead.
 *
 * Returns:
 * Job pointer if deque is non-empty, NULL otherwise.
 */
static job *pop(deque *d) {
    pthread_mutex_lock(&d->mut);
    if (d->head == d->tail) { // deque empty
        pthread_mutex_unlock(&d->mut);
        return NULL;
    }
    job *j = d->jobs[SLOT(--d->tail)];
    pthread_mutex_unlock(&d->mut);
    return j;
}

/*
 * Steal a job from the front of the queue.
 * This function is for thieves. Deque owners `pop()` instead.
 * Acquires a lock on the deque.
 *
 * Args
 * `d`: pointer to a deque
 *
 * Returns:
 * A pointer to a job if `d` is non-empty, otherwise `NULL`.
 */
static job *steal(deque *d) {
    pthread_mutex_lock(&d->mut);
    if (d->head == d->tail) { // deque empty
        pthread_mutex_unlock(&d->mut);
        return NULL;
    }
    job *j = d->jobs[SLOT(d->head++)];
    pthread_mutex_unlock(&d->mut);
    return j;
}

/*
 * Public wrappers for push and pop;
 */
void push_ws(job *j) { push(self, j); }

job *pop_ws() { return pop(self); }

// ============================= WORKER
/*
 * Looks for a job in other workers' deques.
 * Skips empty deques.
 * Workers start searching at their right hand neighbor because I don't know how
 * to do rng in C.
 * TODO: randomize start.
 */
static job *try_steal() {
    size_t me = self - deques;
    for (size_t k = 1; k < nthreads; ++k) {
        job *j = steal(&deques[(me + k) % nthreads]);
        if (j)
            return j;
    }
    return NULL;
}

/*
 * Runs and marks a job as done.
 *
 * Args
 * `j`: pointer to a job
 */
void ws_run_job(job *j) {
    (j->fn)(j->arg);
    j->done = 1;
}

/*
 * Fetches a job (from own deque or steals if empty) and runs it.
 * Returns if no job found.
 */
bool ws_do_work(void) {
    job *j;
    j = pop(self);
    if (!j)
        j = try_steal();
    if (!j) {
        return 0;
    }
    ws_run_job(j);
    return 0;
}

/*
 * Per-thread init function.
 */
static void (*thread_init)(size_t id);

/*
 * workers pop jobs from their queue or steal from others'
 * until told to stop
 * also initializes `self` deque
 */
static void *worker(void *arg) {
    size_t worker_id = (size_t)arg;
    self = &deques[worker_id];
    if (thread_init)
        thread_init(worker_id);
    size_t spins = 1;
    while (!stop) {
        ws_do_work();
    }
    return NULL;
}

// ============================= INIT/SHUTDOWN
/*
 * initializes the work-stealing scheduler
 * nt: number of threads to use (usually # of machine cores)
 *
 * initializes the worker deques
 * creates a thread per worker
 */
void ws_init(size_t nt, void (*init)(size_t id)) {
    if (64 < nt) {
        printf("-p must be at most 64\n");
        exit(1);
    }
    nthreads = nt;
    stop = 0;
    thread_init = init;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64 << 20);
    for (size_t i = 0; i < nt; ++i) {
        pthread_mutex_init(&deques[i].mut, NULL);
    }
    for (size_t i = 1; i < nt; ++i) {
        pthread_create(&threads[i], &attr, worker, (void *)i);
    }
    self = &deques[0];
    if (thread_init)
        thread_init(0);
    pthread_attr_destroy(&attr);
}

/*
 * sets stop flag for workers and joins threads
 */
void ws_shutdown() {
    stop = 1;
    for (size_t i = 1; i < nthreads; ++i) {
        pthread_join(threads[i], NULL);
    }
}
