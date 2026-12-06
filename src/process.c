/* process.c - kacchiOS process manager */
#include "process.h"
#include "scheduler.h"
#include "interrupt.h"
#include "kprint.h"
#include "string.h"

static proc_t  proc_table[MAX_PROCS];
static proc_t *current;
static proc_t *null_proc;
static int     next_pid = 1;            /* pid 0 is the null process */

/* ======================================================================== */
/*  State machine                                                           */
/* ======================================================================== */

const char *proc_state_name(proc_state_t s) {
    switch (s) {
    case PROC_UNUSED:     return "UNUSED";
    case PROC_CURRENT:    return "CURRENT";
    case PROC_READY:      return "READY";
    case PROC_TERMINATED: return "TERMINATED";
    }
    return "?";
}

static int transition_allowed(proc_state_t from, proc_state_t to) {
    switch (from) {
    case PROC_UNUSED:     return to == PROC_READY || to == PROC_CURRENT;   /* create / adopt */
    case PROC_READY:      return to == PROC_CURRENT || to == PROC_TERMINATED;
    case PROC_CURRENT:    return to == PROC_READY   || to == PROC_TERMINATED;
    case PROC_TERMINATED: return 0;                                          /* final: slot is recycled, not revived */
    }
    return 0;
}

int proc_set_state(proc_t *p, proc_state_t new_state) {
    if (!p || !transition_allowed(p->state, new_state)) {
        kprintf("[proc] ILLEGAL transition for pid %d: %s -> %s\n", p ? p->pid : -1,
                p ? proc_state_name(p->state) : "?", proc_state_name(new_state));
        return -1;
    }
    if (sched_trace_enabled())
        kprintf("[proc] pid %d (%s): %s -> %s\n", p->pid, p->name,
                proc_state_name(p->state), proc_state_name(new_state));
    p->state = new_state;
    return 0;
}

/* ======================================================================== */
/*  Init / lookup                                                           */
/* ======================================================================== */

void proc_init(void) {
    memset(proc_table, 0, sizeof(proc_table));
    proc_t *p = &proc_table[0];
    p->pid  = 0;
    p->ppid = 0;
    strncpy(p->name, "null", PROC_NAME_LEN - 1);
    p->is_system = 1;
    p->stack_size = 16384;               /* the boot stack from boot.S (not owned by the pool) */
    proc_set_state(p, PROC_CURRENT);     /* the code running right now becomes pid 0 */
    current = null_proc = p;
}

proc_t *proc_current(void)  { return current; }
proc_t *proc_null(void)     { return null_proc; }
void    proc_set_current(proc_t *p) { current = p; }

proc_t *proc_lookup(int pid) {
    for (int i = 0; i < MAX_PROCS; i++)
        if (proc_table[i].state != PROC_UNUSED && proc_table[i].pid == pid)
            return &proc_table[i];
    return NULL;
}

/* ======================================================================== */
/*  Creation                                                                */
/* ======================================================================== */

/* Entered the first time a process is scheduled (via the fake frame below). */
static void proc_trampoline(void) {
    proc_t *p = current;
    p->entry(p->arg);
    proc_exit(0);                        /* returning from entry == exit(0) */
}

/* Prefer a never-used slot; otherwise recycle a terminated one whose stack is already freed. */
static proc_t *find_free_slot(void) {
    for (int i = 0; i < MAX_PROCS; i++)
        if (proc_table[i].state == PROC_UNUSED) return &proc_table[i];
    for (int i = 1; i < MAX_PROCS; i++)
        if (proc_table[i].state == PROC_TERMINATED && proc_table[i].stack_base == NULL)
            return &proc_table[i];
    return NULL;
}

