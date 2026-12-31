/*
 * ArgonOS - threads inside a process, and the objects they synchronise with.
 *
 * A thin layer over FreeRTOS, and thin on purpose: what an application gets is
 * the scheduler that is already there, not a runtime of our own.  What this adds
 * is ownership.  Every thread, mutex, semaphore and queue is written down in the
 * process that created it, so ending that process ends them too - which is the
 * difference between a system that can stop a misbehaving application and one
 * that can only reboot.
 *
 * Everything here refuses rather than leaks: a resource that cannot be recorded
 * is not handed out, because a resource nobody owns outlives the process and
 * there is no second chance to notice.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "proc/proc_internal.h"

#include <stdio.h>
#include <string.h>

#include <argon/budget.h>
#include <argon/kernel.h>
#include <argon/log.h>
#include <argon/service.h>

#include <argon/port/mem.h>
#include <argon/port/sync.h>
#include <argon/port/task.h>

/*
 * Bounds, and why these ones.  A thread costs a stack (internal SRAM first,
 * PSRAM fallback); four per process at the default 8 KB is still a sum worth
 * being deliberate about.  The stack is clamped for the same reason: an
 * application that asks for a megabyte of stack has made a mistake, and failing
 * at create() is a better place to find out.
 */
#define AG_THREAD_STACK_MIN (2u * 1024u)
#define AG_THREAD_STACK_MAX (32u * 1024u)
#define AG_THREAD_STACK_DEFAULT (8u * 1024u)
#define AG_THREAD_MAX_PER_PROC 4

/* Below the supervisor, always: a thread must not be able to outrank it. */
#define AG_THREAD_PRIO_MIN 1
#define AG_THREAD_PRIO_MAX 10

/*
 * Threads that have ended and been joined, out of the list.
 *
 * They were counted until the process ended, so the fifth thread of a program
 * was refused however few were running: GLIDE makes one each time a program
 * hands it the screen back, and after four of them drew on one core
 * (31 Dec 2026).  Not in join itself, where another may be waiting for the same
 * thread; and not a finished one nobody joined, whose handle is still good.
 */
static void forget_joined(proc_t *p) /* the process table's lock is held */
{
    for (uint32_t i = 0; i < AG_PROC_RES_MAX; i++) {
        if (p->res_slots[i].type != AG_RES_THREAD) {
            continue;
        }
        ag_thread_rec_t *rec = (ag_thread_rec_t *)p->res_slots[i].ref;
        if (rec != NULL && rec->finished && rec->joined &&
            ag_reslist_remove(&p->res, AG_RES_THREAD, rec, NULL)) {
            ag_port_free(rec);
        }
    }
}

static uint32_t thread_count(const proc_t *p)
{
    return ag_reslist_count_of(&p->res, AG_RES_THREAD);
}

bool ag_thread_owns(const void *record, ag_port_task_t task)
{
    const ag_thread_rec_t *rec = (const ag_thread_rec_t *)record;
    return rec != NULL && rec->task == task;
}

/*
 * How long a dying thread is given to come out of the kernel, and how often it
 * is asked.  Ten milliseconds is longer than any console write on this board
 * and the loop is bounded at two seconds, which is far longer than anything
 * that holds one of these locks legitimately.
 */
#define AG_THREAD_UNLOCK_WAIT_MS 10u
#define AG_THREAD_UNLOCK_TRIES   200u

