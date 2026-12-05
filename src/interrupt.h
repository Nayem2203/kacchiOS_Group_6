/* interrupt.h - GDT, IDT, PIC, PIT (timer) and interrupt helpers
 *
 * The scheduler needs a periodic interrupt so it can take the CPU away from a
 * process whose time quantum has expired (preemption). This module sets up:
 *   - a flat GDT (we cannot trust whatever the bootloader left behind),
 *   - an IDT with stubs for CPU exceptions (0-31) and IRQs (32-47),
 *   - the 8259 PIC (IRQs remapped to vectors 32-47),
 *   - the 8253/8254 PIT, programmed to fire IRQ0 at TIMER_HZ.
 */
#ifndef INTERRUPT_H
#define INTERRUPT_H

#include "types.h"

#define TIMER_HZ  100                       /* 1 tick = 10 ms */
#define TICKS_TO_MS(t)  ((t) * (1000 / TIMER_HZ))

/* Register layout pushed by isr.S (lowest address first). */
typedef struct {
    uint32_t edi, esi, ebp, esp_dummy, ebx, edx, ecx, eax;   /* pusha */
    uint32_t vector, error;                                   /* pushed by stub */
    uint32_t eip, cs, eflags;                                 /* pushed by CPU */
} trap_frame_t;

/* --- Interrupt flag helpers ------------------------------------------------
 * Single CPU => "disable interrupts" is a sufficient critical-section lock.
 * irq_save() returns the previous EFLAGS so sections can be nested safely.   */
static inline uint32_t irq_save(void) {
    uint32_t flags;
    __asm__ volatile ("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static inline void irq_restore(uint32_t flags) {
    __asm__ volatile ("pushl %0; popfl" : : "r"(flags) : "memory", "cc");
}

static inline void irq_enable(void)  { __asm__ volatile ("sti" : : : "memory"); }
static inline void irq_disable(void) { __asm__ volatile ("cli" : : : "memory"); }

void     interrupt_init(void);      /* GDT + IDT + PIC + PIT (leaves IF clear) */
uint32_t timer_ticks(void);         /* ticks since boot */

#endif
