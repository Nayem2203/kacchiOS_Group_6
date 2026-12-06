/* process.h - kacchiOS process manager
 *
 * Process states (the task specification):
 *
 *            create                dispatch
 *   (slot) ---------> READY  --------------> CURRENT
 *                       ^                        |
 *                       |   preempt / yield      |
 *                       +------------------------+
 *                       |                        | exit / fault
 *            kill       v                        v
 *                   TERMINATED <-----------------+
 *
 * PROC_UNUSED is NOT a process state: it only marks a free slot in the table.
 */
#ifndef PROCESS_H
#define PROCESS_H

#include "types.h"
#include "memory.h"

#define MAX_PROCS            16
#define PROC_NAME_LEN        16
#define PROC_DEFAULT_STACK   8192

/* Exit codes used by the kernel itself. */
#define PROC_EXIT_KILLED     (-9)
#define PROC_EXIT_FAULT      (-11)

/* Error codes returned by proc_create / proc_kill. */
#define PROC_ERR_INVALID     (-1)   /* bad argument / no such process        */
#define PROC_ERR_TABLE_FULL  (-2)
#define PROC_ERR_NO_MEMORY   (-3)
#define PROC_ERR_PROTECTED   (-4)   /* null process / system process         */

typedef enum {
    PROC_UNUSED = 0,     /* free table slot (not a real state) */
    PROC_CURRENT,        /* the one process using the CPU      */
    PROC_READY,          /* runnable, waiting in the ready queue */
    PROC_TERMINATED      /* finished or killed; resources reclaimed */
} proc_state_t;

typedef void (*proc_entry_t)(void *arg);

/* Process Control Block */
typedef struct proc {
    int           pid;
    int           ppid;                 /* creator */
    char          name[PROC_NAME_LEN];
    volatile proc_state_t state;

    uint32_t      esp;                  /* saved kernel stack pointer (see context.S) */
    void         *stack_base;           /* lowest address; NULL once the stack is freed */
    uint32_t      stack_size;

    proc_entry_t  entry;
    void         *arg;

    int           exit_code;
    int           is_system;            /* protected from kill (e.g. the shell) */

    uint32_t      created_tick;
    uint32_t      ended_tick;
    volatile uint32_t cpu_ticks;        /* timer ticks spent as CURRENT */
    uint32_t      dispatches;           /* times it was given the CPU */
    uint32_t      reclaimed_bytes;      /* heap bytes reclaimed at termination */
    uint32_t      reclaimed_blocks;

    struct proc  *next;                 /* ready-queue link (owned by scheduler.c) */
} proc_t;

/* Copy of the interesting PCB fields, for callers that should not touch the PCB. */
typedef struct {
    int           pid, ppid;
    char          name[PROC_NAME_LEN];
    proc_state_t  state;
    int           exit_code;
    int           is_system;
    uint32_t      created_tick, ended_tick, cpu_ticks, dispatches;
    uint32_t      stack_base, stack_size;
    uint32_t      heap_bytes, heap_blocks;      /* currently held */
    uint32_t      reclaimed_bytes, reclaimed_blocks;
} proc_info_t;

/* ---- lifecycle ---- */
void proc_init(void);                                   /* adopts the boot context as the null process (pid 0) */
int  proc_create(proc_entry_t entry, void *arg, const char *name, uint32_t stack_size);
void proc_exit(int code) __attribute__((noreturn));     /* terminate the calling process */
int  proc_kill(int pid);                                /* terminate another process */
void proc_mark_system(int pid);

/* ---- state transition (validated) ---- */
int  proc_set_state(proc_t *p, proc_state_t new_state); /* 0 ok, -1 illegal transition */

/* ---- utility / query functions ---- */
proc_t      *proc_current(void);
proc_t      *proc_null(void);
proc_t      *proc_lookup(int pid);                      /* NULL if no such pid */
int          proc_getpid(void);                         /* pid of caller */
int          proc_getppid(void);                        /* parent of caller */
const char  *proc_getname(int pid);                     /* "?" if unknown */
int          proc_getstate(int pid);                    /* proc_state_t, or -1 */
uint32_t     proc_cpu_ticks(int pid);
int          proc_count(proc_state_t state);            /* PROC_UNUSED => free slots */
int          proc_get_info(int pid, proc_info_t *out);  /* 0 ok, -1 no such pid */
const char  *proc_state_name(proc_state_t s);

/* ---- per-process memory (owner = calling process) ---- */
void        *proc_malloc(uint32_t size);
int          proc_free(void *ptr);

/* ---- display ---- */
void proc_print_table(void);
void proc_print_info(int pid);

/* ---- used by the scheduler / internals ---- */
void proc_set_current(proc_t *p);
void proc_reap_terminated(void);        /* free stacks of dead processes (never the running one) */

#endif
