/* memory.h - kacchiOS memory manager
 *
 * Physical memory above the kernel image (__kernel_end, from link.ld) is split
 * into two independent regions:
 *
 *   [ kernel image ][ HEAP  (HEAP_SIZE) ][ STACK POOL (STACK_POOL_PAGES pages) ]
 *
 * HEAP  - variable-size blocks, first-fit, split on allocate, coalesce on free.
 *         Every block records its owner pid so all of a process's memory can be
 *         reclaimed when the process terminates.
 * STACK - page-granular pool (bitmap-style owner table). Each process stack is a
 *         contiguous run of pages. Stacks are freed when the process is reaped.
 */
#ifndef MEMORY_H
#define MEMORY_H

#include "types.h"

#define HEAP_SIZE          (1024 * 1024)       /* 1 MB kernel/process heap */
#define STACK_PAGE_SIZE    4096
#define STACK_POOL_PAGES   256                 /* 1 MB of stack space */

#define PID_KERNEL         0                   /* owner id used by the kernel / null process */

typedef struct {
    /* heap */
    uint32_t heap_total;          /* bytes managed (including block headers) */
    uint32_t heap_used;           /* payload bytes in allocated blocks       */
    uint32_t heap_free;           /* payload bytes in free blocks            */
    uint32_t heap_used_blocks;
    uint32_t heap_free_blocks;
    uint32_t heap_largest_free;   /* biggest single allocation that would succeed */
    uint32_t heap_allocs;
    uint32_t heap_frees;
    uint32_t heap_failed;
    /* stack pool */
    uint32_t stack_pages_total;
    uint32_t stack_pages_used;
    uint32_t stack_pages_peak;
    uint32_t stack_allocs;
    uint32_t stack_frees;
    uint32_t stack_failed;
} mem_stats_t;

void mem_init(void);

/* ---- Heap ---- */
void    *heap_alloc(uint32_t size, int pid);        /* NULL on failure */
/* Free a block. If pid >= 0 the block must be owned by pid (else refused).
 * Returns 0 on success, -1 invalid pointer / double free, -2 wrong owner. */
int      heap_free(void *ptr, int pid);
uint32_t heap_free_owned(int pid, uint32_t *bytes_out);   /* free every block of pid; returns #blocks */
void     heap_owner_usage(int pid, uint32_t *bytes, uint32_t *blocks);

/* ---- Stack pool ---- */
#define  STACK_ROUND(sz)  (((sz) + STACK_PAGE_SIZE - 1) & ~(uint32_t)(STACK_PAGE_SIZE - 1))
void    *stack_alloc(uint32_t size, int pid);       /* returns LOWEST address; top = base + STACK_ROUND(size) */
int      stack_free(void *base);                    /* 0 ok, -1 invalid */
uint32_t stack_free_owned(int pid);                 /* returns #pages released */

/* ---- Introspection ---- */
void mem_get_stats(mem_stats_t *out);
void mem_print_stats(void);
void mem_print_heap_map(void);
void mem_print_stack_map(void);
int  mem_selftest(int pid);                         /* returns number of failed checks */

#endif
