/* memory.c - kacchiOS memory manager (heap + stack pool) */
#include "memory.h"
#include "interrupt.h"
#include "kprint.h"
#include "string.h"

extern uint8_t __kernel_end[];           /* from link.ld, page aligned */

/* =========================== HEAP ======================================== */

#define BLOCK_MAGIC   0xB10CC0DE
#define ALIGN8(x)     (((x) + 7u) & ~7u)
#define MIN_SPLIT     8u                 /* don't create leftover blocks smaller than this */

/* 24 bytes: keeps every payload 8-byte aligned. */
typedef struct heap_block {
    uint32_t           magic;
    uint32_t           size;             /* payload bytes */
    int32_t            owner;            /* pid, or -1 when free */
    uint32_t           free;
    struct heap_block *next;             /* address order */
    struct heap_block *prev;
} heap_block_t;

#define HDR  ((uint32_t)sizeof(heap_block_t))

static heap_block_t *heap_head;
static uint32_t heap_base, heap_bytes;
static uint32_t n_heap_allocs, n_heap_frees, n_heap_failed;

static heap_block_t *block_of(void *ptr) { return (heap_block_t *)((uint8_t *)ptr - HDR); }

static void heap_init(uint32_t base, uint32_t size) {
    heap_base  = base;
    heap_bytes = size;
    heap_head  = (heap_block_t *)base;
    heap_head->magic = BLOCK_MAGIC;
    heap_head->size  = size - HDR;
    heap_head->owner = -1;
    heap_head->free  = 1;
    heap_head->next  = NULL;
    heap_head->prev  = NULL;
}

void *heap_alloc(uint32_t size, int pid) {
    if (size == 0) return NULL;
    size = ALIGN8(size);

    uint32_t fl = irq_save();
    for (heap_block_t *b = heap_head; b; b = b->next) {
        if (!b->free || b->size < size) continue;       /* first fit */

        if (b->size >= size + HDR + MIN_SPLIT) {         /* split off the remainder */
            heap_block_t *rest = (heap_block_t *)((uint8_t *)b + HDR + size);
            rest->magic = BLOCK_MAGIC;
            rest->size  = b->size - size - HDR;
            rest->owner = -1;
            rest->free  = 1;
            rest->next  = b->next;
            rest->prev  = b;
            if (b->next) b->next->prev = rest;
            b->next = rest;
            b->size = size;
        }
        b->free  = 0;
        b->owner = pid;
        n_heap_allocs++;
        irq_restore(fl);
        return (uint8_t *)b + HDR;
    }
    n_heap_failed++;
    irq_restore(fl);
    return NULL;
}

/* Merge b with its free neighbours (caller holds the "lock"). */
static void coalesce(heap_block_t *b) {
    if (b->next && b->next->free) {                      /* absorb next */
        b->size += HDR + b->next->size;
        b->next  = b->next->next;
        if (b->next) b->next->prev = b;
    }
    if (b->prev && b->prev->free) {                      /* be absorbed by prev */
        b->prev->size += HDR + b->size;
        b->prev->next  = b->next;
        if (b->next) b->next->prev = b->prev;
    }
}

int heap_free(void *ptr, int pid) {
    if (!ptr) return -1;
    uint32_t addr = (uint32_t)ptr;
    /* Must lie inside the heap and be 8-byte aligned. */
    if (addr < heap_base + HDR || addr >= heap_base + heap_bytes || (addr & 7)) return -1;

    uint32_t fl = irq_save();
    heap_block_t *b = block_of(ptr);
    int rc = 0;
    if (b->magic != BLOCK_MAGIC || b->free) {            /* garbage pointer or double free */
        rc = -1;
    } else if (pid >= 0 && b->owner != pid) {
        rc = -2;
    } else {
        b->free  = 1;
        b->owner = -1;
        n_heap_frees++;
        coalesce(b);
    }
    irq_restore(fl);
    return rc;
}

