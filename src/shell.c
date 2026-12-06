/* shell.c - tiny interactive shell */
#include "shell.h"
#include "demo.h"
#include "interrupt.h"
#include "kprint.h"
#include "memory.h"
#include "process.h"
#include "scheduler.h"
#include "serial.h"
#include "string.h"

#define LINE_MAX   128
#define MAX_ARGS   4

static int parse_uint(const char *s, uint32_t *out) {
    if (!s || !*s) return -1;
    uint32_t v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (uint32_t)(*s - '0');
    }
    *out = v;
    return 0;
}

static void cmd_help(void) {
    kprintf("Commands:\n");
    kprintf("  help                 this list\n");
    kprintf("  ps                   process table\n");
    kprintf("  info <pid>           details of one process\n");
    kprintf("  spawn <kind> [n]     create a process; kind = counter | alloc | hog | crash\n");
    kprintf("  demo [steps]         start 3 counter processes (watch round-robin)\n");
    kprintf("  kill <pid>           terminate a process\n");
    kprintf("  sched                scheduler status and statistics\n");
    kprintf("  quantum [ticks]      show / set the time quantum (1 tick = %u ms)\n", TICKS_TO_MS(1));
    kprintf("  trace on|off         log state transitions and context switches\n");
    kprintf("  mem                  memory manager statistics\n");
    kprintf("  memmap               heap blocks and stack allocations\n");
    kprintf("  memtest              run the memory manager self-test\n");
    kprintf("  uptime               time since boot\n");
    kprintf("  clear                clear the screen\n");
}

static void report_create(int pid, const char *name) {
    if (pid >= 0)                       kprintf("created pid %d (%s)\n", pid, name);
    else if (pid == PROC_ERR_TABLE_FULL) kprintf("cannot create '%s': process table full (%d slots)\n", name, MAX_PROCS);
    else if (pid == PROC_ERR_NO_MEMORY)  kprintf("cannot create '%s': out of stack memory\n", name);
    else                                 kprintf("cannot create '%s'\n", name);
}

static void cmd_spawn(int argc, char **argv) {
    if (argc < 2) { kprintf("usage: spawn <counter|alloc|hog|crash> [n]\n"); return; }
    uint32_t n = 0;
    if (argc >= 3 && parse_uint(argv[2], &n) != 0) { kprintf("bad number: %s\n", argv[2]); return; }

    proc_entry_t entry;
    if      (!strcmp(argv[1], "counter")) entry = demo_counter;
    else if (!strcmp(argv[1], "alloc"))   entry = demo_alloc;
    else if (!strcmp(argv[1], "hog"))     entry = demo_hog;
    else if (!strcmp(argv[1], "crash"))   entry = demo_crash;
    else { kprintf("unknown kind '%s'\n", argv[1]); return; }

    report_create(proc_create(entry, (void *)n, argv[1], 0), argv[1]);
}

static void cmd_demo(int argc, char **argv) {
    uint32_t steps = 6;
    if (argc >= 2 && parse_uint(argv[1], &steps) != 0) { kprintf("bad number: %s\n", argv[1]); return; }
    static const char *names[3] = { "worker-A", "worker-B", "worker-C" };
    kprintf("starting 3 workers, %u steps each, quantum = %u ticks\n", steps, sched_get_quantum());
    for (int i = 0; i < 3; i++) {
        int pid = proc_create(demo_counter, (void *)steps, names[i], 0);
        if (pid < 0) { report_create(pid, names[i]); return; }
    }
}

static void cmd_kill(int argc, char **argv) {
    uint32_t pid;
    if (argc < 2 || parse_uint(argv[1], &pid) != 0) { kprintf("usage: kill <pid>\n"); return; }
    int rc = proc_kill((int)pid);
    if (rc == 0)                        kprintf("pid %u killed\n", pid);
    else if (rc == PROC_ERR_PROTECTED)  kprintf("pid %u is a protected system process\n", pid);
    else                                kprintf("no running process with pid %u\n", pid);
}

