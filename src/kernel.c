/* kernel.c - kacchiOS entry point
 *
 * Boot sequence:
 *   1. serial console
 *   2. memory manager (heap + stack pool)
 *   3. process manager (the boot context becomes the NULL PROCESS, pid 0)
 *   4. scheduler
 *   5. GDT / IDT / PIC / PIT  (gives us the timer interrupt)
 *   6. create the shell process, enable interrupts
 *   7. the null process idles forever; the scheduler runs everything else
 */
#include "types.h"
#include "serial.h"
#include "interrupt.h"
#include "kprint.h"
#include "memory.h"
#include "process.h"
#include "scheduler.h"
#include "shell.h"

void kmain(void) {
    serial_init();

    kprintf("\n");
    kprintf("========================================\n");
    kprintf("    kacchiOS - Minimal Baremetal OS\n");
    kprintf("========================================\n");

    mem_init();
    kprintf("[boot] memory manager ready (heap %u KB, %u stack pages)\n", HEAP_SIZE / 1024, STACK_POOL_PAGES);

    proc_init();
    sched_init();
    kprintf("[boot] process manager + scheduler ready (round-robin, quantum %u ticks)\n", sched_get_quantum());

    interrupt_init();
    kprintf("[boot] timer running at %u Hz\n", TIMER_HZ);

    int shell_pid = proc_create(shell_main, NULL, "shell", 0);
    if (shell_pid < 0) kpanic("cannot create the shell process");
    proc_mark_system(shell_pid);

    kprintf("[boot] running null process (pid 0)\n\n");

    /* The null process: idle until an interrupt. Because it is never in the
     * ready queue, it only gets the CPU when nothing else is runnable, and the
     * timer tick hands the CPU over as soon as something is. */
    irq_enable();
    for (;;) {
        __asm__ volatile ("hlt");
    }
}