uint32_t heap_free_owned(int pid, uint32_t *bytes_out) {
    uint32_t blocks = 0, bytes = 0;
    uint32_t fl = irq_save();
    for (heap_block_t *b = heap_head; b; b = b->next) {
        if (!b->free && b->owner == pid) {
            b->free  = 1;
            b->owner = -1;
            blocks++;
            bytes += b->size;
            n_heap_frees++;
        }
    }
    /* One sweep to merge all the holes we just made. */
    for (heap_block_t *b = heap_head; b; ) {
        if (b->free && b->next && b->next->free) {
            b->size += HDR + b->next->size;
            b->next  = b->next->next;
            if (b->next) b->next->prev = b;
        } else {
            b = b->next;
        }
    }
    irq_restore(fl);
    if (bytes_out) *bytes_out = bytes;
    return blocks;
}

void heap_owner_usage(int pid, uint32_t *bytes, uint32_t *blocks) {
    uint32_t by = 0, bl = 0;
    uint32_t fl = irq_save();
    for (heap_block_t *b = heap_head; b; b = b->next)
        if (!b->free && b->owner == pid) { by += b->size; bl++; }
    irq_restore(fl);
    if (bytes)  *bytes  = by;
    if (blocks) *blocks = bl;
}

/* =========================== STACK POOL ================================== */

static uint32_t stack_base;
static int16_t  page_owner[STACK_POOL_PAGES];      /* -1 = free, else owning pid */
static uint16_t run_len[STACK_POOL_PAGES];         /* >0 only on the FIRST page of an allocation */
static uint32_t pages_used, pages_peak;
static uint32_t n_stack_allocs, n_stack_frees, n_stack_failed;

void *stack_alloc(uint32_t size, int pid) {
    if (size == 0) return NULL;
    uint32_t pages = STACK_ROUND(size) / STACK_PAGE_SIZE;
    if (pages > STACK_POOL_PAGES) { n_stack_failed++; return NULL; }

    uint32_t fl = irq_save();
    uint32_t run = 0;
    for (uint32_t i = 0; i < STACK_POOL_PAGES; i++) {
        run = (page_owner[i] == -1) ? run + 1 : 0;
        if (run == pages) {                              /* first-fit run of free pages */
            uint32_t start = i + 1 - pages;
            for (uint32_t j = start; j <= i; j++) page_owner[j] = (int16_t)pid;
            run_len[start] = (uint16_t)pages;
            pages_used += pages;
            if (pages_used > pages_peak) pages_peak = pages_used;
            n_stack_allocs++;
            irq_restore(fl);
            return (void *)(stack_base + start * STACK_PAGE_SIZE);
        }
    }
    n_stack_failed++;
    irq_restore(fl);
    return NULL;
}

static void release_run(uint32_t start) {
    uint32_t pages = run_len[start];
    for (uint32_t j = start; j < start + pages; j++) page_owner[j] = -1;
    run_len[start] = 0;
    pages_used -= pages;
    n_stack_frees++;
}

int stack_free(void *base) {
    uint32_t addr = (uint32_t)base;
    if (addr < stack_base || addr >= stack_base + STACK_POOL_PAGES * STACK_PAGE_SIZE ||
        (addr % STACK_PAGE_SIZE)) return -1;
    uint32_t idx = (addr - stack_base) / STACK_PAGE_SIZE;

    uint32_t fl = irq_save();
    int rc = -1;
    if (run_len[idx] > 0) { release_run(idx); rc = 0; }  /* must be the start of an allocation */
    irq_restore(fl);
    return rc;
}

uint32_t stack_free_owned(int pid) {
    uint32_t released = 0;
    uint32_t fl = irq_save();
    for (uint32_t i = 0; i < STACK_POOL_PAGES; i++) {
        if (run_len[i] > 0 && page_owner[i] == pid) {
            released += run_len[i];
            release_run(i);
        }
    }
    irq_restore(fl);
    return released;
}

/* =========================== INIT / STATS ================================ */

