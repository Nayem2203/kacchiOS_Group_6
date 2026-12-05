/* kprint.c - minimal kernel printf */
#include "kprint.h"
#include "serial.h"
#include "interrupt.h"

/* -nostdinc hides <stdarg.h>, so use the compiler builtins directly. */
typedef __builtin_va_list va_list;
#define va_start(v, l) __builtin_va_start(v, l)
#define va_arg(v, t)   __builtin_va_arg(v, t)
#define va_end(v)      __builtin_va_end(v)

#define KPRINTF_BUF 256

typedef struct {
    char *buf;
    int   pos;
    int   max;
} out_t;

static void out_char(out_t *o, char c) {
    if (o->pos < o->max - 1) o->buf[o->pos++] = c;
}

/* Emit `len` chars of s, padded to `width`. */
static void out_field(out_t *o, const char *s, int len, int width, int left, char pad) {
    int padn = (width > len) ? width - len : 0;
    if (!left) for (int i = 0; i < padn; i++) out_char(o, pad);
    for (int i = 0; i < len; i++) out_char(o, s[i]);
    if (left)  for (int i = 0; i < padn; i++) out_char(o, ' ');
}

static int fmt_uint(char *tmp, uint32_t v, uint32_t base) {
    static const char digits[] = "0123456789abcdef";
    char rev[12];
    int n = 0;
    if (v == 0) rev[n++] = '0';
    while (v) { rev[n++] = digits[v % base]; v /= base; }
    for (int i = 0; i < n; i++) tmp[i] = rev[n - 1 - i];
    return n;
}

static void vformat(out_t *o, const char *fmt, va_list ap) {
    for (; *fmt; fmt++) {
        if (*fmt != '%') { out_char(o, *fmt); continue; }
        fmt++;

        int left = 0, zero = 0, width = 0;
        for (;; fmt++) {
            if (*fmt == '-')      left = 1;
            else if (*fmt == '0') zero = 1;
            else break;
        }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == 'l') fmt++;                 /* accept %lu / %ld, same size here */

        char tmp[16];
        switch (*fmt) {
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            int len = 0;
            while (s[len]) len++;
            out_field(o, s, len, width, left, ' ');
            break;
        }
        case 'c': {
            char c = (char)va_arg(ap, int);
            out_field(o, &c, 1, width, left, ' ');
            break;
        }
        case 'd': {
            int32_t v = va_arg(ap, int32_t);
            int neg = v < 0;
            int n = fmt_uint(tmp, neg ? (uint32_t)(-v) : (uint32_t)v, 10);
            if (neg && zero && !left) {         /* "-0042": sign before the zeros */
                out_char(o, '-');
                out_field(o, tmp, n, width - 1, 0, '0');
            } else if (neg) {
                char t2[16]; t2[0] = '-';
                for (int i = 0; i < n; i++) t2[i + 1] = tmp[i];
                out_field(o, t2, n + 1, width, left, (zero && !left) ? '0' : ' ');
            } else {
                out_field(o, tmp, n, width, left, (zero && !left) ? '0' : ' ');
            }
            break;
        }
        case 'u':
            out_field(o, tmp, fmt_uint(tmp, va_arg(ap, uint32_t), 10), width, left, (zero && !left) ? '0' : ' ');
            break;
        case 'x':
            out_field(o, tmp, fmt_uint(tmp, va_arg(ap, uint32_t), 16), width, left, (zero && !left) ? '0' : ' ');
            break;
        case '%':
            out_char(o, '%');
            break;
        case '\0':
            return;
        default:                                /* unknown: print it verbatim */
            out_char(o, '%');
            out_char(o, *fmt);
            break;
        }
    }
}

void kprintf(const char *fmt, ...) {
    char buf[KPRINTF_BUF];
    out_t o = { buf, 0, KPRINTF_BUF };
    va_list ap;
    va_start(ap, fmt);
    vformat(&o, fmt, ap);
    va_end(ap);

    uint32_t flags = irq_save();
    for (int i = 0; i < o.pos; i++) serial_putc(buf[i]);
    irq_restore(flags);
}

void kpanic(const char *msg) {
    irq_disable();
    kprintf("\n*** KERNEL PANIC: %s\n*** system halted\n", msg);
    for (;;) __asm__ volatile ("hlt");
}