void ag_thread_release(void *record)
{
    ag_thread_rec_t *rec = (ag_thread_rec_t *)record;

    if (rec == NULL) {
        return;
    }
    /*
     * A thread that has already run off its own end has deleted itself; its
     * handle is stale and must not be deleted twice.
     */
    if (!rec->finished && rec->task != NULL) {
        /*
         * ARGON: not while it is inside the kernel holding a lock.
         *
         * Pitfall 21, applied in only one of the two places it had to be.
         * ag_proc_kill asks holds_kernel_lock before deleting a process's MAIN
         * task and refuses when the answer is yes - "killing it here would
         * trade a hung application for a hung system" - and this path, which
         * deletes the process's THREADS, asked nothing at all.
         *
         * It cost a dead board on 16 September 2026, in the middle of Maxim's
         * game.  Fallout faulted (a null picture handed to a blit), the fault
         * was recovered as designed, and then the reclaim deleted the port's
         * report-printer thread - whose whole job is writing blocks to the
         * console, and which therefore holds the console's recursive mutex for
         * milliseconds at a time.  FreeRTOS lets only the owner release a
         * recursive mutex, so a deleted owner holds it for ever: from that
         * instant nothing in the system could print, including the shell, and
         * the board looked hung while it was running.  The [fault] line got
         * out only because it is written with esp_rom_printf, which does not
         * go through the console at all.
         *
         * So the thread is given a bounded while to come out, and if it will
         * not, it is left alone and said so.  A leaked task is a line in the
         * journal; a lost console is a board that has to be power-cycled, and
         * Maxim had to do exactly that.
         */
        /*
         * And stopped before it is asked, not asked and then deleted: the
         * thread runs on in between, and can walk into a lock in the moment
         * after the answer (see stop_outside_kernel in proc.c).
         */
        bool stopped = false;
        for (unsigned i = 0; i < AG_THREAD_UNLOCK_TRIES; i++) {
            stopped = ag_proc_task_stop_outside_kernel(rec->task);
            if (stopped) {
                break;
            }
            ag_port_task_delay(AG_THREAD_UNLOCK_WAIT_MS);
        }

        if (!stopped) {
            ag_log(AG_LOG_ERROR, "thread",
                   "a thread (task %p) is inside the kernel holding a lock "
                   "after 2 s; left running rather than killed - deleting it "
                   "would take the console down with it",
                   (void *)rec->task);
            rec->finished = true;   /* nobody is to try again */
            ag_port_free(rec);
            return;
        }

        ag_budget_forget(rec->task);
        ag_port_task_delete(rec->task);
    }
    ag_port_free(rec);
}

/*
 * Between the application's function and FreeRTOS, so that a thread which simply
 * returns is tidied up rather than falling off the end of a task - which
 * FreeRTOS treats as a fatal error.
 */
static void thread_entry(void *arg)
{
    ag_thread_rec_t *rec = (ag_thread_rec_t *)arg;

    if (rec->fn != NULL) {
        rec->fn(rec->arg);
    }

    /*
     * Marked before the task goes away, so that whoever joins or reclaims knows
     * not to delete a handle that no longer exists.  The record itself stays in
     * the process's resource list and is freed with it: freeing it here would
     * race with a joiner reading the flag.
     */
    rec->finished = true;
    ag_budget_forget(ag_port_task_self());
    ag_port_task_delete(NULL);
}

/*
 * The body of create(), with the process named rather than taken from whoever
 * is calling.
 *
 * Both are needed and they are not the same question.  An application creating
 * a thread of its own is the caller's process, always.  A thread of a CLUSTER
 * job is asked for by the node next door, and it arrives on the link's task -
 * which belongs to no process at all, so "the caller's" would be NULL and the
 * thread could not be owned by anything.  Naming the process is what lets the
 * thread still belong to the program it runs inside, and therefore still be
 * reclaimed when that program ends.
 */