static void cmd_info(int argc, char **argv) {
    uint32_t pid;
    if (argc < 2 || parse_uint(argv[1], &pid) != 0) { kprintf("usage: info <pid>\n"); return; }
    proc_print_info((int)pid);
}

static void cmd_quantum(int argc, char **argv) {
    if (argc < 2) {
        kprintf("time quantum = %u ticks (%u ms)\n", sched_get_quantum(), TICKS_TO_MS(sched_get_quantum()));
        return;
    }
    uint32_t q;
    if (parse_uint(argv[1], &q) != 0 || sched_set_quantum(q) != 0) {
        kprintf("quantum must be %d..%d ticks\n", SCHED_MIN_QUANTUM, SCHED_MAX_QUANTUM);
        return;
    }
    kprintf("time quantum set to %u ticks (%u ms); takes effect from the next dispatch\n", q, TICKS_TO_MS(q));
}

static void cmd_trace(int argc, char **argv) {
    if (argc < 2) { kprintf("trace is %s\n", sched_trace_enabled() ? "on" : "off"); return; }
    if      (!strcmp(argv[1], "on"))  sched_set_trace(1);
    else if (!strcmp(argv[1], "off")) sched_set_trace(0);
    else { kprintf("usage: trace on|off\n"); return; }
    kprintf("trace %s\n", sched_trace_enabled() ? "on" : "off");
}

static void cmd_memtest(void) {
    kprintf("Memory manager self-test\n");
    int fails = mem_selftest(proc_getpid());
    if (fails == 0) kprintf("=> all checks passed\n");
    else            kprintf("=> %d check(s) FAILED\n", fails);
}

static void execute(char *line) {
    char *argv[MAX_ARGS];
    int argc = 0;
    char *p = line;
    while (*p && argc < MAX_ARGS) {                 /* split on spaces, in place */
        while (*p == ' ') *p++ = '\0';
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ') p++;
    }
    if (argc == 0) return;

    const char *c = argv[0];
    if      (!strcmp(c, "help"))    cmd_help();
    else if (!strcmp(c, "ps"))      proc_print_table();
    else if (!strcmp(c, "info"))    cmd_info(argc, argv);
    else if (!strcmp(c, "spawn"))   cmd_spawn(argc, argv);
    else if (!strcmp(c, "demo"))    cmd_demo(argc, argv);
    else if (!strcmp(c, "kill"))    cmd_kill(argc, argv);
    else if (!strcmp(c, "sched"))   sched_print_status();
    else if (!strcmp(c, "quantum")) cmd_quantum(argc, argv);
    else if (!strcmp(c, "trace"))   cmd_trace(argc, argv);
    else if (!strcmp(c, "mem"))     mem_print_stats();
    else if (!strcmp(c, "memmap")) { mem_print_heap_map(); mem_print_stack_map(); }
    else if (!strcmp(c, "memtest")) cmd_memtest();
    else if (!strcmp(c, "uptime"))  kprintf("up %u ticks (%u ms)\n", timer_ticks(), TICKS_TO_MS(timer_ticks()));
    else if (!strcmp(c, "clear"))   kprintf("\033[2J\033[H");
    else kprintf("unknown command '%s' - try 'help'\n", c);
}

void shell_main(void *arg) {
    (void)arg;
    char line[LINE_MAX];
    int pos = 0;

    kprintf("kacchiOS shell (pid %d) - type 'help'\n", proc_getpid());
    kprintf("kacchiOS> ");

    for (;;) {
        /* Never block inside serial_getc(): poll, and give the CPU away while
         * there is no input. If other processes are READY they run; otherwise
         * the null process idles until the next tick, when we poll again. */
        if (!serial_available()) {
            sched_idle_yield();
            continue;
        }

        char c = serial_getc();
        if (c == '\r' || c == '\n') {
            line[pos] = '\0';
            serial_puts("\n");
            execute(line);
            pos = 0;
            kprintf("kacchiOS> ");
        } else if ((c == '\b' || c == 0x7F) && pos > 0) {
            pos--;
            serial_puts("\b \b");
        } else if (c >= 32 && c < 127 && pos < LINE_MAX - 1) {
            line[pos++] = c;
            serial_putc(c);
        }
    }
}
