/*
 * ArgonOS port contract - tasks, and the tick they are scheduled on.
 *
 * ArgonOS does not bring its own scheduler.  It asks the machine below for
 * pre-emptive tasks with priorities, and builds processes, threads and the
 * supervisor on top of them; a port that cannot pre-empt cannot run this
 * system, and saying so plainly here is more useful than a layer that pretends
 * otherwise.
 *
 * Time here is counted in ticks rather than milliseconds on purpose.  The
 * kernel takes deadlines by subtracting two tick readings, and converting to
 * milliseconds at the boundary would silently change what those deadlines mean
 * on a port with a different tick.  A tick is whatever the port's scheduler
 * runs on; ag_port_ms_to_ticks is the only place that knows the ratio.
 *
 * What a port must supply:
 *
 *   ag_port_task_t              opaque handle to a task
 *   ag_port_ticks_t             the scheduler's time unit
 *   ag_port_task_fn        void (*)(void *) - a task entry point
 *   AG_PORT_FOREVER        a timeout that never expires
 *   AG_PORT_ANY_CORE       as `core`: let the scheduler choose
 *   AG_PORT_TASK_STACK_CAPS  1 if the port can place a task stack by memory
 *                            capability, 0 if the caps argument is ignored
 *
 *   ag_port_ticks_t ag_port_ms_to_ticks(uint32_t ms)
 *   ag_port_ticks_t ag_port_ticks(void)
 *
 *   bool ag_port_task_create(ag_port_task_fn fn, const char *name,
 *                            uint32_t stack_bytes, void *arg, unsigned prio,
 *                            int core, unsigned stack_caps, ag_port_task_t *out)
 *   void ag_port_task_delete(ag_port_task_t t)      NULL means "this task"
 *   void ag_port_task_suspend(ag_port_task_t t)     another task, never NULL
 *   void ag_port_task_resume(ag_port_task_t t)
 *   bool ag_port_task_on_cpu(ag_port_task_t t)      executing on some core now
 *   void ag_port_task_delay(ag_port_ticks_t ticks)
 *   ag_port_task_t ag_port_task_self(void)
 *   void ag_port_task_prio_set(ag_port_task_t t, unsigned prio)
 *   uint32_t ag_port_task_stack_unused(ag_port_task_t t)   NULL means "this task"
 *   int ag_port_task_core(ag_port_task_t t)         NULL means "this task"
 *       The core it is tied to, or AG_PORT_CORE_ANY when it may run on
 *       either.  For reporting only: which core a thing ended up on is not
 *       something the kernel can work out by arithmetic, and on the day an
 *       application starves a shell it is the first question asked.
 *
 *   void ag_port_notify_give(ag_port_task_t t)
 *   void ag_port_notify_take(bool clear, ag_port_ticks_t ticks)
 *
 *   void ag_port_task_yield(void)
 *
 *   typedef void (*ag_port_tick_fn)(int core, ag_port_task_t running)
 *   bool ag_port_tick_hook(ag_port_tick_fn fn)
 *       Called on every system tick, on every core, in interrupt context, with
 *       the task that was running there.  For charging processor time to whoever
 *       spent it.  Must be short and must not block.  Registered once and never
 *       taken back.
 *   ag_port_task_t ag_port_task_idle_of(int core)
 *       The scheduler's idle task on that core, NULL past the last core: for
 *       counting the ticks nothing wanted.
 *   void ag_port_sched_lock(void)
 *   void ag_port_sched_unlock(void)
 *
 * Notes that are contract, not advice:
 *
 * - `core` pins the task to a CPU.  A single-core port ignores it; it must not
 *   refuse.  The application owns core 1 where there is one, and that is the
 *   whole reason the argument exists.
 * - `stack_caps` is a mask from argon/port/mem.h.  Where
 *   AG_PORT_TASK_STACK_CAPS is 0 the kernel does not ask twice, so a port that
 *   ignores the mask must say 0 rather than accept and disregard it.
 * - ag_port_task_delete(NULL) does not return.
 * - ag_port_task_suspend may return while the task is still executing on
 *   another core; it runs no further once ag_port_task_on_cpu says false.  A
 *   task suspended inside a blocking call is taken off what it waited for, and
 *   resumed it returns from that call as if the wait had run out.
 * - ag_port_sched_lock stops the scheduler; it is not a critical section and
 *   does not disable interrupts.  It must nest or the kernel must not nest it -
 *   today the kernel does not.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PORT_TASK_H

/* A task that is not tied to one core. */
#define AG_PORT_CORE_ANY (-1)
#define ARGON_PORT_TASK_H

#include <stdbool.h>
#include <stdint.h>

#include <argon/port/mem.h>
#include <argon/port/impl/task.h>

/*
 * Every task the machine is running - ours and the layer's below - with what
 * its stack costs: who holds the memory, since a stack is most of what a
 * task costs.  Fills up to `max`, returns how many there are.
 */
typedef struct {
    char     name[16];
    uint32_t stack_bytes;  /* the whole stack */
    uint32_t stack_unused; /* never touched yet */
    unsigned prio;
    bool     stack_slow;   /* the stack is in PSRAM, not internal SRAM */
    ag_port_task_t task;   /* the handle, to match against a tick sample */
} ag_port_task_info_t;

uint32_t ag_port_task_list(ag_port_task_info_t *out, uint32_t max);
/* The same list without reading the stacks (stack_bytes and stack_unused 0):
 * cheap enough to take while something is playing. */
uint32_t ag_port_task_names(ag_port_task_info_t *out, uint32_t max);

/*
 * Whether a task may be given a stack in PSRAM now.  Such a task cannot touch
 * flash itself (the cache goes off while flash is read or written), so the port
 * hands its flash calls to a helper whose stack is internal - and that helper
 * has to exist.  This makes it if it can and says whether it is there.  The
 * kernel asks once at start, while internal memory is plentiful, and again
 * before every PSRAM stack; a port with no such constraint answers true.
 */
bool ag_port_task_psram_stack_ready(void);

#endif /* ARGON_PORT_TASK_H */
