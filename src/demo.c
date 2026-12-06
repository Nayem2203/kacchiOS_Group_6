/* demo.c - sample processes used to demonstrate the OS components */
#include "demo.h"
#include "process.h"
#include "scheduler.h"
#include "interrupt.h"
#include "kprint.h"
#include "string.h"

#define DEFAULT_STEPS   5
#define BURN_TICKS      3        /* CPU time consumed between two prints */

/* Spin until THIS process has been charged `ticks` timer ticks of CPU time.
 * Wall-clock time spent waiting in the ready queue does not count, so the
 * work a process "needs" is independent of how many other processes exist. */
static void burn_cpu(uint32_t ticks) {
    int pid = proc_getpid();
    uint32_t start = proc_cpu_ticks(pid);
    while (proc_cpu_ticks(pid) - start < ticks) {
        /* busy */
    }
}

void demo_counter(void *arg) {
    uint32_t steps = (uint32_t)arg ? (uint32_t)arg : DEFAULT_STEPS;
    int pid = proc_getpid();
    for (uint32_t i = 1; i <= steps; i++) {
        kprintf("  [%s pid=%d] step %u/%u   cpu=%u ticks   uptime=%u ticks\n",
                proc_getname(pid), pid, i, steps, proc_cpu_ticks(pid), timer_ticks());
        burn_cpu(BURN_TICKS);
    }
    kprintf("  [%s pid=%d] finished\n", proc_getname(pid), pid);
}

void demo_alloc(void *arg) {
    (void)arg;
    int pid = proc_getpid();
    uint8_t *a = proc_malloc(64);
    uint8_t *b = proc_malloc(256);
    uint8_t *c = proc_malloc(1024);
    if (!a || !b || !c) {
        kprintf("  [alloc pid=%d] allocation failed!\n", pid);
        return;
    }
    memset(a, 0xA1, 64);
    memset(b, 0xB2, 256);
    memset(c, 0xC3, 1024);
    kprintf("  [alloc pid=%d] allocated 64 B @0x%x, 256 B @0x%x, 1024 B @0x%x\n", pid, (uint32_t)a, (uint32_t)b, (uint32_t)c);

    burn_cpu(2);                                    /* get preempted with live heap data */
    int intact = (a[63] == 0xA1 && b[255] == 0xB2 && c[1023] == 0xC3);
    kprintf("  [alloc pid=%d] data intact after being preempted: %s\n", pid, intact ? "yes" : "NO");

    proc_free(b);
    kprintf("  [alloc pid=%d] freed the 256 B block\n", pid);

    uint32_t bytes, blocks;
    heap_owner_usage(pid, &bytes, &blocks);
    kprintf("  [alloc pid=%d] exiting while still holding %u B in %u block(s) - kernel must reclaim them\n", pid, bytes, blocks);
}

void demo_hog(void *arg) {
    (void)arg;
    volatile uint32_t x = 0;
    for (;;) x++;                                   /* never yields: only preemption keeps the system alive */
}

void demo_crash(void *arg) {
    (void)arg;
    int pid = proc_getpid();
    kprintf("  [crash pid=%d] about to divide by zero...\n", pid);
    volatile int zero = 0;
    volatile int r = 100 / zero;                    /* CPU raises #DE */
    kprintf("  [crash pid=%d] unreachable %d\n", pid, r);
}
