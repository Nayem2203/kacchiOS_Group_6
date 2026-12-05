/* interrupt.c - GDT, IDT, PIC, PIT and the central trap dispatcher */
#include "interrupt.h"
#include "io.h"
#include "kprint.h"
#include "process.h"
#include "scheduler.h"

/* ---------------------------------------------------------------- GDT --- */
struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
} __attribute__((packed));

struct dt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

static struct gdt_entry gdt[3];
static struct dt_ptr    gdt_ptr;

extern void gdt_flush(uint32_t ptr);        /* isr.S */

static void gdt_set(int i, uint8_t access, uint8_t gran) {
    gdt[i].limit_low   = 0xFFFF;            /* base 0, limit 4 GB: flat model */
    gdt[i].base_low    = 0;
    gdt[i].base_mid    = 0;
    gdt[i].access      = access;
    gdt[i].granularity = gran;
    gdt[i].base_high   = 0;
}

static void gdt_init(void) {
    gdt[0].limit_low = 0; gdt[0].base_low = 0; gdt[0].base_mid = 0;
    gdt[0].access = 0; gdt[0].granularity = 0; gdt[0].base_high = 0;
    gdt_set(1, 0x9A, 0xCF);                 /* 0x08: ring 0 code */
    gdt_set(2, 0x92, 0xCF);                 /* 0x10: ring 0 data */
    gdt_ptr.limit = sizeof(gdt) - 1;
    gdt_ptr.base  = (uint32_t)&gdt;
    gdt_flush((uint32_t)&gdt_ptr);
}

/* ---------------------------------------------------------------- IDT --- */
struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  zero;
    uint8_t  type_attr;
    uint16_t offset_high;
} __attribute__((packed));

#define IDT_ENTRIES   256
#define NUM_STUBS     48                    /* 32 exceptions + 16 IRQs */

static struct idt_entry idt[IDT_ENTRIES];
static struct dt_ptr    idt_ptr;
extern uint32_t isr_stub_table[NUM_STUBS];  /* isr.S */

static void idt_init(void) {
    for (int i = 0; i < IDT_ENTRIES; i++) {
        idt[i].offset_low = 0; idt[i].selector = 0; idt[i].zero = 0;
        idt[i].type_attr = 0;  idt[i].offset_high = 0;
    }
    for (int i = 0; i < NUM_STUBS; i++) {
        uint32_t h = isr_stub_table[i];
        idt[i].offset_low  = h & 0xFFFF;
        idt[i].selector    = 0x08;
        idt[i].zero        = 0;
        idt[i].type_attr   = 0x8E;          /* present, ring 0, 32-bit interrupt gate (IF cleared on entry) */
        idt[i].offset_high = (h >> 16) & 0xFFFF;
    }
    idt_ptr.limit = sizeof(idt) - 1;
    idt_ptr.base  = (uint32_t)&idt;
    __asm__ volatile ("lidt %0" : : "m"(idt_ptr));
}

/* ---------------------------------------------------------------- PIC --- */
#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1
#define PIC_EOI   0x20

static void io_wait(void) { outb(0x80, 0); }

static void pic_init(void) {
    outb(PIC1_CMD, 0x11); io_wait();        /* ICW1: init, expect ICW4 */
    outb(PIC2_CMD, 0x11); io_wait();
    outb(PIC1_DATA, 32);  io_wait();        /* ICW2: master vectors 32..39 */
    outb(PIC2_DATA, 40);  io_wait();        /*       slave  vectors 40..47 */
    outb(PIC1_DATA, 0x04); io_wait();       /* ICW3: slave on IRQ2 */
    outb(PIC2_DATA, 0x02); io_wait();
    outb(PIC1_DATA, 0x01); io_wait();       /* ICW4: 8086 mode */
    outb(PIC2_DATA, 0x01); io_wait();
    outb(PIC1_DATA, 0xFE);                  /* unmask IRQ0 (timer) only */
    outb(PIC2_DATA, 0xFF);
}

static void pic_eoi(uint32_t irq) {
    if (irq >= 8) outb(PIC2_CMD, PIC_EOI);
    outb(PIC1_CMD, PIC_EOI);
}

/* ---------------------------------------------------------------- PIT --- */
static volatile uint32_t ticks;

static void pit_init(uint32_t hz) {
    uint32_t divisor = 1193182 / hz;
    outb(0x43, 0x36);                       /* channel 0, lobyte/hibyte, rate generator */
    outb(0x40, divisor & 0xFF);
    outb(0x40, (divisor >> 8) & 0xFF);
}

uint32_t timer_ticks(void) { return ticks; }

void interrupt_init(void) {
    gdt_init();
    idt_init();
    pic_init();
    pit_init(TIMER_HZ);
}

/* --------------------------------------------------- exceptions (0-31) --- */
static const char *exception_names[32] = {
    "Divide error", "Debug", "NMI", "Breakpoint", "Overflow", "Bound range",
    "Invalid opcode", "Device not available", "Double fault", "Coprocessor overrun",
    "Invalid TSS", "Segment not present", "Stack fault", "General protection",
    "Page fault", "Reserved", "x87 FPU error", "Alignment check", "Machine check",
    "SIMD FP exception", "Virtualization", "Control protection", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved", "Reserved", "Hypervisor",
    "VMM communication", "Security", "Reserved"
};

static void handle_exception(trap_frame_t *f) {
    proc_t *cur = proc_current();
    kprintf("\n*** CPU EXCEPTION %u (%s)  err=0x%x  eip=0x%x  in pid %d (%s)\n",
            f->vector, exception_names[f->vector & 31], f->error, f->eip,
            cur ? cur->pid : -1, cur ? cur->name : "?");

    if (cur && cur->pid != 0) {
        /* A user process misbehaved: terminate just that process. The kernel
         * (and every other process) keeps running - this is process isolation
         * in spirit, even without paging. proc_exit() never returns.        */
        kprintf("*** terminating pid %d\n", cur->pid);
        proc_exit(PROC_EXIT_FAULT);
    }
    kpanic("unrecoverable exception in kernel / null process");
}

/* Called from isr_common in isr.S for every vector 0-47. */
void interrupt_dispatch(trap_frame_t *f) {
    if (f->vector < 32) {
        handle_exception(f);
        return;
    }
    uint32_t irq = f->vector - 32;
    pic_eoi(irq);                           /* ack FIRST: we may not return here for a long time
                                               (a context switch happens inside sched_tick) */
    if (irq == 0) {
        ticks++;
        sched_tick();                       /* accounting + possible preemption */
    }
    /* other IRQs are masked; anything else (spurious) is just acknowledged */
}
