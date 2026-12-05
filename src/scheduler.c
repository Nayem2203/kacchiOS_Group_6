/* scheduler.c - preemptive Round-Robin scheduler */
#include "scheduler.h"
#include "interrupt.h"
#include "kprint.h"
#include "string.h"

static proc_t *ready_head, *ready_tail;
static int     ready_count;

static volatile uint32_t quantum = SCHED_DEFAULT_QUANTUM;
static uint32_t quantum_left;            /* ticks remaining for the running process */
static int      trace;
static int      want_idle;               /* set by sched_idle_yield(): switch to null even if the queue is empty */
static sched_stats_t stats;

typedef enum { WHY_PREEMPT, WHY_YIELD, WHY_EXIT } switch_reason_t;

void sched_init(void) {
    ready_head = ready_tail = NULL;
    ready_count = 0;
    quantum = SCHED_DEFAULT_QUANTUM;
    quantum_left = quantum;
    memset(&stats, 0, sizeof(stats));
}

/* ======================= ready queue (FIFO) ============================= */

void sched_enqueue(proc_t *p) {
    uint32_t fl = irq_save();
    p->next = NULL;
    if (ready_tail) ready_tail->next = p; else ready_head = p;
    ready_tail = p;
    ready_count++;
    irq_restore(fl);
}

proc_t *sched_dequeue(void) {
    uint32_t fl = irq_save();
    proc_t *p = ready_head;
    if (p) {
        ready_head = p->next;
        if (!ready_head) ready_tail = NULL;
        p->next = NULL;
        ready_count--;
    }
    irq_restore(fl);
    return p;
}

void sched_remove(proc_t *p) {
    uint32_t fl = irq_save();
    proc_t *prev = NULL;
    for (proc_t *q = ready_head; q; prev = q, q = q->next) {
        if (q != p) continue;
        if (prev) prev->next = q->next; else ready_head = q->next;
        if (ready_tail == q) ready_tail = prev;
        q->next = NULL;
        ready_count--;
        break;
    }
    irq_restore(fl);
}

int sched_ready_count(void) { return ready_count; }

/* ======================= the dispatcher ================================= */

/* Pick the next process and switch to it. Caller MUST have interrupts disabled.
 * Returns when (and if) the calling process is scheduled again. */
static void do_resched(switch_reason_t why) {
    proc_t *old  = proc_current();
    proc_t *next = sched_dequeue();

    int idle_requested = want_idle;
    want_idle = 0;

    if (!next) {
        if (old->state == PROC_CURRENT && !idle_requested) {   /* nobody else wants the CPU: keep going */
            quantum_left = quantum;
            return;
        }
        next = proc_null();                 /* old is dead (or has nothing to do) and the queue is empty */
    }

    if (old->state == PROC_CURRENT) {       /* preempted or yielding: back of the line */
        proc_set_state(old, PROC_READY);
        if (old != proc_null()) sched_enqueue(old);
    }

    proc_set_state(next, PROC_CURRENT);
    proc_set_current(next);
    next->dispatches++;
    quantum_left = quantum;                 /* fresh time slice */

    stats.context_switches++;
    if (why == WHY_PREEMPT)    stats.preemptions++;
    else if (why == WHY_YIELD) stats.yields++;
    else                       stats.exits++;

    if (trace)
        kprintf("[sched] t=%u  switch (%s): pid %d (%s) -> pid %d (%s)\n", timer_ticks(),
                why == WHY_PREEMPT ? "preempt" : why == WHY_YIELD ? "yield" : "exit",
                old->pid, old->name, next->pid, next->name);

    ctx_switch(&old->esp, next->esp);
}

/* Timer interrupt: bookkeeping + quantum enforcement. Runs with IF = 0. */
void sched_tick(void) {
    stats.ticks++;
    proc_reap_terminated();                 /* free stacks of processes that died earlier */

    proc_t *cur = proc_current();
    cur->cpu_ticks++;

    if (cur == proc_null()) {               /* idle: leave as soon as there is work */
        stats.idle_ticks++;
        if (ready_count > 0) do_resched(WHY_PREEMPT);
        return;
    }
    if (quantum_left > 0) quantum_left--;
    if (quantum_left == 0) do_resched(WHY_PREEMPT);   /* quantum expired */
}

void sched_yield(void) {
    uint32_t fl = irq_save();
    do_resched(WHY_YIELD);
    irq_restore(fl);
}

/* "I have nothing to do right now": like yield, but if nobody else is READY the
 * caller still steps aside so the NULL process runs. The caller stays READY and
 * is dispatched again at the next timer tick. This keeps CPU accounting honest
 * (waiting for input is idle time, not CPU time of the waiting process). */
void sched_idle_yield(void) {
    uint32_t fl = irq_save();
    if (proc_current() != proc_null() && ready_count == 0) want_idle = 1;
    do_resched(WHY_YIELD);
    irq_restore(fl);
}

void sched_switch_away(void) {
    irq_disable();
    do_resched(WHY_EXIT);
    for (;;) __asm__ volatile ("hlt");      /* a terminated process is never resumed */
}

/* ======================= configuration & diagnostics ==================== */

int sched_set_quantum(uint32_t ticks) {
    if (ticks < SCHED_MIN_QUANTUM || ticks > SCHED_MAX_QUANTUM) return -1;
    quantum = ticks;
    return 0;
}

uint32_t sched_get_quantum(void) { return quantum; }

void sched_set_trace(int on)  { trace = on; }
int  sched_trace_enabled(void) { return trace; }

void sched_get_stats(sched_stats_t *out) {
    uint32_t fl = irq_save();
    *out = stats;
    out->quantum = quantum;
    irq_restore(fl);
}

void sched_print_status(void) {
    sched_stats_t s;
    sched_get_stats(&s);
    kprintf("Policy        : preemptive Round-Robin, FIFO ready queue\n");
    kprintf("Time quantum  : %u ticks (%u ms)   [timer %u Hz]\n", s.quantum, TICKS_TO_MS(s.quantum), TIMER_HZ);
    kprintf("Uptime        : %u ticks (%u ms)\n", s.ticks, TICKS_TO_MS(s.ticks));
    kprintf("CPU idle      : %u ticks (%u%%)\n", s.idle_ticks, s.ticks ? (s.idle_ticks * 100) / s.ticks : 0);
    kprintf("Ctx switches  : %u  (preempted %u, yielded %u, exits %u)\n",
            s.context_switches, s.preemptions, s.yields, s.exits);

    kprintf("Running       : pid %d (%s)\n", proc_current()->pid, proc_current()->name);
    kprintf("Ready queue   : ");
    uint32_t fl = irq_save();
    if (!ready_head) kprintf("(empty)");
    for (proc_t *p = ready_head; p; p = p->next)
        kprintf("%d(%s)%s", p->pid, p->name, p->next ? " -> " : "");
    irq_restore(fl);
    kprintf("\n");
}