int proc_create(proc_entry_t entry, void *arg, const char *name, uint32_t stack_size) {
    if (!entry) return PROC_ERR_INVALID;
    if (stack_size == 0) stack_size = PROC_DEFAULT_STACK;
    stack_size = STACK_ROUND(stack_size);

    uint32_t fl = irq_save();
    proc_reap_terminated();              /* make dead processes' slots/stacks available */

    proc_t *p = find_free_slot();
    if (!p) { irq_restore(fl); return PROC_ERR_TABLE_FULL; }

    int pid = next_pid;
    void *stack = stack_alloc(stack_size, pid);
    if (!stack) { irq_restore(fl); return PROC_ERR_NO_MEMORY; }
    next_pid++;

    memset(p, 0, sizeof(*p));            /* state == PROC_UNUSED again */
    p->pid  = pid;
    p->ppid = current ? current->pid : 0;
    strncpy(p->name, (name && *name) ? name : "proc", PROC_NAME_LEN - 1);
    p->entry = entry;
    p->arg   = arg;
    p->stack_base = stack;
    p->stack_size = stack_size;
    p->created_tick = timer_ticks();

    /* Build the initial stack so that ctx_switch() "returns" into proc_trampoline.
     * Layout (high -> low), matching the pops in context.S:
     *     [ 0 ]            fake return address for proc_trampoline
     *     [ trampoline ]   <- popped by `ret`
     *     [ eflags=0x202 ] <- popfl  (IF = 1: the process runs with interrupts on)
     *     [ ebp ][ ebx ][ esi ][ edi ]  all 0
     */
    uint32_t *sp = (uint32_t *)((uint32_t)stack + stack_size);
    *--sp = 0;
    *--sp = (uint32_t)proc_trampoline;
    *--sp = 0x202;
    *--sp = 0;   /* ebp */
    *--sp = 0;   /* ebx */
    *--sp = 0;   /* esi */
    *--sp = 0;   /* edi */
    p->esp = (uint32_t)sp;

    proc_set_state(p, PROC_READY);       /* UNUSED -> READY */
    sched_enqueue(p);

    irq_restore(fl);
    return pid;
}

void proc_mark_system(int pid) {
    proc_t *p = proc_lookup(pid);
    if (p) p->is_system = 1;
}

/* ======================================================================== */
/*  Termination                                                             */
/* ======================================================================== */

/* Common teardown for exit() and kill(). Caller has interrupts disabled. */
static void terminate(proc_t *p, int code) {
    if (p->state == PROC_READY) sched_remove(p);
    proc_set_state(p, PROC_TERMINATED);
    p->exit_code = code;
    p->ended_tick = timer_ticks();

    /* Reclaim the heap now. Whatever the process forgot to free is returned here. */
    p->reclaimed_blocks = heap_free_owned(p->pid, &p->reclaimed_bytes);

    /* The stack can be freed at once unless we are standing on it. In that case
     * proc_reap_terminated() frees it after we have switched away.            */
    if (p != current && p->stack_base) {
        stack_free(p->stack_base);
        p->stack_base = NULL;
    }
    if (sched_trace_enabled())
        kprintf("[proc] pid %d (%s) terminated, exit=%d, reclaimed %u heap block(s) / %u bytes\n",
                p->pid, p->name, code, p->reclaimed_blocks, p->reclaimed_bytes);
}

void proc_reap_terminated(void) {
    uint32_t fl = irq_save();
    for (int i = 1; i < MAX_PROCS; i++) {
        proc_t *p = &proc_table[i];
        if (p->state == PROC_TERMINATED && p->stack_base && p != current) {
            stack_free(p->stack_base);
            p->stack_base = NULL;
        }
    }
    irq_restore(fl);
}

void proc_exit(int code) {
    irq_disable();
    if (current == null_proc) kpanic("the null process may not exit");
    terminate(current, code);
    sched_switch_away();                 /* hands the CPU to someone else; never comes back */
    for (;;) __asm__ volatile ("hlt");
}

int proc_kill(int pid) {
    uint32_t fl = irq_save();
    proc_t *p = proc_lookup(pid);
    if (!p || p->state == PROC_TERMINATED) { irq_restore(fl); return PROC_ERR_INVALID; }
    if (p == null_proc || p->is_system)    { irq_restore(fl); return PROC_ERR_PROTECTED; }

    if (p == current) proc_exit(PROC_EXIT_KILLED);       /* suicide: does not return */
    terminate(p, PROC_EXIT_KILLED);
    irq_restore(fl);
    return 0;
}

/* ======================================================================== */
/*  Utility functions                                                       */
/* ======================================================================== */

int proc_getpid(void)  { return current->pid; }
int proc_getppid(void) { return current->ppid; }

