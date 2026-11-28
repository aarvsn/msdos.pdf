/*
 * i8086_test.c - native headless test driver for the PDF-PC emulator.
 *
 * Boots MS-DOS 2.00 from build/diskA.img, feeds a scripted sequence of
 * keystrokes, and dumps the 80x25 text screen to stdout after each step.
 * Compile:  gcc -O2 -o i8086_test i8086_test.c i8086.c
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void vm_start(void);
extern int vm_run(int max_instrs);
extern void display_key_event(int down, int scancode);
extern uint8_t *pdf_get_screen_ptr(void);
extern int pdf_get_cursor(void);
extern uint64_t pdf_total_instrs(void);

/* host imports */

int pdf_load_file(const char *name, uint8_t *dst, int maxlen) {
    char path[512];
    FILE *f;
    size_t n;
    snprintf(path, sizeof(path), "build/%s", name);
    f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
        return -1;
    }
    n = fread(dst, 1, maxlen, f);
    fclose(f);
    return (int)n;
}

int pdf_time_days(void) { return 0; }             /* 1980-01-01 */
int pdf_time_secs(void) { return 12 * 3600; }     /* noon */

void pdf_console_log(const char *msg, int len) {
    fwrite(msg, 1, len, stdout);
}

/* screen dump */
static void dump_screen(const char *tag) {
    uint8_t *scr = pdf_get_screen_ptr();
    int cur = pdf_get_cursor();
    int row, col;
    printf("=== %s (cursor row=%d col=%d) ===\n", tag, cur >> 8, cur & 0xFF);
    for (row = 0; row < 25; row++) {
        char line[81];
        for (col = 0; col < 80; col++)
            line[col] = (scr[(row*80 + col)*2] >= 32 && scr[(row*80 + col)*2] < 127)
                        ? scr[(row*80 + col)*2] : '.';
        line[80] = 0;
        printf("%s|\n", line);
    }
}

/* press a key: make + break */
static void tap(int scancode) {
    display_key_event(1, scancode);
    vm_run(200000);                       /* let the system process */
    display_key_event(0, scancode);
    vm_run(200000);
}

/* press a shifted key: hold L-SHIFT, tap, release */
static void tap_shift(int scancode) {
    display_key_event(1, 0x2A);           /* left shift down */
    vm_run(100000);
    display_key_event(1, scancode);
    vm_run(200000);
    display_key_event(0, scancode);
    vm_run(100000);
    display_key_event(0, 0x2A);           /* shift up */
    vm_run(200000);
}

/* press a ctrl combination: hold CTRL, tap, release */
static void tap_ctrl(int scancode) {
    display_key_event(1, 0x1D);           /* ctrl down */
    vm_run(100000);
    display_key_event(1, scancode);
    vm_run(200000);
    display_key_event(0, scancode);
    vm_run(100000);
    display_key_event(0, 0x1D);           /* ctrl up */
    vm_run(200000);
}

static void type(const char *s) {
    for (; *s; s++) {
        int sc = 0;
        switch (*s) {
        case ' ': sc = 0x39; break;
        case '\n': case '\r': sc = 0x1C; break;
        case '.': sc = 0x34; break;
        case ':': tap_shift(0x27); continue;   /* shifted ; */
        case ';': sc = 0x27; break;
        case '*': tap_shift(0x09); continue;   /* shifted 8 */
        case '?': tap_shift(0x35); continue;   /* shifted / */
        case '"': tap_shift(0x28); continue;  /* shifted ' */
        case '\\': sc = 0x2B; break;
        case '/': sc = 0x35; break;
        case '-': sc = 0x0C; break;
        case 'a': sc = 0x1E; break; case 'b': sc = 0x30; break;
        case 'c': sc = 0x2E; break; case 'd': sc = 0x20; break;
        case 'e': sc = 0x12; break; case 'f': sc = 0x21; break;
        case 'g': sc = 0x22; break; case 'h': sc = 0x23; break;
        case 'i': sc = 0x17; break; case 'j': sc = 0x24; break;
        case 'k': sc = 0x25; break; case 'l': sc = 0x26; break;
        case 'm': sc = 0x32; break; case 'n': sc = 0x31; break;
        case 'o': sc = 0x18; break; case 'p': sc = 0x19; break;
        case 'q': sc = 0x10; break; case 'r': sc = 0x13; break;
        case 's': sc = 0x1F; break; case 't': sc = 0x14; break;
        case 'u': sc = 0x16; break; case 'v': sc = 0x2F; break;
        case 'w': sc = 0x11; break; case 'x': sc = 0x2D; break;
        case 'y': sc = 0x15; break; case 'z': sc = 0x2C; break;
        case '0': sc = 0x0B; break; case '1': sc = 0x02; break;
        case '2': sc = 0x03; break; case '3': sc = 0x04; break;
        case '4': sc = 0x05; break; case '5': sc = 0x06; break;
        case '6': sc = 0x07; break; case '7': sc = 0x08; break;
        case '8': sc = 0x09; break; case '9': sc = 0x0A; break;
        default: sc = 0; break;
        }
        if (sc) tap(sc);
    }
}

