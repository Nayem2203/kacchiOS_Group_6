/* demo.h - sample processes used to demonstrate the OS components */
#ifndef DEMO_H
#define DEMO_H

#include "types.h"

/* arg = number of steps (cast to void*), 0 => default */
void demo_counter(void *arg);   /* prints progress, burning CPU between steps -> shows round-robin interleaving */
void demo_alloc(void *arg);     /* uses the heap, frees some blocks, "forgets" the rest -> shows reclaim on exit */
void demo_hog(void *arg);       /* infinite CPU loop -> shows preemption; stop it with `kill` */
void demo_crash(void *arg);     /* divides by zero -> shows that a faulting process is contained */

#endif
