#include "heartbeat.h"
#include "types.h"
#include "work_stealing.h"
#include <pthread/qos.h>
#include <time.h>

#define CACHE_LINE 128

// ============================= THREAD STATE
typedef struct {
    jobref *head, *tail;
} promotable_jobs;

typedef struct {
    _Atomic bool v;
    char pad[CACHE_LINE - sizeof(_Atomic bool)];
} hb_flag;

    char pad_front[CACHE_LINE];
    promotable_jobs pj;
    size_t beat_count;
    char pad_back[CACHE_LINE];
} thread_state;

static _Thread_local thread_state ts;

// ============================= HEARTBEAT
static hb_flag flags[MAX_THREADS];
static pthread_t hb_thread;
static _Atomic bool hb_stop;
static u64 beat_interval;

static void *heartbeat_thread(void *arg) {
    (void)arg;
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    struct timespec iv = {
        .tv_sec = beat_interval / 1000000000ull,
        .tv_nsec = beat_interval % 1000000000ull,
    };

    while (!hb_stop) {
        nanosleep(&iv, NULL);
        for (size_t i = 0; i < nthreads; ++i)
            atomic_store_explicit(&flags[i].v, 1, memory_order_relaxed);
    }
    return NULL;
}

/*
 * Checks whether a heartbeat has elapsed.
 */
bool beat(thread_state *ts) {
    if (!atomic_load_explicit(ts->flag, memory_order_relaxed))
        return 0;
    atomic_store_explicit(ts->flag, 0, memory_order_relaxed);
    return 1;
}

// ============================= PROMOTABLE JOB LIST

/*
 * wires j as the head of the jobs list
 */
void enque(jobref *j) {
    j->next = ts.pj.head;
    j->prev = NULL;
    if (ts.pj.head == NULL) {
        ts.pj.tail = j;
    } else {
        ts.pj.head->prev = j;
    }
    ts.pj.head = j;
}

/*
 * returns the oldest promotable job
 */
jobref *pop_hb() {
    jobref *j = ts.pj.tail;
    if (!j) {
        return NULL;
    }
    ts.pj.tail = j->prev;
    if (ts.pj.tail) {
        ts.pj.tail->next = NULL;
    } else {
        ts.pj.head = NULL;
    }
    return j;
}

// ============================= FORK
/*
 * get oldest promotable job, push to the work stealing deque
 */
void promote() {
    jobref *jr = pop_hb();
    if (jr) {
        push_ws(jr->j);
    }
}

void hb_fork(jobref *jr) {
    jr->j->done = 0;
    enque(jr);
    if (beat()) {
        promote();
    }
}

// ============================= JOIN
/*
 * Joins job j.
 * If j was claimed, does some other work while waiting for j to finish.
 */
void hb_join(jobref *jr) {
    if (ts.pj.head == jr) {
        job *j = ts.pj.head->j;
        ts.pj.head = ts.pj.head->next;

        (j->fn)(j->arg);
        j->done = 1;
        return;
    }
    job *j = jr->j;
    while (!j->done) {
        ws_do_work();
    }
}

// ============================= INIT/SHUTDOWN
void hb_thread_init(size_t id) { ts.flag = &flags[id].v; }

void hb_runtime_init(size_t nt, u64 interval) {
    hb_stop = 0;
    beat_interval = interval;
    ws_init(nt, hb_thread_init);
    pthread_create(&hb_thread, NULL, heartbeat_thread, NULL);
}

void hb_runtime_shutdown() {
    hb_stop = 1;
    pthread_join(hb_thread, NULL);
    ws_shutdown();
}
