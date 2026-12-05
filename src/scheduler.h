/* scheduler.h - kacchiOS scheduler
 *
 * POLICY: preemptive Round-Robin.
 *   - Runnable processes wait in a single FIFO ready queue.
 *   - The process at the head runs for one time quantum (default
 *     SCHED_DEFAULT_QUANTUM timer ticks). When the quantum expires the timer
 *     interrupt moves it to the TAIL of the queue and dispatches the next one.
 *   - A process may also give up the CPU early with sched_yield().
 *   - The null process (pid 0) is never queued: it only runs when the ready
 *     queue is empty and is preempted as soon as something becomes READY.
 *   - The quantum is configurable at run time (sched_set_quantum).
 */
#ifndef SCHEDULER_H
#define SCHEDULER_H

#include "types.h"
#include "process.h"

#define SCHED_DEFAULT_QUANTUM  5      /* ticks => 50 ms at 100 Hz */
#define SCHED_MIN_QUANTUM      1
#define SCHED_MAX_QUANTUM      100    /* 1 second */

typedef struct {
    uint32_t ticks;               /* timer ticks seen by the scheduler */
    uint32_t idle_ticks;          /* ticks spent in the null process */
    uint32_t context_switches;
    uint32_t preemptions;         /* switches caused by quantum expiry (or null->ready) */
    uint32_t yields;              /* voluntary switches */
    uint32_t exits;               /* switches away from a terminated process */
    uint32_t quantum;             /* current quantum in ticks */
} sched_stats_t;

void     sched_init(void);

/* Ready queue (FIFO) */
void     sched_enqueue(proc_t *p);
proc_t  *sched_dequeue(void);
void     sched_remove(proc_t *p);
int      sched_ready_count(void);

/* Dispatching */
void     sched_tick(void);            /* called by the timer ISR on every tick */
void     sched_yield(void);           /* voluntarily give up the CPU */
void     sched_idle_yield(void);      /* give up the CPU even if only the null process can use it */
void     sched_switch_away(void) __attribute__((noreturn));   /* leave a terminated process for good */

/* Configuration */
int      sched_set_quantum(uint32_t ticks);   /* 0 ok, -1 out of range; applies from the next dispatch */
uint32_t sched_get_quantum(void);

/* Diagnostics */
void     sched_set_trace(int on);     /* print every state change / context switch */
int      sched_trace_enabled(void);
void     sched_get_stats(sched_stats_t *out);
void     sched_print_status(void);

/* context.S: save callee-saved regs + EFLAGS on the old stack, store the old
 * stack pointer in *old_esp, switch to new_esp and restore from there. */
void     ctx_switch(uint32_t *old_esp, uint32_t new_esp);

#endif
