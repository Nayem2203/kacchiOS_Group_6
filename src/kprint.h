/* kprint.h - minimal kernel printf over the serial console */
#ifndef KPRINT_H
#define KPRINT_H

#include "types.h"

/* Supported: %s %c %d %u %x %% with optional '-' / '0' flags and a width.
 * Each call is emitted atomically (interrupts off while the line is sent), so
 * output from different processes never interleaves in the middle of a line. */
void kprintf(const char *fmt, ...);

/* Print a message and stop the machine. */
void kpanic(const char *msg) __attribute__((noreturn));

#endif