static ag_thread_t thread_create_in(proc_t *p, void (*fn)(void *), void *arg,
                                    const char *name, size_t stack,
                                    int priority, uint32_t flags)
{
    if (fn == NULL) {
        return NULL;
    }
    if (p == NULL) {
        /* The kernel does not create threads through the application's ABI. */
        return NULL;
    }

    ag_proc_table_lock();

    forget_joined(p);
    if (thread_count(p) >= AG_THREAD_MAX_PER_PROC) {
        ag_log(AG_LOG_WARN, "proc", "%s already has %u threads", p->name,
               (unsigned)AG_THREAD_MAX_PER_PROC);
        ag_proc_table_unlock();
        return NULL;
    }

    size_t want = (stack != 0) ? stack : AG_THREAD_STACK_DEFAULT;
    if (want < AG_THREAD_STACK_MIN) {
        want = AG_THREAD_STACK_MIN;
    }
    if (want > AG_THREAD_STACK_MAX) {
        want = AG_THREAD_STACK_MAX;
    }

    int prio = (priority != 0) ? priority : AG_THREAD_PRIO_MIN;
    if (prio < AG_THREAD_PRIO_MIN) {
        prio = AG_THREAD_PRIO_MIN;
    }
    if (prio > AG_THREAD_PRIO_MAX) {
        prio = AG_THREAD_PRIO_MAX;
    }

    /*
     * The record is in the kernel's internal heap, not the process arena: the
     * arena is released while these records are still being used to stop the
     * threads that were allocating from it.
     */
    ag_thread_rec_t *rec = (ag_thread_rec_t *)ag_port_calloc(
        1, sizeof(*rec), AG_MEM_FAST | AG_MEM_BYTE);
    if (rec == NULL) {
        ag_proc_table_unlock();
        return NULL;
    }
    rec->fn = fn;
    rec->arg = arg;

    /* Recorded before it exists: a thread that starts running before it is
     * written down is a thread the process might not own. */
    if (ag_reslist_add(&p->res, AG_RES_THREAD, rec, (uint32_t)want) != AG_OK) {
        ag_log(AG_LOG_WARN, "proc", "%s holds too many resources for a thread",
               p->name);
        ag_port_free(rec);
        ag_proc_table_unlock();
        return NULL;
    }

    int core;
    if (flags & AG_THREAD_ANY_CORE) {
        core = AG_PORT_ANY_CORE;
    } else if (flags & AG_THREAD_SYS_CORE) {
        core = 0;
    } else {
        core = (int)ag_sysinfo()->app_core;
    }

    char label[16];
    snprintf(label, sizeof(label), "%.11s/t", (name != NULL) ? name : p->name);

    ag_port_task_t task = NULL;
    if (!ag_proc_task_create_app(thread_entry, label, (uint32_t)want, rec,
                                 (unsigned)prio, core, &task)) {
        (void)ag_reslist_remove(&p->res, AG_RES_THREAD, rec, NULL);
        ag_port_free(rec);
        ag_proc_table_unlock();
        ag_log(AG_LOG_WARN, "proc", "%s: no memory for a %u byte thread stack",
               p->name, (unsigned)want);
        return NULL;
    }
    rec->task = task;
    /*
     * A thread says what it needs by its priority, and pays for it (2 Oct
     * 2026): one above applications is charged a budget like a driver's
     * task and held below them once it overruns; one at the ordinary
     * priority is watched for fairness like the process's own task.
     */
    if ((unsigned)prio > AG_BUDGET_FAIR_PRIO) {
        (void)ag_budget_watch(task, label, (unsigned)prio, 0u);
    } else if ((unsigned)prio == AG_BUDGET_FAIR_PRIO) {
        (void)ag_budget_fair(task, label, (uint32_t)p->pid);
    }

    ag_proc_table_unlock();
    return (ag_thread_t)rec;
}

static ag_thread_t api_create(void (*fn)(void *), void *arg, const char *name,
                              size_t stack, int priority, uint32_t flags)
{
    return thread_create_in(ag_proc_current(), fn, arg, name, stack, priority,
                            flags);
}

ag_thread_t ag_thread_create_in(ag_pid_t pid, void (*fn)(void *), void *arg,
                                const char *name, size_t stack, int priority,
                                uint32_t flags)
{
    ag_proc_table_lock();
    proc_t *p = ag_proc_by_pid(pid);
    ag_proc_table_unlock();
    /*
     * The pointer is used after the lock is dropped, which is safe for the one
     * thing it is used for: a slot is only freed once its process's task has
     * gone, and the caller here is asking on behalf of a process it has just
     * seen alive.  thread_create_in takes the lock again for the change itself.
     */
    return thread_create_in(p, fn, arg, name, stack, priority, flags);
}

/*
 * Marks the calling thread's record as done.  Every path by which a thread stops
 * running has to go through this before deleting itself, or the reclaim at the
 * end of the process will delete a task that no longer exists - which is not an
 * error FreeRTOS reports, it is a freed TCB used again, and the system stops
 * making sense silently.  That cost an evening.
 */
void ag_thread_mark_self_finished(void)
{
    proc_t *p = ag_proc_current();
    const ag_port_task_t me = ag_port_task_self();

    if (p == NULL) {
        return;
    }
    for (uint32_t i = 0; i < AG_PROC_RES_MAX; i++) {
        if (p->res_slots[i].type == AG_RES_THREAD &&
            ag_thread_owns(p->res_slots[i].ref, me)) {
            ((ag_thread_rec_t *)p->res_slots[i].ref)->finished = true;
            return;
        }
    }
}

static void api_exit(void)
{
    /*
     * Ending the calling thread.  The record stays in the process's list, marked
     * finished, and is freed when the process ends - the same path a thread that
     * simply returned takes.
     */
    ag_thread_mark_self_finished();
    ag_budget_forget(ag_port_task_self());
    ag_port_task_delete(NULL);
}