void mem_init(void) {
    uint32_t base = ((uint32_t)__kernel_end + STACK_PAGE_SIZE - 1) & ~(uint32_t)(STACK_PAGE_SIZE - 1);
    heap_init(base, HEAP_SIZE);
    stack_base = base + HEAP_SIZE;                       /* HEAP_SIZE is a page multiple */
    for (uint32_t i = 0; i < STACK_POOL_PAGES; i++) { page_owner[i] = -1; run_len[i] = 0; }
    pages_used = pages_peak = 0;
}

void mem_get_stats(mem_stats_t *s) {
    memset(s, 0, sizeof(*s));
    uint32_t fl = irq_save();
    s->heap_total = heap_bytes;
    for (heap_block_t *b = heap_head; b; b = b->next) {
        if (b->free) {
            s->heap_free += b->size;
            s->heap_free_blocks++;
            if (b->size > s->heap_largest_free) s->heap_largest_free = b->size;
        } else {
            s->heap_used += b->size;
            s->heap_used_blocks++;
        }
    }
    s->heap_allocs = n_heap_allocs;
    s->heap_frees  = n_heap_frees;
    s->heap_failed = n_heap_failed;
    s->stack_pages_total = STACK_POOL_PAGES;
    s->stack_pages_used  = pages_used;
    s->stack_pages_peak  = pages_peak;
    s->stack_allocs = n_stack_allocs;
    s->stack_frees  = n_stack_frees;
    s->stack_failed = n_stack_failed;
    irq_restore(fl);
}

void mem_print_stats(void) {
    mem_stats_t s;
    mem_get_stats(&s);
    kprintf("Memory layout\n");
    kprintf("  kernel image end : 0x%08x\n", (uint32_t)__kernel_end);
    kprintf("  heap             : 0x%08x - 0x%08x  (%u KB)\n", heap_base, heap_base + heap_bytes, heap_bytes / 1024);
    kprintf("  stack pool       : 0x%08x - 0x%08x  (%u pages x %u B)\n", stack_base,
            stack_base + STACK_POOL_PAGES * STACK_PAGE_SIZE, STACK_POOL_PAGES, STACK_PAGE_SIZE);
    kprintf("Heap\n");
    kprintf("  in use  : %u bytes in %u block(s)\n", s.heap_used, s.heap_used_blocks);
    kprintf("  free    : %u bytes in %u block(s), largest %u\n", s.heap_free, s.heap_free_blocks, s.heap_largest_free);
    kprintf("  calls   : %u alloc, %u free, %u failed\n", s.heap_allocs, s.heap_frees, s.heap_failed);
    kprintf("Stacks\n");
    kprintf("  in use  : %u / %u pages (peak %u)\n", s.stack_pages_used, s.stack_pages_total, s.stack_pages_peak);
    kprintf("  calls   : %u alloc, %u free, %u failed\n", s.stack_allocs, s.stack_frees, s.stack_failed);
}

void mem_print_heap_map(void) {
    kprintf("Heap blocks (address order)\n");
    kprintf("  %-10s %-10s %-6s %s\n", "ADDR", "SIZE", "STATE", "OWNER");
    uint32_t fl = irq_save();
    int shown = 0, total = 0;
    for (heap_block_t *b = heap_head; b; b = b->next) {
        total++;
        if (shown >= 24) continue;
        shown++;
        if (b->free) kprintf("  0x%08x %-10u %-6s -\n", (uint32_t)b + HDR, b->size, "free");
        else         kprintf("  0x%08x %-10u %-6s pid %d\n", (uint32_t)b + HDR, b->size, "used", b->owner);
    }
    if (total > shown) kprintf("  ... %d more block(s)\n", total - shown);
    irq_restore(fl);
}

void mem_print_stack_map(void) {
    kprintf("Stack allocations\n");
    kprintf("  %-10s %-8s %s\n", "BASE", "PAGES", "OWNER");
    uint32_t fl = irq_save();
    int any = 0;
    for (uint32_t i = 0; i < STACK_POOL_PAGES; i++) {
        if (run_len[i] > 0) {
            kprintf("  0x%08x %-8u pid %d\n", stack_base + i * STACK_PAGE_SIZE, run_len[i], page_owner[i]);
            any = 1;
        }
    }
    if (!any) kprintf("  (none)\n");
    irq_restore(fl);
}

