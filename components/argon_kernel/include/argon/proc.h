/*
 * ArgonOS - processes.
 *
 * A process is an application plus everything the system has given it: a task
 * to run on, a stack, an arena to allocate from, a working directory, and a
 * resource list.  It exists so that ending an application - because it returned,
 * because it was killed, or because it hung - gives all of that back.
 *
 * The execution model stays DOS-like: one application in the foreground owning
 * the console, at most AG_PROC_MAX loaded at once, no address-space isolation.
 * What is added over DOS is accounting, and accounting is what makes a hung
 * application removable instead of a reason to reboot (architecture §5).
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_PROC_H
#define ARGON_PROC_H

#include <argon/console.h>
#include <argon/abi.h>
#include <argon/loader.h>
#include <argon/reslist.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Four, as the architecture says.  The code arena is shared between them, so in
 * practice the limit that bites first is how much code fits in it.
 */
#define AG_PROC_MAX 4

/* The pid the kernel's own work belongs to: the shell, the console, drivers. */
#define AG_PID_KERNEL 0

/* Scheduling class for process main tasks (below the supervisor). */
typedef enum {
    AG_PRIO_LOW = 0,
    AG_PRIO_NORMAL = 1,
    AG_PRIO_HIGH = 2,
} ag_proc_prio_t;

typedef int (*ag_proc_entry_fn)(int argc, char **argv);

ag_err_t ag_proc_init(void);

/*
 * Loads `path` and runs it to completion, returning its exit code.  This is what
 * the shell's run command does, and what an application's exec() does.
 *
 * Negative return values are the loader's errors, not the application's exit
 * code; the two are told apart by the caller, which knows whether it ever
 * started.  `exit_code` receives the application's own value when it ran.
 */
ag_err_t ag_proc_exec(const char *path, int argc, char **argv, uint32_t flags,
                      int32_t *exit_code);

/*
 * Which of a program's declared needs (the AG_AXE_NEEDS_* bits of its .AXE
 * flags word) this node cannot meet.  Zero means it could start here.
 *
 * The one place those tests live.  The loader refuses with it, a node answers
 * another node's "could you run this?" with it, and the shell decides which
 * node should get a program with it - and three copies would drift.
 */
uint32_t ag_proc_unmet_needs(uint32_t axe_flags);

/*
 * Kernel callers only, never through the ABI: "I am about to ag_proc_wait for
 * this one".  Spawn then marks the waiter before the task exists.
 *
 * Without it there is a gap between the spawn returning and the wait starting,
 * and a program that is over inside that gap - an image that will not load
 * here ends in a millisecond - is a zombie nobody waits for.  The supervisor
 * collects those every 250 ms, and then the wait finds no such pid and answers
 * -AG_ENOENT instead of the program's own code.  For a run served to another
 * node that is the difference between "built for another processor, run my
 * own build" and "did not run": the cascade reads that code.  The task that
 * waits there is below applications, so the gap is widest exactly there.
 *
 * An application has no such bit: a zombie is kept for the process that
 * spawned it for as long as that process lives, which closes the same gap
 * for every program without asking anything of it.  The kernel's waiters are
 * not processes, so they need the bit.
 */
#define AG_SPAWN_KERNEL_WAITS (1u << 31)

/*
 * Starts it and returns its pid without waiting.  Image load runs on the new
 * process task so the caller (shell) is not blocked on HostFS/XIP.
 */
ag_err_t ag_proc_spawn(const char *path, int argc, char **argv, uint32_t flags,
                       ag_pid_t *out_pid);

/*
 * Same, but everything THIS process writes goes to `sink` instead of the
 * screen - including the loader's own lines about it, because the sink is in
 * place before the new task runs.
 *
 * This is how a node runs a program for another node without going mute
 * itself.  The console's global redirect cannot do it: that one catches every
 * writer on the board, so a guest that never ends takes the board's own shell
 * with it.  What a process writes belongs to the process.
 */
ag_err_t ag_proc_spawn_sink(const char *path, int argc, char **argv,
                            uint32_t flags, ag_con_sink_fn sink, void *ctx,
                            ag_pid_t *out_pid);

/*
 * The sink of the process running on THIS task, if it has one.  Asked by the
 * console on each write, and only while some process has a sink at all.
 */
bool ag_proc_out_sink(ag_con_sink_fn *sink, void **ctx);

/*
 * Same as spawn, but entry is already in the kernel image (no .AXE load).
 * `stack_bytes` / `heap_bytes` of 0 mean the kernel defaults.
 */
ag_err_t ag_proc_spawn_builtin(const char *name, ag_proc_entry_fn entry,
                               int argc, char **argv, uint32_t flags,
                               uint32_t stack_bytes, uint32_t heap_bytes,
                               ag_pid_t *out_pid);

ag_err_t ag_proc_wait(ag_pid_t pid, int32_t *exit_code, uint32_t timeout_ms);

ag_err_t    ag_proc_set_priority(ag_pid_t pid, ag_proc_prio_t prio);
ag_err_t    ag_proc_get_priority(ag_pid_t pid, ag_proc_prio_t *out);
const char *ag_proc_prio_name(ag_proc_prio_t prio);

/*
 * Ends a process that is not going to end by itself.  Refuses with -AG_EBUSY
 * when it cannot be done safely - that is, when the process is inside the kernel
 * holding a lock the rest of the system needs - because deleting a task in that
 * state trades a hung application for a hung system.  `reason` goes in the
 * journal next to the crash record.
 */
ag_err_t ag_proc_kill(ag_pid_t pid, const char *reason);

/* Asks a process to stop by itself: what Ctrl-C does.  It may ignore this. */
ag_err_t ag_proc_signal(ag_pid_t pid);