/*
 * Waiting for a thread to finish.  Polled rather than signalled: FreeRTOS has no
 * join, and a semaphore per thread would have to be taken by exactly one waiter
 * to work - whereas polling a flag is correct however many join it, and join is
 * not on anybody's fast path.
 */
static ag_err_t api_join(ag_thread_t t, uint32_t timeout_ms)
{
    ag_thread_rec_t *rec = (ag_thread_rec_t *)t;

    if (rec == NULL) {
        return -AG_EINVAL;
    }

    for (uint32_t waited = 0;; waited += 10) {
        if (rec->finished) {
            rec->joined = true;
            return AG_OK;
        }
        if (timeout_ms != UINT32_MAX && waited >= timeout_ms) {
            return -AG_ETIMEDOUT;
        }
        ag_port_task_delay(ag_port_ms_to_ticks(10));
    }
}

static void api_yield(void) { taskYIELD(); }

static void api_sleep_ms(uint32_t ms) { ag_port_task_delay(ag_port_ms_to_ticks(ms)); }

static ag_thread_t api_self(void)
{
    proc_t *p = ag_proc_current();
    const ag_port_task_t me = ag_port_task_self();

    if (p != NULL) {
        for (uint32_t i = 0; i < AG_PROC_RES_MAX; i++) {
            if (p->res_slots[i].type == AG_RES_THREAD &&
                ag_thread_owns(p->res_slots[i].ref, me)) {
                return (ag_thread_t)p->res_slots[i].ref;
            }
        }
    }
    return NULL; /* the process's main thread has no record of its own */
}

/* ---------------------------------------------------------------------- */
/* Synchronisation objects                                                */
/* ---------------------------------------------------------------------- */

/*
 * Each of these is recorded against the process, so that ending it takes them
 * with it.  An object that could not be recorded is deleted again and the call
 * fails: handing out something nobody owns is how a leak survives the process
 * that made it.
 */
static void *keep(ag_res_type_t type, void *object)
{
    proc_t *p = ag_proc_current();

    if (object == NULL) {
        return NULL;
    }
    if (p == NULL) {
        return object; /* the kernel's own objects are the kernel's business */
    }

    ag_proc_table_lock();
    const ag_err_t err = ag_reslist_add(&p->res, type, object, 0);
    ag_proc_table_unlock();

    if (err != AG_OK) {
        ag_log(AG_LOG_WARN, "proc", "%s holds %u resources already; no %s",
               p->name, (unsigned)ag_reslist_count(&p->res),
               ag_res_type_name(type));
        return NULL;
    }
    return object;
}

/* False when the process does not hold it, which is a double delete. */
static bool forget(ag_res_type_t type, void *object)
{
    proc_t *p = ag_proc_current();

    if (object == NULL) {
        return false;
    }
    if (p == NULL) {
        return true;
    }

    ag_proc_table_lock();
    const bool held = ag_reslist_remove(&p->res, type, object, NULL);
    ag_proc_table_unlock();

    if (!held) {
        ag_log(AG_LOG_WARN, "proc", "%s released a %s it does not own", p->name,
               ag_res_type_name(type));
    }
    return held;
}

static ag_mutex_t api_mutex_create(void)
{
    ag_port_mutex_t m = ag_port_mutex_new();
    void           *kept = keep(AG_RES_MUTEX, m);

    if (kept == NULL && m != NULL) {
        ag_port_mutex_free(m);
    }
    return (ag_mutex_t)kept;
}

static void api_mutex_delete(ag_mutex_t m)
{
    if (forget(AG_RES_MUTEX, m)) {
        ag_port_mutex_free((ag_port_mutex_t)m);
    }
}

static bool api_mutex_lock(ag_mutex_t m, uint32_t timeout_ms)
{
    if (m == NULL) {
        return false;
    }
    const ag_port_ticks_t ticks = (timeout_ms == UINT32_MAX)
                                      ? AG_PORT_FOREVER
                                      : ag_port_ms_to_ticks(timeout_ms);
    return ag_port_mutex_take((ag_port_mutex_t)m, ticks);
}

static void api_mutex_unlock(ag_mutex_t m)
{
    if (m != NULL) {
        (void)ag_port_mutex_give((ag_port_mutex_t)m);
    }
}

