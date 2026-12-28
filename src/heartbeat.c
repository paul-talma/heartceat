#include "heartbeat.h"
#include "types.h"
#include "util.h"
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

struct thread_state {
    char pad_front[CACHE_LINE];
    promotable_jobs promotable_jobs_;
    size_t beat_count;
    _Atomic bool *flag;
    char pad_back[CACHE_LINE];
};

static _Thread_local thread_state ts;

thread_state *hb_state() { return &ts; }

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
 * Wire j at the head of the jobs list.
 */
void enque(jobref *j, thread_state *ts) {
    j->next = ts->promotable_jobs_.head;
    j->prev = NULL;
    // if list was empty, set j as tail
    if (ts->promotable_jobs_.head == NULL) {
        ts->promotable_jobs_.tail = j;
    }
    // otherwise set the previous head's prev to j
    else {
        ts->promotable_jobs_.head->prev = j;
    }
    // set j as new head
    ts->promotable_jobs_.head = j;
}

/*
 * Returns the oldest promotable job.
 */
jobref *pop_hb(thread_state *ts) {
    jobref *j = ts->promotable_jobs_.tail;
    if (!j) {
        return NULL;
    }
    ts->promotable_jobs_.tail = j->prev;
    if (ts->promotable_jobs_.tail) {
        ts->promotable_jobs_.tail->next = NULL;
    } else {
        ts->promotable_jobs_.head = NULL;
    }
    return j;
}

// ============================= FORK
/*
 * get oldest promotable job, push to the work stealing deque
 */
void promote(thread_state *ts) {
    jobref *jr = pop_hb(ts);
    if (jr) {
        jr->j->done = 0;
        push_ws(jr->j);
    }
}

void hb_fork(jobref *jr, thread_state *ts) {
    enque(jr, ts);
    if (beat(ts)) {
        promote(ts);
    }
}

// ============================= JOIN
/*
 * Joins job j.
 * If j is unclaimed, remove from list and return true (caller handles j
 * directly).
 * If j was claimed, does some other work while waiting for j to
 * finish.
 */
#define MAX_SPINS 128

bool hb_join(jobref *jr, thread_state *ts) {
    if (ts->promotable_jobs_.head == jr) {
        ts->promotable_jobs_.head = ts->promotable_jobs_.head->next;
        if (ts->promotable_jobs_.head == NULL)
            ts->promotable_jobs_.tail = NULL;
        else
            ts->promotable_jobs_.head->prev = NULL;
        return 1;
    }
    job *j = jr->j;
    size_t spins = 1;
    while (!j->done) {
        if (ws_do_work()) {
            spins = 1;
            continue;
        }
        backoff(&spins, MAX_SPINS);
    }
    return 0;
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