int main(int argc, char **argv) {
    int i;
    int script = (argc > 1 && strcmp(argv[1], "-s") == 0);
    int dump = (argc > 1 && strcmp(argv[1], "-d") == 0);

    /* tracer config from env: TRACE_SEG, TRACE_LO, TRACE_HI, TRACE_MAX,
       WATCH_IP, WATCH_SEG, WATCH_OFF, WATCH_LEN */
    {
        extern int pdf_trace, pdf_trace_max, pdf_trace_seg;
        extern int pdf_trace_lo, pdf_trace_hi, pdf_trace_watch_ip;
        extern int pdf_trace_watch_seg, pdf_trace_watch_off, pdf_trace_watch_len;
        const char *e;
        if ((e = getenv("TRACE_SEG"))) { pdf_trace = 1; pdf_trace_seg = (int)strtol(e, 0, 16); }
        if ((e = getenv("TRACE_LO")))   pdf_trace_lo = (int)strtol(e, 0, 16);
        if ((e = getenv("TRACE_HI")))   pdf_trace_hi = (int)strtol(e, 0, 16);
        if ((e = getenv("TRACE_MAX")))  pdf_trace_max = atoi(e);
        if ((e = getenv("WATCH_IP")))   pdf_trace_watch_ip = (int)strtol(e, 0, 16);
        if ((e = getenv("WATCH_SEG")))  pdf_trace_watch_seg = (int)strtol(e, 0, 16);
        if ((e = getenv("WATCH_OFF")))  pdf_trace_watch_off = (int)strtol(e, 0, 16);
        if ((e = getenv("WATCH_LEN")))  pdf_trace_watch_len = atoi(e);
    }

    vm_start();

    /* boot: run plenty of instructions */
    for (i = 0; i < 40; i++)
        vm_run(1000000);
    dump_screen("after boot");

    if (dump) {
        extern int pdf_dump_mem(const char *, int, int);
        pdf_dump_mem("/tmp/memdump.bin", 0, 0x110000);
        fprintf(stderr, "memory dumped\n");
    }

    if (script) {
        type("dir\r");
        for (i = 0; i < 20; i++) vm_run(1000000);
        dump_screen("after DIR");

        type("ver\r");
        for (i = 0; i < 10; i++) vm_run(1000000);
        dump_screen("after VER");

        type("cls\r");
        for (i = 0; i < 10; i++) vm_run(1000000);
        dump_screen("after CLS");

        type("dir b:\r");
        for (i = 0; i < 20; i++) vm_run(1000000);
        dump_screen("after DIR B:");

        type("chkdsk\r");
        for (i = 0; i < 30; i++) vm_run(1000000);
        dump_screen("after CHKDSK");

        type("edlin hello.txt\r");
        for (i = 0; i < 15; i++) vm_run(1000000);
        dump_screen("after EDLIN start");
        type("i\r");                        /* insert mode */
        for (i = 0; i < 10; i++) vm_run(1000000);
        dump_screen("after EDLIN i");
        type("hello ms-dos in a pdf\r");
        for (i = 0; i < 10; i++) vm_run(1000000);
        dump_screen("after EDLIN text");
        tap_ctrl(0x2E);                     /* ctrl-c: end insert */
        for (i = 0; i < 10; i++) vm_run(1000000);
        dump_screen("after EDLIN ctrl-c");
        type("e\r");                        /* end + save */
        for (i = 0; i < 15; i++) vm_run(1000000);
        dump_screen("after EDLIN save");

        type("type hello.txt\r");
        for (i = 0; i < 15; i++) vm_run(1000000);
        dump_screen("after TYPE hello.txt");

        type("copy hello.txt b:\r");
        for (i = 0; i < 15; i++) vm_run(1000000);
        dump_screen("after COPY to B:");
    }

    fprintf(stderr, "total instructions: %llu\n",
            (unsigned long long)pdf_total_instrs());
    return 0;
}