ag_pid_t ag_proc_self(void);
ag_pid_t ag_proc_foreground(void);
ag_err_t ag_proc_set_foreground(ag_pid_t pid);
uint32_t ag_proc_count(void);

/* Iterates live processes; -AG_ENOENT past the last one. */
ag_err_t ag_proc_info(uint32_t index, ag_procinfo_t *out);

/* State of a live pid; -AG_ENOENT if it is gone. */
ag_err_t ag_proc_state_of(ag_pid_t pid, ag_proc_state_t *out);
/* The file it was started from, resolved. */
ag_err_t ag_proc_path_of(ag_pid_t pid, char *out, size_t cap);
/* ABI 0.85: this process works the edges of the glass itself. */
void ag_proc_keep_edges(bool keep);
bool ag_proc_keeps_edges(ag_pid_t pid);

/* "running", "background", "finished" - for ps and for the journal. */
const char *ag_proc_state_name(ag_proc_state_t state);

/* Collects processes that have finished and were not waited for. */
uint32_t ag_proc_reap_finished(void);

/*
 * Check every loaded application's data guard; kill any that has been written
 * past and say so.  Returns how many were caught.  Called from the supervisor
 * on its tick - see ag_proc_check_guards in proc.c for why on a timer rather
 * than only at unload.
 */
uint32_t ag_proc_check_guards(void);

/*
 * Ask for a CPU watchpoint on the data guard of the next application to start.
 * One shot: it is spent when that application starts, because the chip has one
 * such watch to give.  A hit stops the board and prints the instruction - see
 * ag_port_watch_write.
 */
void ag_proc_guard_watch(bool on);
bool ag_proc_guard_watching(void);

/* ---------------------------------------------------------------------- */
/* What the syscall table forwards here                                   */
/* ---------------------------------------------------------------------- */

/*
 * Memory comes from the calling process's arena, so that killing it reclaims
 * everything at once and no application can fragment the kernel's heap.  Called
 * outside a process - by the shell, say - these fall back to the system heap,
 * which is the right answer for the kernel's own work.
 */
void  *ag_proc_alloc(size_t bytes, uint32_t caps);
void  *ag_proc_realloc(void *ptr, size_t bytes);
void   ag_proc_free(void *ptr);
size_t ag_proc_usable_size(const void *ptr);
void   ag_proc_meminfo(ag_meminfo_t *out);

/*
 * INTERNAL MEMORY KEPT FOR WHAT MAY ARRIVE (6 Oct 2026).  A driver whose
 * device can turn up at any moment - a USB host waiting for a plug - says how
 * much internal memory that arrival costs, and applications are not given
 * that much: an application's internal-memory request that would leave less
 * than the sum is refused, and its task stacks go to PSRAM instead.  Fallout
 * took the S3's internal memory down to 2 KB and a mouse plugged in during
 * the game was noticed and never opened (the pipe allocation failed).  `who`
 * is any stable pointer naming the claim; 0 bytes withdraws it.
 */
void   ag_proc_keep_internal(const void *who, size_t bytes);
size_t ag_proc_kept_internal(void);

/* The calling process's working directory, or the shell's outside a process. */
const char *ag_proc_cwd(void);
ag_err_t    ag_proc_set_cwd(const char *absolute_path);

/* Ends the calling process.  Does not return.  What the ABI's exit() does. */
void ag_proc_exit(int code);

/*
 * True once, when a signal has arrived and has not been read yet.  An
 * application that polls this is one that can be asked to stop; one that does
 * not is one that has to be killed.
 */
bool ag_proc_interrupted(void);

/*
 * True while the calling process has been asked to stop or marked killed, and
 * the flag has not been cleared by ag_proc_interrupted().  HostFS polls this
 * during long RPCs so a kill can proceed instead of waiting on the VFS lock.
 */
bool ag_proc_stopping(void);

/* True when this process's session slot currently has input/display focus. */
bool ag_proc_focused(void);

/*
 * Pending AG_EV_FOCUS_LOST / GAINED for `pid` (one deep).  Consumed by
 * ag_proc_take_focus_event() from the inp poll path.
 */
void ag_proc_post_focus_event(ag_pid_t pid, bool gained);
bool ag_proc_take_focus_event(ag_event_t *out);

/* Says the process is alive, for the watchdog.  What the ABI's heartbeat does. */
void ag_proc_heartbeat(void);

/*
 * Arms or disarms the calling process's deadline: it promises a heartbeat every
 * `ms`.  0 disarms, and is the default - a deadline nobody asked for would be
 * wrong for every application that legitimately waits.
 */
void ag_proc_watchdog(uint32_t ms);

/*
 * The first process that has missed its deadline, or AG_PID_KERNEL when none
 * has.  `late_by_ms` receives how long ago it should have reported.  The
 * supervisor asks; ending it is the supervisor's job, not this one's.
 */
ag_pid_t ag_proc_overdue(uint32_t *late_by_ms);

/*
 * Takes the last crash record, if one is waiting, and clears it.  The record is
 * formatted where the crash happened - which may be a task that is about to stop
 * existing, or one whose stack is nearly gone - and written to disk by the
 * supervisor, which is neither.  Returns false when there is nothing waiting.
 */
bool ag_proc_take_crash_record(char *out, size_t len);

/* Whether a record is waiting, without taking it: lets the supervisor find the
 * memory to write it with only when there is something to write. */
bool ag_proc_crash_record_waiting(void);

/*
 * The threads-and-synchronisation subtable of the ABI, defined by the process
 * layer because everything in it belongs to a process.  A constant, so the
 * syscall table can point at it without a call at start-up.
 */
extern const ag_task_api_t ag_task_api_table;

#ifdef __cplusplus
}
#endif

#endif /* ARGON_PROC_H */