/* =========================== SELF TEST =================================== */
/* Runs with interrupts off so other processes cannot disturb the statistics. */

#define SCRATCH_OWNER  (-2)          /* never a real pid, so it cannot collide with live processes */

static int check(int *fails, int cond, const char *what) {
    kprintf("  [%s] %s\n", cond ? "PASS" : "FAIL", what);
    if (!cond) (*fails)++;
    return cond;
}

int mem_selftest(int pid) {
    int fails = 0;
    uint32_t fl = irq_save();
    mem_stats_t before, mid, after;
    mem_get_stats(&before);

    kprintf("Heap\n");
    uint8_t *a = heap_alloc(100, pid);
    uint8_t *b = heap_alloc(200, pid);
    uint8_t *c = heap_alloc(300, pid);
    check(&fails, a && b && c && a != b && b != c, "three allocations succeed and are distinct");
    check(&fails, !((uint32_t)a & 7) && !((uint32_t)b & 7) && !((uint32_t)c & 7), "payloads are 8-byte aligned");

    if (a && b && c) {
        memset(a, 0xAA, 100); memset(b, 0xBB, 200); memset(c, 0xCC, 300);
        check(&fails, a[99] == 0xAA && b[0] == 0xBB && b[199] == 0xBB && c[0] == 0xCC,
              "blocks do not overlap (pattern writes intact)");
    }

    mem_get_stats(&mid);
    check(&fails, mid.heap_used == before.heap_used + 104 + 200 + 304,
          "usage accounting (sizes rounded up to 8: 104+200+304)");

    heap_free(b, pid);
    uint8_t *d = heap_alloc(150, pid);
    check(&fails, d == b, "first-fit reuses the hole left by freeing the middle block");

    check(&fails, heap_free(a, pid) == 0, "free(a) succeeds");
    check(&fails, heap_free(a, pid) == -1, "double free detected and refused");
    check(&fails, heap_free(c, pid + 1) == -2, "freeing another process's block is refused");
    check(&fails, heap_free((void *)((uint32_t)c + 3), pid) == -1, "misaligned/garbage pointer refused");

    heap_free(c, pid);
    heap_free(d, pid);
    mem_get_stats(&after);
    check(&fails, after.heap_used == before.heap_used && after.heap_free_blocks == before.heap_free_blocks &&
                  after.heap_free == before.heap_free,
          "coalescing restores the original free-list (no fragmentation left)");

    uint32_t freed = 0;
    uint8_t *e = heap_alloc(64, SCRATCH_OWNER);
    uint8_t *f = heap_alloc(64, SCRATCH_OWNER);
    uint32_t nb = heap_free_owned(SCRATCH_OWNER, &freed);
    check(&fails, e && f && nb == 2 && freed == 128, "heap_free_owned() reclaims all blocks of a pid");

    kprintf("Stack pool\n");
    void *s1 = stack_alloc(8192, SCRATCH_OWNER);   /* scratch owner: never touch a live stack */
    void *s2 = stack_alloc(4096, SCRATCH_OWNER);
    check(&fails, s1 && s2 && (uint32_t)s2 == (uint32_t)s1 + 8192, "stacks are carved contiguously, page granular");
    check(&fails, stack_free(s1) == 0, "stack_free() releases a stack");
    void *s3 = stack_alloc(4096, SCRATCH_OWNER);
    check(&fails, s3 == s1, "freed stack pages are reused");
    check(&fails, stack_free((void *)((uint32_t)s2 + 1)) == -1, "invalid stack pointer refused");
    check(&fails, stack_free_owned(SCRATCH_OWNER) == 2, "stack_free_owned() reclaims remaining stacks (2 pages)");

    mem_get_stats(&after);
    check(&fails, after.stack_pages_used == before.stack_pages_used, "no stack pages leaked");

    irq_restore(fl);
    return fails;
}
