/*
 * ArgonOS - execution budgets.
 *
 * Strict priorities are a contract, not a ranking.  A task above the
 * applications is not saying "I matter more"; it is saying "give me the core
 * and I will give it straight back".  Nothing in a strict-priority scheduler
 * checks that, and on 5 September 2026 a display driver broke it by accident:
 * its sender ran at 6, applications run at 5, and it stayed runnable for most
 * of every frame it sent.  Fallout fell from 40 frames a second to 1.5, and
 * six other explanations were measured and buried before the priority was
 * looked at.  See [[argonos-wire-starves-apps]] in the project notes.
 *
 * So the contract is enforced here.  A task that wants to run above the
 * applications declares how long it will hold the core; it does not declare,
 * it gets AG_BUDGET_DEFAULT_MS.  The kernel charges it a millisecond at a time
 * from the system tick, and when it spends more than its budget inside one
 * window it is dropped below the applications until the window turns over.
 *
 * Only module tasks are watched - the drivers, which is where code from
 * outside this tree runs.  The kernel's own tasks are audited by reading them.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ARGON_BUDGET_H
#define ARGON_BUDGET_H

#include <stdbool.h>
#include <stdint.h>

/*
 * The ABI before the port, and it is not a matter of taste: abi.h spells its
 * memory capabilities as an enum - AG_MEM_FAST and the rest - and the port
 * spells the same names as macros over the IDF's own bits.  Include the port
 * first and the macro is substituted into the enum, which fails to compile in
 * a way that names neither file.  See [[argonos-mem-caps-bug]].
 */
#include <argon/abi.h>

#include <argon/port/task.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a task gets if it never says otherwise, and how long a window is. */
#define AG_BUDGET_DEFAULT_MS 20u
#define AG_BUDGET_WINDOW_MS  100u

/*
 * The band a task is dropped into when it overruns: above applications that
 * asked to be low (2), below the ordinary ones (5).  A driver being punished
 * should still outrun something that volunteered to be last.
 */
#define AG_BUDGET_DEMOTED_PRIO 3u

/* Hook the system tick.  Called once, from the kernel's own start-up. */
void ag_budget_init(void);

/*
 * Watch a task, or stop watching it.  `base_prio` is the priority it is
 * restored to; `budget_ms` of 0 means AG_BUDGET_DEFAULT_MS.  A task at or
 * below the ordinary application priority is not watched at all - it cannot
 * starve what it does not outrank - and watching one is harmless and ignored.
 */
bool ag_budget_watch(ag_port_task_t task, const char *name, unsigned base_prio,
                     uint32_t budget_ms);
void ag_budget_forget(ag_port_task_t task);
bool ag_budget_watched(ag_port_task_t task);

/*
 * FAIRNESS AMONG APPLICATIONS (2 Oct 2026).  An application's task at the
 * ordinary priority is watched too, and the window it just had decides the
 * next: more than AG_BUDGET_FAIR_MS of the core and it runs a step lower;
 * under AG_BUDGET_LIGHT_MS and it runs a step higher - until it uses more
 * than that within the window, when it comes straight back down.  So a
 * program that never sleeps gives way to one that wakes now and then, and
 * the one that wakes cannot keep the step by spinning.  A tone beside a
 * picture that spun, both ordinary, got 2% of the core and its sound came
 * 127 times too late in 10 s; one step down for the spinner alone left 3,
 * the step up as well left none beyond the tone's own start and end.
 * Light is the drivers' budget: above applications costs at most that much
 * of every window, whoever it is (10 ms was a guess, and a tone through the
 * mixer takes 9-11 - it kept losing the step, Maxim heard the gaps).
 * Nothing here knows what a program does - only how much of the core it took.
 */
#define AG_BUDGET_FAIR_MS   50u
#define AG_BUDGET_LIGHT_MS  AG_BUDGET_DEFAULT_MS
#define AG_BUDGET_FAIR_PRIO 5u
#define AG_BUDGET_FAIR_LOW  4u
#define AG_BUDGET_FAIR_HIGH 6u

/*
 * AND IT IS FAIRNESS AMONG PROGRAMS, NOT AMONG THREADS (11 Nov 2026).
 *
 * `owner` is the process the task belongs to.  Without it this counted
 * tasks: a program whose second thread woke for one millisecond had "more
 * than one fair task ran" and was judged a hog against itself, and the
 * thread that woke for a millisecond was "light" and was put a step ABOVE
 * the thread doing the work.
 *
 * The pedal is where that was heard.  STOMP wants 65 ms of every 100 on the
 * application core and its reporter wants one, so every window in which the
 * reporter happened to tick, the amplifier dropped to AG_BUDGET_FAIR_LOW and
 * the reporter rose to AG_BUDGET_FAIR_HIGH - and the reporter then preempted
 * the thread that owes the codec a block every 2902 us, right in the middle
 * of one.  Measured on the board: `ps` says `STOMP used 64 ms of 50 (held
 * down)` in exactly the windows where `stompreport used 1 ms`, and the late
 * blocks in the click log are the ones whose longest stage got cut in half.
 * Maxim heard it as crackle while a knob moved; it had nothing to do with
 * knobs, and the knob only made the reporter busier.
 *
 * A process cannot be unfair to itself.  So the window is judged on what the
 * PROCESS used, and only when some OTHER process's fair task also ran.
 */
bool ag_budget_fair(ag_port_task_t task, const char *name, uint32_t owner);

/*
 * Apply what the tick decided: demote whoever overran, restore whoever has a
 * fresh window.  Priorities cannot be changed from an interrupt, so the tick
 * only marks and the supervisor calls this.  Returns true if anything changed,
 * which is only of interest to a caller that wants to log it.
 */
/*
 * Is anything being watched at all?  The supervisor looks round more often
 * while a driver is under a budget and goes back to its lazy quarter-second
 * when none is: the tick can only mark an overrun, so how fast the punishment
 * lands is how fast somebody in task context notices.
 */
bool ag_budget_watching(void);

bool ag_budget_service(void);

/* For `ps`-like reporting: how much of its budget each watched task used in
 * the window that just closed, and where it stands now: -1 held down, 0 as
 * asked, +1 raised for being light (an application's, AG_BUDGET_FAIR_*).
 * Returns false when `index` is past the end. */
bool ag_budget_report(uint32_t index, const char **name, uint32_t *used_ms,
                      uint32_t *budget_ms, int *standing);

/*
 * `cpu`: count, on every tick of every core, the task that was running.
 * ag_cpu_sample(true) clears and starts, (false) stops; then the counts are
 * read per core, a slot at a time, and the handles matched to names by the
 * caller.  A tick is a millisecond, so a few seconds give a percentage good
 * to a few tenths.
 */
void     ag_cpu_sample(bool on);
/* How much of the last 20 ms the processor had spare, 0-100, both cores
 * together; 100 where it is not counted. */
uint32_t ag_cpu_idle_percent(void);
bool     ag_cpu_sampled(int core, uint32_t index, ag_port_task_t *task,
                        uint32_t *ticks);
uint32_t ag_cpu_sampled_total(int core, uint32_t *lost);

#ifdef __cplusplus
}
#endif

#endif /* ARGON_BUDGET_H */