const char *proc_getname(int pid) {
    proc_t *p = proc_lookup(pid);
    return p ? p->name : "?";
}

int proc_getstate(int pid) {
    proc_t *p = proc_lookup(pid);
    return p ? (int)p->state : -1;
}

uint32_t proc_cpu_ticks(int pid) {
    proc_t *p = proc_lookup(pid);
    return p ? p->cpu_ticks : 0;
}

int proc_count(proc_state_t state) {
    int n = 0;
    for (int i = 0; i < MAX_PROCS; i++)
        if (proc_table[i].state == state) n++;
    return n;
}

int proc_get_info(int pid, proc_info_t *out) {
    uint32_t fl = irq_save();
    proc_t *p = proc_lookup(pid);
    if (!p) { irq_restore(fl); return -1; }
    out->pid = p->pid;
    out->ppid = p->ppid;
    strncpy(out->name, p->name, PROC_NAME_LEN);
    out->state = p->state;
    out->exit_code = p->exit_code;
    out->is_system = p->is_system;
    out->created_tick = p->created_tick;
    out->ended_tick = p->ended_tick;
    out->cpu_ticks = p->cpu_ticks;
    out->dispatches = p->dispatches;
    out->stack_base = (uint32_t)p->stack_base;
    out->stack_size = p->stack_size;
    out->reclaimed_bytes = p->reclaimed_bytes;
    out->reclaimed_blocks = p->reclaimed_blocks;
    heap_owner_usage(p->pid, &out->heap_bytes, &out->heap_blocks);
    irq_restore(fl);
    return 0;
}

/* ======================================================================== */
/*  Per-process memory (the "system calls" a process uses)                  */
/* ======================================================================== */

void *proc_malloc(uint32_t size) { return heap_alloc(size, current->pid); }
int   proc_free(void *ptr)       { return heap_free(ptr, current->pid); }

/* ======================================================================== */
/*  Display                                                                 */
/* ======================================================================== */

void proc_print_table(void) {
    kprintf("%-4s %-4s %-12s %-11s %6s %6s %-8s %s\n",
            "PID", "PPID", "NAME", "STATE", "CPU", "RUNS", "STACK", "HEAP(B/blk)");
    for (int i = 0; i < MAX_PROCS; i++) {
        proc_info_t in;
        if (proc_table[i].state == PROC_UNUSED) continue;
        if (proc_get_info(proc_table[i].pid, &in) != 0) continue;
        const char *stk = in.pid == 0 ? "boot" : (in.stack_base ? "pool" : "freed");
        kprintf("%-4d %-4d %-12s %-11s %6u %6u %-8s %u/%u\n", in.pid, in.ppid, in.name,
                proc_state_name(in.state), in.cpu_ticks, in.dispatches, stk,
                in.heap_bytes, in.heap_blocks);
    }
    kprintf("(CPU = timer ticks, 1 tick = %u ms)\n", TICKS_TO_MS(1));
}

void proc_print_info(int pid) {
    proc_info_t in;
    if (proc_get_info(pid, &in) != 0) { kprintf("no such process: %d\n", pid); return; }
    kprintf("pid %d  \"%s\"%s\n", in.pid, in.name, in.is_system ? "  [system, protected]" : "");
    kprintf("  parent     : %d (%s)\n", in.ppid, proc_getname(in.ppid));
    kprintf("  state      : %s\n", proc_state_name(in.state));
    kprintf("  created    : tick %u\n", in.created_tick);
    kprintf("  cpu time   : %u ticks (%u ms), dispatched %u time(s)\n", in.cpu_ticks, TICKS_TO_MS(in.cpu_ticks), in.dispatches);
    if (in.stack_base) kprintf("  stack      : 0x%08x, %u bytes\n", in.stack_base, in.stack_size);
    else               kprintf("  stack      : %s\n", in.pid == 0 ? "boot stack" : "released");
    kprintf("  heap now   : %u bytes in %u block(s)\n", in.heap_bytes, in.heap_blocks);
    if (in.state == PROC_TERMINATED)
        kprintf("  exit code  : %d  (ended at tick %u; reclaimed %u block(s) / %u bytes)\n",
                in.exit_code, in.ended_tick, in.reclaimed_blocks, in.reclaimed_bytes);
}