static ag_sem_t api_sem_create(uint32_t initial, uint32_t max)
{
    if (max == 0) {
        max = 1;
    }
    if (initial > max) {
        initial = max;
    }

    ag_port_sem_t s = ag_port_sem_new_counting(max, initial);
    void         *kept = keep(AG_RES_SEM, s);

    if (kept == NULL && s != NULL) {
        ag_port_sem_free(s);
    }
    return (ag_sem_t)kept;
}

static void api_sem_delete(ag_sem_t s)
{
    if (forget(AG_RES_SEM, s)) {
        ag_port_sem_free((ag_port_sem_t)s);
    }
}

static bool api_sem_take(ag_sem_t s, uint32_t timeout_ms)
{
    if (s == NULL) {
        return false;
    }
    const ag_port_ticks_t ticks = (timeout_ms == UINT32_MAX)
                                      ? AG_PORT_FOREVER
                                      : ag_port_ms_to_ticks(timeout_ms);
    return ag_port_sem_take((ag_port_sem_t)s, ticks);
}

static void api_sem_give(ag_sem_t s)
{
    if (s != NULL) {
        (void)ag_port_sem_give((ag_port_sem_t)s);
    }
}

static ag_queue_t api_queue_create(uint32_t items, size_t item_size)
{
    if (items == 0 || item_size == 0) {
        return NULL;
    }

    ag_port_queue_t q = ag_port_queue_new(items, (uint32_t)item_size);
    void           *kept = keep(AG_RES_QUEUE, q);

    if (kept == NULL && q != NULL) {
        ag_port_queue_free(q);
    }
    return (ag_queue_t)kept;
}

static void api_queue_delete(ag_queue_t q)
{
    if (forget(AG_RES_QUEUE, q)) {
        ag_port_queue_free((ag_port_queue_t)q);
    }
}

static bool api_queue_send(ag_queue_t q, const void *item, uint32_t timeout_ms)
{
    if (q == NULL || item == NULL) {
        return false;
    }
    const ag_port_ticks_t ticks = (timeout_ms == UINT32_MAX)
                                      ? AG_PORT_FOREVER
                                      : ag_port_ms_to_ticks(timeout_ms);
    return ag_port_queue_send((ag_port_queue_t)q, item, ticks);
}

static bool api_queue_recv(ag_queue_t q, void *item, uint32_t timeout_ms)
{
    if (q == NULL || item == NULL) {
        return false;
    }
    const ag_port_ticks_t ticks = (timeout_ms == UINT32_MAX)
                                      ? AG_PORT_FOREVER
                                      : ag_port_ms_to_ticks(timeout_ms);
    return ag_port_queue_recv((ag_port_queue_t)q, item, ticks);
}

/*
 * "Disable preemption on the current core", which is what suspending the
 * scheduler does on this port - and unlike a spinlock it nests, so an
 * application that takes it twice gets what it expects instead of a panic.
 * Interrupts keep running: this is not a way to talk to hardware, it is a way to
 * finish a short piece of work without being switched out.
 */
static void api_critical_enter(void) { ag_port_sched_lock(); }
static void api_critical_exit(void) { ag_port_sched_unlock(); }

/*
 * The low tide of this task's stack.  See task->stack_left: it is asked by code
 * running on a stack somebody else sized.
 */
static uint32_t api_stack_left(void)
{
    return (uint32_t)ag_port_task_stack_unused(NULL);
}

const ag_task_api_t ag_task_api_table = {
    .size = sizeof(ag_task_api_t),
    .create = api_create,
    .exit = api_exit,
    .join = api_join,
    .yield = api_yield,
    .sleep_ms = api_sleep_ms,
    .self = api_self,
    .mutex_create = api_mutex_create,
    .mutex_delete = api_mutex_delete,
    .mutex_lock = api_mutex_lock,
    .mutex_unlock = api_mutex_unlock,
    .sem_create = api_sem_create,
    .sem_delete = api_sem_delete,
    .sem_take = api_sem_take,
    .sem_give = api_sem_give,
    .queue_create = api_queue_create,
    .queue_delete = api_queue_delete,
    .queue_send = api_queue_send,
    .queue_recv = api_queue_recv,
    .svc_start = ag_svc_start,
    .svc_stopping = ag_svc_stopping,
    .critical_enter = api_critical_enter,
    .critical_exit = api_critical_exit,
    .stack_left = api_stack_left,
};
