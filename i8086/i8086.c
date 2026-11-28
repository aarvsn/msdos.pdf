/*
 * i8086.c - 8086 CPU + IBM PC-compatible ROM BIOS for the MS-DOS 2.00
 *           PDF-PC port ("msdospdf", a fork of linuxpdf).
 *
 * This file implements:
 *   - a complete 8086 real-mode interpreter
 *   - a subset of the IBM PC ROM BIOS: INT 10h (80x25 CGA text),
 *     INT 13h (two 360K diskettes), INT 16h (keyboard with the standard
 *     BIOS data area buffer), INT 08h/09h (timer + keyboard IRQs),
 *     INT 1Ah (time of day / RTC), INT 11h/12h/14h/15h/17h/19h stubs
 *   - the "PDF machine" integration hooks used by the PDF JavaScript:
 *     vm_start/vm_run/display_key_event/machine_reset and helpers for
 *     the screen renderer.
 *
 * It compiles natively (gcc, with the i8086_test.c driver for headless
 * boot testing) and with Emscripten 1.39.20 targeting asm.js, following
 * the same approach linuxpdf uses for TinyEMU.
 *
 * ROM services are entered through the 0xF1 opcode trap placed in the
 * fake ROM at 0xF000:0.  Interrupt vectors point there; user code that
 * hooks an interrupt and chains to the previous vector executes the
 * trap with its own state, which gives correct chaining semantics for
 * free.
 */

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#else
#define EMSCRIPTEN_KEEPALIVE
#endif

/* ------------------------------------------------------------------ */
/* Imports provided by the host (native test driver or the PDF JS)     */
/* ------------------------------------------------------------------ */

extern int  pdf_load_file(const char *name, uint8_t *dst, int maxlen);
extern int  pdf_time_days(void);          /* days since 1980-01-01 */
extern int  pdf_time_secs(void);          /* seconds of day */
extern void pdf_console_log(const char *msg, int len);

/* ------------------------------------------------------------------ */
/* Machine state                                                       */
/* ------------------------------------------------------------------ */

#define MEMSIZE 0x110000                 /* 1MB + 64K wrap */
#define INSTRS_PER_TICK 30000            /* ~546 kIPS => 18.2 Hz */

static uint8_t  mem[MEMSIZE];
static uint16_t R[8];                    /* AX CX DX BX SP BP SI DI */
enum { AX, CX, DX, BX, SP, BP, SI, DI };
static uint16_t S[4];                    /* ES CS SS DS */
enum { ES, CS, SS, DS };

static uint16_t IP;
static int fCF, fPF, fAF, fZF, fSF, fTF, fIF, fDF, fOF;
static int halted = 0;
static uint64_t total_instrs = 0;
static int ss_block = 0;                 /* MOV/POP SS inhibits IRQs 1 instr */
static int bios_no_iret = 0;             /* service handled its own return */

/* keyboard scancode queue */
#define KQ_SIZE 64
static uint8_t  kq[KQ_SIZE];             /* pending make/break scancodes */
static int      kq_head = 0, kq_tail = 0;

static void kbd_push_scancode(uint8_t sc) {
    int nt = (kq_tail + 1) % KQ_SIZE;
    if (nt == kq_head) return;
    kq[kq_tail] = sc;
    kq_tail = nt;
}

/* timer */
static uint32_t instrs_to_tick = INSTRS_PER_TICK;

/* disks */
#define DISK_SIZE 368640                 /* 360K */
static uint8_t diskA[DISK_SIZE], diskB[DISK_SIZE];

/* screen */
static int screen_dirty = 1;

/* ports */
uint8_t port_in(uint8_t p);
void port_out(uint8_t p, uint8_t v);

/* forward */
static void bios_service(int n);
void i8086_poll_events(void);

/* ------------------------------------------------------------------ */
/* Flags helpers                                                       */
/* ------------------------------------------------------------------ */

static const uint8_t parity_tab[256] = {
    4,0,0,4,0,4,4,0,0,4,4,0,4,0,0,4, 0,4,4,0,4,0,0,4,4,0,0,4,0,4,4,0,
    0,4,4,0,4,0,0,4,4,0,0,4,0,4,4,0, 4,0,0,4,0,4,4,0,0,4,4,0,4,0,0,4,
    0,4,4,0,4,0,0,4,4,0,0,4,0,4,4,0, 4,0,0,4,0,4,4,0,0,4,4,0,4,0,0,4,
    4,0,0,4,0,4,4,0,0,4,4,0,4,0,0,4, 0,4,4,0,4,0,0,4,4,0,0,4,0,4,4,0,
    0,4,4,0,4,0,0,4,4,0,0,4,0,4,4,0, 4,0,0,4,0,4,4,0,0,4,4,0,4,0,0,4,
    4,0,0,4,0,4,4,0,0,4,4,0,4,0,0,4, 0,4,4,0,4,0,0,4,4,0,0,4,0,4,4,0,
    4,0,0,4,0,4,4,0,0,4,4,0,4,0,0,4, 0,4,4,0,4,0,0,4,4,0,0,4,0,4,4,0,
    0,4,4,0,4,0,0,4,4,0,0,4,0,4,4,0, 4,0,0,4,0,4,4,0,0,4,4,0,4,0,0,4,
};

static uint16_t get_flags(void) {
    uint16_t f = 0x0002 | 0xF000;         /* bit1 set; bits 12-15 read as 1 */
    if (fCF) f |= 0x0001;
    if (fPF) f |= 0x0004;
    if (fAF) f |= 0x0010;
    if (fZF) f |= 0x0040;
    if (fSF) f |= 0x0080;
    if (fTF) f |= 0x0100;
    if (fIF) f |= 0x0200;
    if (fDF) f |= 0x0400;
    if (fOF) f |= 0x0800;
    return f;
}

static void set_flags(uint16_t f) {
    fCF = (f >> 0) & 1; fPF = (f >> 2) & 1; fAF = (f >> 4) & 1;
    fZF = (f >> 6) & 1; fSF = (f >> 7) & 1; fTF = (f >> 8) & 1;
    fIF = (f >> 9) & 1; fDF = (f >> 10) & 1; fOF = (f >> 11) & 1;
}

/* ------------------------------------------------------------------ */
/* Memory access                                                       */
/* ------------------------------------------------------------------ */

static inline uint32_t lin(uint16_t seg, uint16_t off) {
    return ((uint32_t)seg << 4) + off;
}
static inline uint8_t rd8(uint16_t seg, uint16_t off) {
    return mem[lin(seg, off)];
}
static inline void wr8(uint16_t seg, uint16_t off, uint8_t v) {
    mem[lin(seg, off)] = v;
}
static inline uint16_t rd16(uint16_t seg, uint16_t off) {
    return rd8(seg, off) | (rd8(seg, off + 1) << 8);
}
static inline void wr16(uint16_t seg, uint16_t off, uint16_t v) {
    wr8(seg, off, v & 0xFF);
    wr8(seg, off + 1, v >> 8);
}

static inline uint8_t fetch8(void) {
    uint8_t v = rd8(S[CS], IP);
    IP++;
    return v;
}
static inline uint16_t fetch16(void) {
    uint16_t v = fetch8();
    v |= fetch8() << 8;
    return v;
}

static inline void push16(uint16_t v) {
    R[SP] -= 2;
    wr16(S[SS], R[SP], v);
}
static inline uint16_t pop16(void) {
    uint16_t v = rd16(S[SS], R[SP]);
    R[SP] += 2;
    return v;
}


static int divdbg_init = 0, divdbg_on = 0;
static void do_int(int n);

/* ring buffer of last 64 CS:IP values, always maintained (cheap) */
uint32_t ip_ring[64];
int ip_ring_pos = 0;

static void div_fault_log(int w, int idiv, unsigned num, unsigned den) {
    if (!divdbg_init) { divdbg_init = 1; divdbg_on = getenv("DIVDBG") != NULL; }
    if (divdbg_on) {
        int i;
        fprintf(stderr, "DIVFAULT at %04X:%04X w=%d idiv=%d num=%u(0x%X) den=%u(0x%X) AX=%04X DX=%04X\n",
                S[CS], IP, w, idiv, num, num, den, den, R[AX], R[DX]);
        fprintf(stderr, "  last 64 CS:IP:\n   ");
        for (i = 1; i <= 64; i++) {
            uint32_t v = ip_ring[(ip_ring_pos - i) & 63];
            fprintf(stderr, " %04X:%04X", v >> 16, v & 0xFFFF);
            if (i % 8 == 0) fprintf(stderr, "\n   ");
        }
        fprintf(stderr, "\n");
    }
    do_int(0);
}

/* ------------------------------------------------------------------ */
/* ALU with flags                                                      */
/* ------------------------------------------------------------------ */

static inline void set_szp8(uint8_t r) {
    fZF = (r == 0); fSF = (r & 0x80); fPF = parity_tab[r] != 0;
}
static inline void set_szp16(uint16_t r) {
    fZF = (r == 0); fSF = (r & 0x8000); fPF = parity_tab[r & 0xFF] != 0;
}

static inline uint8_t add8(uint8_t a, uint8_t b, int cin) {
    unsigned r = (unsigned)a + b + cin;
    fCF = r > 0xFF;
    fOF = (~(a ^ b) & (a ^ r) & 0x80) != 0;
    fAF = ((a ^ b ^ r) & 0x10) != 0;
    set_szp8((uint8_t)r);
    return (uint8_t)r;
}
static inline uint16_t add16(uint16_t a, uint16_t b, int cin) {
    uint32_t r = (uint32_t)a + b + cin;
    fCF = r > 0xFFFF;
    fOF = (~(a ^ b) & (a ^ r) & 0x8000) != 0;
    fAF = ((a ^ b ^ r) & 0x10) != 0;
    set_szp16((uint16_t)r);
    return (uint16_t)r;
}
static inline uint8_t sub8(uint8_t a, uint8_t b, int cin) {
    unsigned r = (unsigned)a - b - cin;
    fCF = (r >> 8) & 1;
    fOF = ((a ^ b) & (a ^ r) & 0x80) != 0;
    fAF = ((a ^ b ^ r) & 0x10) != 0;
    set_szp8((uint8_t)r);
    return (uint8_t)r;
}
static inline uint16_t sub16(uint16_t a, uint16_t b, int cin) {
    uint32_t r = (uint32_t)a - b - cin;
    fCF = (r >> 16) & 1;
    fOF = ((a ^ b) & (a ^ r) & 0x8000) != 0;
    fAF = ((a ^ b ^ r) & 0x10) != 0;
    set_szp16((uint16_t)r);
    return (uint16_t)r;
}
static inline uint8_t and8(uint8_t a, uint8_t b)  { set_szp8(a & b); fCF=fOF=fAF=0; return a & b; }
static inline uint16_t and16(uint16_t a, uint16_t b) { set_szp16(a & b); fCF=fOF=fAF=0; return a & b; }
static inline uint8_t or8(uint8_t a, uint8_t b)   { set_szp8(a | b); fCF=fOF=fAF=0; return a | b; }
static inline uint16_t or16(uint16_t a, uint16_t b) { set_szp16(a | b); fCF=fOF=fAF=0; return a | b; }
static inline uint8_t xor8(uint8_t a, uint8_t b)  { set_szp8(a ^ b); fCF=fOF=fAF=0; return a ^ b; }
static inline uint16_t xor16(uint16_t a, uint16_t b) { set_szp16(a ^ b); fCF=fOF=fAF=0; return a ^ b; }

/* ------------------------------------------------------------------ */
/* modrm                                                               */
/* ------------------------------------------------------------------ */

static int mrm_mod, mrm_reg, mrm_rm;
static uint16_t mrm_seg, mrm_off;
static int mrm_isreg;
static uint8_t seg_ovr;                   /* 0 = default, else sreg index+1 */

static void modrm(void) {
    uint8_t m = fetch8();
    mrm_mod = m >> 6; mrm_reg = (m >> 3) & 7; mrm_rm = m & 7;
    if (mrm_mod == 3) { mrm_isreg = 1; return; }
    mrm_isreg = 0;
    uint16_t disp = 0;
    if (mrm_mod == 1) disp = (uint16_t)(int8_t)fetch8();   /* disp8 is SIGN-extended */
    else if (mrm_mod == 2) disp = fetch16();
    uint16_t base;
    switch (mrm_rm) {
    case 0: base = R[BX] + R[SI]; break;
    case 1: base = R[BX] + R[DI]; break;
    case 2: base = R[BP] + R[SI]; break;
    case 3: base = R[BP] + R[DI]; break;
    case 4: base = R[SI]; break;
    case 5: base = R[DI]; break;
    case 6: base = (mrm_mod == 0) ? 0 : R[BP]; break;
    default: base = R[BX]; break;
    }
    if (mrm_mod == 0 && mrm_rm == 6) disp = fetch16();
    {
        int seg_idx = seg_ovr ? (seg_ovr - 1)
                     : ((mrm_rm == 2 || mrm_rm == 3 || (mrm_rm == 6 && mrm_mod != 0)) ? SS : DS);
        mrm_seg = S[seg_idx];             /* store the segment VALUE */
    }
    mrm_off = base + disp;
}

static inline uint8_t rm_r8(int idx) {
    /* reg order: AL CL DL BL AH CH DH BH */
    if (idx < 4) return (uint8_t)(R[idx] & 0xFF);
    return (uint8_t)(R[idx - 4] >> 8);
}
static inline void rm_w8(int idx, uint8_t v) {
    if (idx < 4) R[idx] = (R[idx] & 0xFF00) | v;
    else R[idx - 4] = (R[idx - 4] & 0x00FF) | ((uint16_t)v << 8);
}
static inline uint8_t read_rm8(void) {
    return mrm_isreg ? rm_r8(mrm_rm) : rd8(mrm_seg, mrm_off);
}
static inline void write_rm8(uint8_t v) {
    if (mrm_isreg) rm_w8(mrm_rm, v); else wr8(mrm_seg, mrm_off, v);
}
static inline uint16_t read_rm16(void) {
    return mrm_isreg ? R[mrm_rm] : rd16(mrm_seg, mrm_off);
}
static inline void write_rm16(uint16_t v) {
    if (mrm_isreg) R[mrm_rm] = v; else wr16(mrm_seg, mrm_off, v);
}

/* ------------------------------------------------------------------ */
/* Video helpers (BIOS data area + CGA text buffer)                    */
/* ------------------------------------------------------------------ */

#define CRT_BASE   0xB8000
#define CURSOR_POS 0x50
#define VID_MODE   0x49
#define VID_COLS   0x4A
#define CURSOR_START 0x60
#define ACTIVE_PAGE 0x62

static int cur_row(void) { return rd8(0x40, CURSOR_POS + rd8(0x40, ACTIVE_PAGE)*2 + 1); }
static int cur_col(void) { return rd8(0x40, CURSOR_POS + rd8(0x40, ACTIVE_PAGE)*2); }

static void set_cursor(int row, int col) {
    int pg = rd8(0x40, ACTIVE_PAGE);
    if (row < 0) row = 0; if (row > 24) row = 24;
    if (col < 0) col = 0; if (col > 79) col = 79;
    wr8(0x40, CURSOR_POS + pg*2, (uint8_t)col);
    wr8(0x40, CURSOR_POS + pg*2 + 1, (uint8_t)row);
    screen_dirty = 1;
}

static uint16_t *cell(int row, int col) {
    return (uint16_t *)(void *)&mem[CRT_BASE + (row*80 + col)*2];
}

static void scroll_up(int top, int left, int bottom, int right, uint8_t attr) {
    int r, c;
    for (r = top; r < bottom; r++)
        for (c = left; c <= right; c++)
            *cell(r, c) = *cell(r + 1, c);
    for (c = left; c <= right; c++)
        *cell(bottom, c) = (uint16_t)((attr << 8) | ' ');
    screen_dirty = 1;
}

static void scroll_down(int top, int left, int bottom, int right, uint8_t attr) {
    int r, c;
    for (r = bottom; r > top; r--)
        for (c = left; c <= right; c++)
            *cell(r, c) = *cell(r - 1, c);
    for (c = left; c <= right; c++)
        *cell(top, c) = (uint16_t)((attr << 8) | ' ');
    screen_dirty = 1;
}

static void teletype(uint8_t ch) {
    int row = cur_row(), col = cur_col();
    switch (ch) {
    case 0x0D: col = 0; break;
    case 0x0A: row++; break;
    case 0x08: if (col > 0) col--; break;
    case 0x07: break;
    default:
        *cell(row, col) = (uint16_t)((*cell(row, col) & 0xFF00) | ch);
        col++;
        if (col > 79) { col = 0; row++; }
        break;
    }
    if (row > 24) { scroll_up(0, 0, 24, 79, 7); row = 24; }
    set_cursor(row, col);
}

/* ------------------------------------------------------------------ */
/* Keyboard translation (US layout, set 1 make codes)                  */
/* ------------------------------------------------------------------ */

static const uint8_t keymap_norm[128] = {
    0,   27,  '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=',
    '\b', '\t','q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']',
    '\r', 0,   'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0,   '\\','z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,
    '*', 0,   ' ', 0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,            /* 0x40-0x4F */
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,             /* 0x50-0x5F */
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
};
static const uint8_t keymap_shift[128] = {
    0,   27,  '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+',
    '\b', '\t','Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}',
    '\r', 0,   'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
    0,   '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,
    '*', 0,   ' ', 0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0
};

#define SF_RSHIFT 0x01
#define SF_LSHIFT 0x02
#define SF_CTRL   0x04
#define SF_ALT    0x08

/* ------------------------------------------------------------------ */
/* Interrupt dispatch                                                  */
/* ------------------------------------------------------------------ */

static int bios_vec_is_irq = 0;   /* current service is an IRQ vector */

/* Return from a ROM service.  Two flavours, matching real PC BIOS
 * behaviour:
 *  - hardware IRQ vectors (08h/09h): a true IRET - all flags restored
 *    from the pushed copy (the interrupted program's IF/TF/CF...).
 *  - call-style services (INT 10h/13h/16h/1Ah/...): like the BIOS's
 *    "RETF 2" + STI idiom - CF and ZF keep their live values so the
 *    service can return status, while IF (forced back on, as real
 *    BIOS handlers STI on entry), TF and DF are restored from the
 *    pushed copy. */
static int vec_is_rom(int n) {
    return rd16(0, n*4 + 2) == 0xF000;
}

/* Chain to a user hook (INT 1Ch / INT 1Bh style) from inside a ROM
 * service: transfer to the user vector with the *current* interrupt
 * frame still on the stack, so the handler's IRET returns directly to
 * the originally interrupted code.  Sets bios_no_iret so the calling
 * service does not pop the frame itself. */
static void chain_user_hook(int n) {
    if (vec_is_rom(n)) return;           /* no user handler */
    S[CS] = rd16(0, n*4 + 2);
    IP = rd16(0, n*4);
    bios_no_iret = 1;
}

static void iret_sim(void) {
    uint16_t pushed;
    IP = pop16();
    S[CS] = pop16();
    pushed = pop16();
    if (bios_vec_is_irq) {
        set_flags(pushed);
    } else {
        int liveCF = fCF, liveZF = fZF;
        set_flags(pushed);
        fCF = liveCF;
        fZF = liveZF;
        fIF = 1;
    }
}

/* Deliver interrupt n: always push flags/CS/IP, then transfer to the
 * vector.  ROM vectors land on the 0xF1 service trap; user vectors
 * execute real handlers.  The uniform push means ROM services can be
 * chained to (user handlers JMP to the old vector) and can rewind
 * (INT 16h empty-wait) with correct stack behavior. */
static void do_int(int n) {
    uint16_t off = rd16(0, n*4), seg = rd16(0, n*4 + 2);
#ifdef TRACE21
    if (n == 0x21) {
        static FILE *tlog = NULL;
        if (!tlog) tlog = fopen(getenv("TRACE21") ? getenv("TRACE21") : "/tmp/int21.log", "w");
        if (tlog) {
            fprintf(tlog, "INT21 from %04X:%04X AX=%04X BX=%04X CX=%04X DX=%04X "
                    "SI=%04X DI=%04X BP=%04X DS=%04X ES=%04X SP=%04X",
                    S[CS], IP, R[AX], R[BX], R[CX], R[DX], R[SI], R[DI], R[BP],
                    S[DS], S[ES], R[SP]);
            /* dump ASCIIZ at DS:DX for the string functions */
            if (R[AX]>>8 == 0x4B || R[AX]>>8 == 0x3D || R[AX]>>8 == 0x3C ||
                R[AX]>>8 == 0x41 || R[AX]>>8 == 0x43 || R[AX]>>8 == 0x4E ||
                R[AX]>>8 == 0x5B || R[AX]>>8 == 0x39 || R[AX]>>8 == 0x3A) {
                int o = R[DX], i;
                fprintf(tlog, " DS:DX=\"");
                for (i = 0; i < 64; i++) {
                    uint8_t c = rd8(S[DS], (uint16_t)(o + i));
                    if (!c) break;
                    fputc((c >= 32 && c < 127) ? c : '?', tlog);
                }
                fprintf(tlog, "\"");
            }
            fprintf(tlog, "\n");
        }
    }
#endif
    push16(get_flags());
    push16(S[CS]);
    push16(IP);
    fIF = 0; fTF = 0;
    S[CS] = seg; IP = off;
}

/* ------------------------------------------------------------------ */
/* Keyboard buffer (BIOS data area)                                    */
/* ------------------------------------------------------------------ */

static int kbd_count(void) {
    int head = rd16(0x40, 0x1A), tail = rd16(0x40, 0x1C);
    if (head == tail) return 0;
    if (head < tail) return (tail - head) / 2;
    return (0x3E - head + tail) / 2;
}

static uint16_t kbd_peek(void) {
    return rd16(0x40, rd16(0x40, 0x1A));
}

static uint16_t kbd_pop(void) {
    int head = rd16(0x40, 0x1A);
    uint16_t v = rd16(0x40, head);
    head += 2;
    if (head == 0x3E) head = 0x1E;
    wr16(0x40, 0x1A, head);
    return v;
}

static void kbd_put(uint16_t v) {
    int tail = rd16(0x40, 0x1C);
    int next = tail + 2;
    if (next == 0x3E) next = 0x1E;
    if (next == rd16(0x40, 0x1A)) return;  /* full */
    wr16(0x40, tail, v);
    wr16(0x40, 0x1C, next);
}

/* ------------------------------------------------------------------ */
/* Timer                                                               */
/* ------------------------------------------------------------------ */

static void timer_tick(void) {
    uint32_t t = rd16(0x40, 0x6C) | ((uint32_t)rd16(0x40, 0x6E) << 16);
    t++;
    if (t >= 0x001800B0) {
        t = 0;
        wr8(0x40, 0x70, 1);
    }
    wr16(0x40, 0x6C, t & 0xFFFF);
    wr16(0x40, 0x6E, t >> 16);
}

/* ------------------------------------------------------------------ */
/* INT 10h                                                             */
/* ------------------------------------------------------------------ */

static void int10(void) {
    int ah = R[AX] >> 8;
    switch (ah) {
    case 0x00: {
        int i;
        wr8(0x40, VID_MODE, R[AX] & 0xFF);
        wr16(0x40, VID_COLS, 80);
        for (i = 0; i < 80*25; i++)
            ((uint16_t *)(void *)&mem[CRT_BASE])[i] = 0x0720;
        set_cursor(0, 0);
        break;
    }
    case 0x01: wr16(0x40, CURSOR_START, R[CX]); break;
    case 0x02: set_cursor(R[DX] >> 8, R[DX] & 0xFF); break;
    case 0x03:
        R[CX] = rd16(0x40, CURSOR_START);
        R[DX] = (cur_row() << 8) | cur_col();
        break;
    case 0x05: wr8(0x40, ACTIVE_PAGE, R[AX] & 0xFF); break;
    case 0x06: {
        int n = R[AX] & 0xFF;
        int top = R[CX] >> 8, left = R[CX] & 0xFF;
        int bottom = R[DX] >> 8, right = R[DX] & 0xFF;
        uint8_t attr = R[BX] >> 8;
        int i;
        if (n == 0) n = bottom - top + 1;
        for (i = 0; i < n; i++)
            scroll_up(top, left, bottom, right, attr);
        break;
    }
    case 0x07: {
        int n = R[AX] & 0xFF;
        int top = R[CX] >> 8, left = R[CX] & 0xFF;
        int bottom = R[DX] >> 8, right = R[DX] & 0xFF;
        uint8_t attr = R[BX] >> 8;
        int i;
        if (n == 0) n = bottom - top + 1;
        for (i = 0; i < n; i++)
            scroll_down(top, left, bottom, right, attr);
        break;
    }
    case 0x08: R[AX] = *cell(cur_row(), cur_col()); break;
    case 0x09: {
        int n = R[CX];
        uint16_t v = (uint16_t)(((R[BX] & 0xFF) << 8) | (R[AX] & 0xFF));
        while (n--) *cell(cur_row(), cur_col()) = v;
        screen_dirty = 1;
        break;
    }
    case 0x0A: {
        int n = R[CX];
        while (n--) *cell(cur_row(), cur_col()) =
            (uint16_t)((*cell(cur_row(), cur_col()) & 0xFF00) | (R[AX] & 0xFF));
        screen_dirty = 1;
        break;
    }
    case 0x0E: teletype(R[AX] & 0xFF); break;
    case 0x0F:
        R[AX] = (80 << 8) | rd8(0x40, VID_MODE);
        R[BX] = rd8(0x40, ACTIVE_PAGE);
        break;
    default: break;
    }
}

/* ------------------------------------------------------------------ */
/* INT 13h                                                             */
/* ------------------------------------------------------------------ */

static uint8_t *disk_for(int drive) { return drive ? diskB : diskA; }

static void int13(void) {
    int ah = R[AX] >> 8;
    int drive = R[DX] & 0xFF;
    switch (ah) {
    case 0x00: case 0x01:
        R[AX] = 0; fCF = 0;
        return;
    case 0x02: case 0x03: case 0x04: {
        int nsec = R[AX] & 0xFF;
        int cyl = R[CX] >> 8;
        int sect = R[CX] & 0x3F;
        int head = R[DX] >> 8;
        uint16_t seg = S[ES], off = R[BX], first_off = R[BX];
        int lba, i, j, ok = 1;
        uint8_t *dsk;
        if (drive > 1 || cyl > 39 || head > 1 || sect < 1 || sect > 9) {
            R[AX] = 0x04 << 8; fCF = 1;
            return;
        }
        lba = (cyl * 2 + head) * 9 + sect - 1;
        dsk = disk_for(drive);
        if (getenv("PDFDBG13"))
            fprintf(stderr, "int13 r/w ah=%d drv=%d cyl=%d sect=%d head=%d lba=%d es=%04x bx=%04x dsk[lba]=%02x\n",
                    ah, drive, cyl, sect, head, lba, S[ES], R[BX], dsk[lba*512]);
        for (i = 0; i < nsec; i++) {
            int src = (lba + i) * 512;
            if (src + 512 > DISK_SIZE) { ok = 0; break; }
            if (ah == 0x03) {
                for (j = 0; j < 512; j++)
                    dsk[src + j] = rd8(seg, off + j);
            } else {
                for (j = 0; j < 512; j++)
                    wr8(seg, off + j, dsk[src + j]);
            }
            off += 512;
        }
        if (!ok) { R[AX] = 0x04 << 8; fCF = 1; return; }
        if (getenv("PDFDBG13"))
            fprintf(stderr, "int13 read es=%04x bx=%04x n=%d mem[700]=%02x mem[716]=%02x mem[1650]=%02x\n",
                    S[ES], first_off, nsec, mem[0x700], mem[0x716], mem[0x1650]);
        R[AX] = nsec; fCF = 0;
        return;
    }
    case 0x05: {
        int cyl = R[CX] >> 8, head = R[DX] >> 8;
        uint8_t *dsk = disk_for(drive);
        int base = (cyl * 2 + head) * 9 * 512;
        int s, j;
        for (s = 0; s < 9; s++) {
            uint8_t *es = &dsk[base + s*512];
            for (j = 0; j < 512; j += 4) {
                es[j] = (uint8_t)cyl; es[j+1] = (uint8_t)head;
                es[j+2] = (uint8_t)(s + 1); es[j+3] = 2;
            }
        }
        R[AX] = 0; fCF = 0;
        return;
    }
    case 0x08:
        R[AX] = 0;
        R[BX] = 0;
        R[CX] = (39 << 8) | 9;
        R[DX] = (1 << 8) | 2;
        S[ES] = 0; R[DI] = 0x0522;
        fCF = 0;
        return;
    default:
        R[AX] = 0x01 << 8; fCF = 1;
        return;
    }
}

/* ------------------------------------------------------------------ */
/* INT 16h                                                             */
/* ------------------------------------------------------------------ */

static void int16(void) {
    int ah = R[AX] >> 8;
    switch (ah) {
    case 0x00: case 0x10:
        if (kbd_count() == 0) {
            /* No key yet: return and re-execute this INT 16h by rewinding
             * IP past the two-byte "INT 16h" instruction.  This keeps the
             * machine pump running instead of blocking inside the BIOS. */
            iret_sim();
            IP -= 2;
            bios_no_iret = 1;
            return;
        }
        R[AX] = kbd_pop();
        break;
    case 0x01: case 0x11:
        if (kbd_count() == 0) {
            fZF = 1;
        } else {
            R[AX] = kbd_peek();
            fZF = 0;
        }
        break;
    case 0x02: case 0x12:
        R[AX] = (R[AX] & 0xFF00) | rd8(0x40, 0x17);
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* INT 1Ah                                                             */
/* ------------------------------------------------------------------ */

static uint16_t bcd(uint16_t v) {
    return (uint16_t)(((v / 10) << 4) | (v % 10));
}

static void int1a(void) {
    int ah = R[AX] >> 8;
    switch (ah) {
    case 0x00: {
        uint32_t t = rd16(0x40, 0x6C) | ((uint32_t)rd16(0x40, 0x6E) << 16);
        R[CX] = (uint16_t)(t >> 16); R[DX] = (uint16_t)(t & 0xFFFF);
        R[AX] = (R[AX] & 0xFF00) | (rd8(0x40, 0x70) ? 1 : 0);
        wr8(0x40, 0x70, 0);
        break;
    }
    case 0x01:
        wr16(0x40, 0x6C, R[DX]);
        wr16(0x40, 0x6E, R[CX]);
        wr8(0x40, 0x70, 0);
        break;
    case 0x02: {
        int s = pdf_time_secs();
        int h = s / 3600, m = (s % 3600) / 60, sec = s % 60;
        R[CX] = (uint16_t)((bcd((uint16_t)h) << 8) | bcd((uint16_t)m));
        R[DX] = (uint16_t)(bcd((uint16_t)sec) << 8);
        fCF = 0;
        break;
    }
    case 0x04: {
        int d = pdf_time_days();
        int year = 1980 + d / 365;
        int yday = d % 365;
        static const int mdays[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
        int mon = 0;
        while (mon < 11 && yday >= mdays[mon]) { yday -= mdays[mon]; mon++; }
        R[CX] = (uint16_t)((bcd((uint16_t)(year / 100)) << 8) | bcd((uint16_t)(year % 100)));
        R[DX] = (uint16_t)((bcd((uint16_t)(mon + 1)) << 8) | bcd((uint16_t)(yday + 1)));
        fCF = 0;
        break;
    }
    default:
        fCF = 1;
        break;
    }
}

/* ------------------------------------------------------------------ */
/* INT 09h - keyboard IRQ                                              */
/* ------------------------------------------------------------------ */

static void int09(void) {
    uint8_t sc, shift;
    int make, ctrl, alt;

    if (kq_head == kq_tail) return;
    sc = kq[kq_head];
    kq_head = (kq_head + 1) % KQ_SIZE;

    make = !(sc & 0x80);
    sc &= 0x7F;
    shift = rd8(0x40, 0x17);
    ctrl = shift & SF_CTRL;
    alt = shift & SF_ALT;

    switch (sc) {
    case 0x2A: if (make) shift |= SF_LSHIFT; else shift &= ~SF_LSHIFT; break;
    case 0x36: if (make) shift |= SF_RSHIFT; else shift &= ~SF_RSHIFT; break;
    case 0x1D: if (make) shift |= SF_CTRL;  else shift &= ~SF_CTRL; break;
    case 0x38: if (make) shift |= SF_ALT;   else shift &= ~SF_ALT; break;
    }
    wr8(0x40, 0x17, shift);
    if (!make) return;
    if (sc == 0x2A || sc == 0x36 || sc == 0x1D || sc == 0x38)
        return;                             /* modifiers: state only, no queue */

    if (sc == 0x46 && ctrl) {             /* Ctrl-Break */
        kbd_put((0x46 << 8) | 0x03);
        chain_user_hook(0x1B);
        return;
    }

    {
        uint8_t ch = 0;
        if (sc < 0x54) {
            if (alt) {
                ch = 0;
            } else if (ctrl) {
                ch = keymap_norm[sc];
                if (ch >= 'a' && ch <= 'z') ch = (uint8_t)(ch - 'a' + 1);
                else if (ch == '-') ch = 0x1F;
                else if (ch == '@') ch = 0x00;
            } else if (shift & (SF_LSHIFT | SF_RSHIFT)) {
                ch = keymap_shift[sc];
            } else {
                ch = keymap_norm[sc];
            }
        }
        kbd_put(((uint16_t)sc << 8) | ch);
    }
}

/* ------------------------------------------------------------------ */
/* Power-on initialization                                             */
/* ------------------------------------------------------------------ */

static void machine_init(void) {
    static const uint8_t rom_vecs[] = {
        0x00, 0x01, 0x02, 0x03, 0x04,    /* CPU exceptions -> safe stubs */
        0x05, 0x08, 0x09, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16,
        0x17, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x29, 0x41, 0x42,
        0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A
    };
    unsigned i;
    int p, s;
    uint32_t ticks;

    memset(mem, 0, MEMSIZE);
    for (i = 0; i < 256; i++)
        mem[0xF0000 + i*2] = 0xF1;        /* ROM service traps */

    /* CPU exception vectors default to ROM stubs (safe IRETs) before
     * DOS installs its own handlers */
    for (i = 0; i < sizeof(rom_vecs); i++) {
        int n = rom_vecs[i];
        wr16(0, n*4, (uint16_t)(n*2));
        wr16(0, n*4 + 2, 0xF000);
    }

    wr16(0x40, 0x10, 0x0061);             /* equipment: 2 floppies, 80x25 */
    wr16(0x40, 0x13, 640);
    wr8(0x40, 0x49, 3);
    wr16(0x40, 0x4A, 80);
    wr16(0x40, 0x4C, 0x4000);
    wr16(0x40, 0x4E, 0);
    for (p = 0; p < 8; p++) wr16(0x40, 0x50 + p*2, 0);
    wr16(0x40, 0x60, 0x0607);
    wr8(0x40, 0x62, 0);
    wr16(0x40, 0x63, 0x03D4);
    wr8(0x40, 0x65, 0x09);
    wr8(0x40, 0x66, 0x30);
    wr16(0x40, 0x6C, 0); wr16(0x40, 0x6E, 0);
    wr8(0x40, 0x70, 0);
    wr16(0x40, 0x72, 0);
    wr16(0x40, 0x1A, 0x1E); wr16(0x40, 0x1C, 0x1E);
    wr16(0x40, 0x80, 0x1E); wr16(0x40, 0x82, 0x3E);
    wr16(0x40, 0xA0, (uint16_t)pdf_time_days());
    s = pdf_time_secs();
    ticks = (uint32_t)((double)s * 18.2065);
    wr16(0x40, 0x6C, (uint16_t)(ticks & 0xFFFF));
    wr16(0x40, 0x6E, (uint16_t)(ticks >> 16));

    for (i = 0; i < 80*25; i++)
        ((uint16_t *)(void *)&mem[CRT_BASE])[i] = 0x0720;

    if (pdf_load_file("diskA.img", diskA, DISK_SIZE) != DISK_SIZE)
        pdf_console_log("msdospdf: diskA.img missing", 28);
    pdf_load_file("diskB.img", diskB, DISK_SIZE);
    for (i = 0; i < 512; i++)
        mem[0x7C00 + i] = diskA[i];

    memset(R, 0, sizeof(R));
    S[ES] = S[CS] = S[SS] = S[DS] = 0;
    R[SP] = 0x7C00;
    R[DX] = 0x0000;                       /* DL = boot drive */
    IP = 0x7C00;
    set_flags(0x0200);
    halted = 0;
    total_instrs = 0;
    instrs_to_tick = INSTRS_PER_TICK;
    kq_head = kq_tail = 0;
    ss_block = 0;
    screen_dirty = 1;
}

/* ------------------------------------------------------------------ */
/* ROM service dispatcher                                              */
/* ------------------------------------------------------------------ */

static void bios_service(int n) {
    bios_no_iret = 0;
    bios_vec_is_irq = (n == 0x08 || n == 0x09);
    switch (n) {
    case 0x05: break;                     /* print screen: no-op */
    case 0x08:                            /* timer IRQ */
        timer_tick();
        chain_user_hook(0x1C);            /* user timer hook */
        break;
    case 0x09: int09(); break;
    case 0x10: int10(); break;
    case 0x11: R[AX] = 0x0061; break;
    case 0x12: R[AX] = 640; break;
    case 0x13: int13(); break;
    case 0x14:
        if ((R[AX] >> 8) == 0x02) R[AX] = (0x01 << 8) | 0x1A;
        else R[AX] = 0x0000;
        break;
    case 0x15: fCF = 1; R[AX] = (R[AX] & 0xFF00) | 0x86; break;
    case 0x16: int16(); break;
    case 0x17:
        if ((R[AX] >> 8) == 0x00) {
            char buf[1];
            buf[0] = (char)(R[AX] & 0xFF);
            pdf_console_log(buf, 1);
        }
        R[AX] = (R[AX] & 0xFF00) | 0x10;
        break;
    case 0x19:                            /* warm boot */
        machine_init();
        return;                           /* no iret: fresh state */
    case 0x1A: int1a(); break;
    case 0x1B: case 0x1C: break;
    case 0x1D: case 0x1E: break;
    default: break;
    }
    if (!bios_no_iret)
        iret_sim();
}

/* ------------------------------------------------------------------ */
/* Event pump                                                          */
/* ------------------------------------------------------------------ */

void i8086_poll_events(void) {
    if (instrs_to_tick == 0) {
        instrs_to_tick = INSTRS_PER_TICK;
        if (fIF && !ss_block) {
            do_int(0x08);
        } else {
            timer_tick();
        }
    }
    if (kq_head != kq_tail && fIF && !ss_block) {
        do_int(0x09);
    }
}

/* ------------------------------------------------------------------ */
/* The interpreter                                                     */
/* ------------------------------------------------------------------ */

#define DIRV (fDF ? -1 : 1)

static void alu_op(int op, uint8_t *d8, uint16_t *d16, uint8_t s8, uint16_t s16, int w) {
    switch (op) {
    case 0: if (w) *d16 = add16(*d16, s16, 0); else *d8 = add8(*d8, s8, 0); break;
    case 1: if (w) *d16 = or16(*d16, s16);  else *d8 = or8(*d8, s8);  break;
    case 2: if (w) *d16 = add16(*d16, s16, fCF); else *d8 = add8(*d8, s8, fCF); break;
    case 3: if (w) *d16 = sub16(*d16, s16, fCF); else *d8 = sub8(*d8, s8, fCF); break;
    case 4: if (w) *d16 = and16(*d16, s16); else *d8 = and8(*d8, s8); break;
    case 5: if (w) *d16 = sub16(*d16, s16, 0); else *d8 = sub8(*d8, s8, 0); break;
    case 6: if (w) *d16 = xor16(*d16, s16); else *d8 = xor8(*d8, s8); break;
    case 7: if (w) sub16(*d16, s16, 0); else sub8(*d8, s8, 0); break;
    }
}

static void do_shift(int op, int w, uint16_t *v, int count) {
    count &= 0x1F;
    if (count == 0) return;
    {
        int bits = w ? 16 : 8;
        uint32_t mask = (1u << bits) - 1;
        int i;
        for (i = 0; i < count; i++) {
            uint16_t old = *v;
            int cf = fCF;
            switch (op) {
            case 0: case 2:               /* ROL / RCL */
                fCF = (old >> (bits - 1)) & 1;
                *v = (uint16_t)((op == 0) ? ((old << 1) | fCF)
                                          : ((old << 1) | cf));
                *v = (uint16_t)(*v & mask);
                if (op == 0) fOF = fCF ^ ((*v >> (bits-1)) & 1);
                break;
            case 1: case 3:               /* ROR / RCR */
                fCF = old & 1;
                *v = (uint16_t)((op == 1) ? ((old >> 1) | (fCF << (bits-1)))
                                          : ((old >> 1) | (cf << (bits-1))));
                *v = (uint16_t)(*v & mask);
                break;
            case 4: case 6:               /* SHL / SAL */
                fCF = (old >> (bits - 1)) & 1;
                *v = (uint16_t)((old << 1) & mask);
                fOF = fCF ^ ((*v >> (bits-1)) & 1);
                break;
            case 5:                       /* SHR */
                fCF = old & 1;
                *v = (uint16_t)(old >> 1);
                fOF = (old >> (bits-1)) & 1;
                break;
            case 7:                       /* SAR */
                fCF = old & 1;
                if (w) *v = (uint16_t)(((int16_t)old) >> 1);
                else   *v = (uint16_t)(((int8_t)old) >> 1) & 0xFF;
                fOF = 0;
                break;
            }
        }
        if (w) set_szp16(*v); else set_szp8((uint8_t)*v);
        if (op >= 4 && op != 7) { /* OF handled per-iteration above */ }
    }
}

static int cond(int cc) {
    switch (cc) {
    case 0x0: return fOF;
    case 0x1: return !fOF;
    case 0x2: return fCF;
    case 0x3: return !fCF;
    case 0x4: return fZF;
    case 0x5: return !fZF;
    case 0x6: return fCF || fZF;
    case 0x7: return !(fCF || fZF);
    case 0x8: return fSF;
    case 0x9: return !fSF;
    case 0xA: return fPF;
    case 0xB: return !fPF;
    case 0xC: return fSF != fOF;
    case 0xD: return fSF == fOF;
    case 0xE: return fZF || (fSF != fOF);
    case 0xF: return !fZF && (fSF == fOF);
    }
    return 0;
}

int pdf_trace = 0;
int pdf_trace_max = 2000000;
int pdf_trace_seg = -1;                 /* if >= 0: only trace this CS */
int pdf_trace_lo = 0, pdf_trace_hi = 0xFFFF;
int pdf_trace_watch_ip = -1;            /* at this IP, also dump watch mem */
int pdf_trace_watch_seg = 0, pdf_trace_watch_off = 0, pdf_trace_watch_len = 0;
static int pdf_trace_count = 0;

static void step(void) {
    uint8_t op;
    int rep = 0;

    ip_ring[ip_ring_pos] = ((uint32_t)S[CS] << 16) | IP;
    ip_ring_pos = (ip_ring_pos + 1) & 63;

    if (pdf_trace && pdf_trace_count < pdf_trace_max) {
        if (pdf_trace_seg < 0 || (S[CS] == pdf_trace_seg &&
                                  IP >= pdf_trace_lo && IP <= pdf_trace_hi)) {
            int i;
            pdf_trace_count++;
            fprintf(stderr, "%04X:%04X op=%02X AX=%04X BX=%04X CX=%04X DX=%04X SI=%04X DI=%04X SP=%04X DS=%04X ES=%04X\n",
                    S[CS], IP, rd8(S[CS], IP), R[AX], R[BX], R[CX], R[DX], R[SI], R[DI], R[SP], S[DS], S[ES]);
            if (pdf_trace_watch_ip >= 0 && S[CS] == pdf_trace_seg &&
                IP == (unsigned)pdf_trace_watch_ip && pdf_trace_watch_len > 0) {
                fprintf(stderr, "    watch[%04X:%04X] =", pdf_trace_watch_seg, pdf_trace_watch_off);
                for (i = 0; i < pdf_trace_watch_len; i++)
                    fprintf(stderr, " %02X", rd8(pdf_trace_watch_seg, (uint16_t)(pdf_trace_watch_off + i)));
                fprintf(stderr, "  |%.*s|\n", pdf_trace_watch_len,
                        &mem[lin(pdf_trace_watch_seg, pdf_trace_watch_off)]);
            }
        }
    }
    seg_ovr = 0;

prefix:
    op = fetch8();
    switch (op) {
    case 0x26: seg_ovr = ES + 1; goto prefix;
    case 0x2E: seg_ovr = CS + 1; goto prefix;
    case 0x36: seg_ovr = SS + 1; goto prefix;
    case 0x3E: seg_ovr = DS + 1; goto prefix;
    case 0xF0: goto prefix;
    case 0xF2: rep = 2; goto prefix;
    case 0xF3: rep = 1; goto prefix;
    }

    switch (op) {
    case 0x00: case 0x08: case 0x10: case 0x18:
    case 0x20: case 0x28: case 0x30: case 0x38: {
        int aop = op >> 3;
        uint8_t src, dst;
        modrm();
        src = rm_r8(mrm_reg);
        dst = read_rm8();
        alu_op(aop, &dst, NULL, src, 0, 0);
        if (aop != 7) write_rm8(dst);
        break;
    }
    case 0x01: case 0x09: case 0x11: case 0x19:
    case 0x21: case 0x29: case 0x31: case 0x39: {
        int aop = op >> 3;
        uint16_t src, dst;
        modrm();
        src = R[mrm_reg];
        dst = read_rm16();
        alu_op(aop, NULL, &dst, 0, src, 1);
        if (aop != 7) write_rm16(dst);
        break;
    }
    case 0x02: case 0x0A: case 0x12: case 0x1A:
    case 0x22: case 0x2A: case 0x32: case 0x3A: {
        int aop = op >> 3;
        uint8_t src, dst;
        modrm();
        src = read_rm8();
        dst = rm_r8(mrm_reg);
        alu_op(aop, &dst, NULL, src, 0, 0);
        if (aop != 7) rm_w8(mrm_reg, dst);
        break;
    }
    case 0x03: case 0x0B: case 0x13: case 0x1B:
    case 0x23: case 0x2B: case 0x33: case 0x3B: {
        int aop = op >> 3;
        uint16_t src, dst;
        modrm();
        src = read_rm16();
        dst = R[mrm_reg];
        alu_op(aop, NULL, &dst, 0, src, 1);
        if (aop != 7) R[mrm_reg] = dst;
        break;
    }
    case 0x04: case 0x0C: case 0x14: case 0x1C:
    case 0x24: case 0x2C: case 0x34: case 0x3C: {
        int aop = (op >> 3) & 7;
        uint8_t src = fetch8();
        uint8_t dst = R[AX] & 0xFF;
        uint16_t d16 = 0;
        alu_op(aop, &dst, &d16, src, 0, 0);
        if (aop != 7) R[AX] = (R[AX] & 0xFF00) | dst;
        break;
    }
    case 0x05: case 0x0D: case 0x15: case 0x1D:
    case 0x25: case 0x2D: case 0x35: case 0x3D: {
        int aop = (op >> 3) & 7;
        uint16_t src = fetch16();
        uint16_t dst = R[AX];
        uint8_t d8 = 0;
        alu_op(aop, &d8, &dst, 0, src, 1);
        if (aop != 7) R[AX] = dst;
        break;
    }
    case 0x06: push16(S[ES]); break;
    case 0x0E: push16(S[CS]); break;
    case 0x16: push16(S[SS]); break;
    case 0x1E: push16(S[DS]); break;
    case 0x07: S[ES] = pop16(); break;
    case 0x17: S[SS] = pop16(); ss_block = 2; break;
    case 0x1F: S[DS] = pop16(); break;

    case 0x27: {                          /* DAA */
        uint8_t a = R[AX] & 0xFF, old = a;
        int af = fAF, cf = fCF;
        if ((a & 0x0F) > 9 || af) { fCF = cf || ((unsigned)a + 6 > 0xFF); a += 6; fAF = 1; }
        else fAF = 0;
        if (old > 0x99 || cf) { a += 0x60; fCF = 1; } else fCF = 0;
        R[AX] = (R[AX] & 0xFF00) | a;
        set_szp8(a);
        break;
    }
    case 0x2F: {                          /* DAS */
        uint8_t a = R[AX] & 0xFF, old = a;
        int af = fAF, cf = fCF;
        if ((a & 0x0F) > 9 || af) { fCF = cf || (a < 6); a -= 6; fAF = 1; }
        else fAF = 0;
        if (old > 0x99 || cf) { a -= 0x60; fCF = 1; }
        R[AX] = (R[AX] & 0xFF00) | a;
        set_szp8(a);
        break;
    }
    case 0x37:                            /* AAA */
        if ((R[AX] & 0x0F) > 9 || fAF) { R[AX] += 0x106; fAF = 1; fCF = 1; }
        else { fAF = 0; fCF = 0; }
        R[AX] &= 0xFF0F;
        break;
    case 0x3F:                            /* AAS */
        if ((R[AX] & 0x0F) > 9 || fAF) {
            R[AX] = (uint16_t)((R[AX] & 0xFF00) - 0x100 + ((R[AX] & 0xFF) - 6));
            fAF = 1; fCF = 1;
        } else { fAF = 0; fCF = 0; }
        R[AX] &= 0xFF0F;
        break;

    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44: case 0x45:
    case 0x46: case 0x47: {
        int r = op & 7, cf = fCF;
        R[r] = add16(R[r], 1, 0);
        fCF = cf;
        break;
    }
    case 0x48: case 0x49: case 0x4A: case 0x4B: case 0x4C: case 0x4D:
    case 0x4E: case 0x4F: {
        int r = op & 7, cf = fCF;
        R[r] = sub16(R[r], 1, 0);
        fCF = cf;
        break;
    }
    case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55:
    case 0x56: case 0x57: {
        int r = op & 7;
        push16(r == SP ? (uint16_t)(R[SP] - 2) : R[r]);  /* 8086 PUSH SP */
        break;
    }
    case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D:
    case 0x5E: case 0x5F:
        R[op & 7] = pop16();
        break;

    case 0x60: case 0x61: case 0x62: case 0x63: case 0x64: case 0x65:
    case 0x66: case 0x67: case 0x68: case 0x69: case 0x6A: case 0x6B:
    case 0x6C: case 0x6D: case 0x6E: case 0x6F:
        break;                             /* undefined on 8086: NOP */

    case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75:
    case 0x76: case 0x77: case 0x78: case 0x79: case 0x7A: case 0x7B:
    case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
        int8_t d = (int8_t)fetch8();
        if (cond(op & 0xF)) IP = (uint16_t)(IP + d);
        break;
    }

    case 0x80: case 0x82: {
        int aop;
        uint8_t src, dst;
        modrm();
        aop = mrm_reg;
        src = fetch8();
        dst = read_rm8();
        alu_op(aop, &dst, NULL, src, 0, 0);
        if (aop != 7) write_rm8(dst);
        break;
    }
    case 0x81: {
        int aop;
        uint16_t src, dst;
        modrm();
        aop = mrm_reg;
        src = fetch16();
        dst = read_rm16();
        alu_op(aop, NULL, &dst, 0, src, 1);
        if (aop != 7) write_rm16(dst);
        break;
    }
    case 0x83: {
        int aop;
        uint16_t src, dst;
        modrm();
        aop = mrm_reg;
        src = (uint16_t)(int16_t)(int8_t)fetch8();
        dst = read_rm16();
        alu_op(aop, NULL, &dst, 0, src, 1);
        if (aop != 7) write_rm16(dst);
        break;
    }

    case 0x84: modrm(); { uint8_t v = read_rm8() & rm_r8(mrm_reg); set_szp8(v); fCF=fOF=fAF=0; } break;
    case 0x85: modrm(); { uint16_t v = read_rm16() & R[mrm_reg]; set_szp16(v); fCF=fOF=fAF=0; } break;
    case 0x86: {
        uint8_t a, b;
        modrm();
        a = read_rm8(); b = rm_r8(mrm_reg);
        write_rm8(b); rm_w8(mrm_reg, a);
        break;
    }
    case 0x87: {
        uint16_t a, b;
        modrm();
        a = read_rm16(); b = R[mrm_reg];
        write_rm16(b); R[mrm_reg] = a;
        break;
    }
    case 0x88: modrm(); write_rm8(rm_r8(mrm_reg)); break;
    case 0x89: modrm(); write_rm16(R[mrm_reg]); break;
    case 0x8A: modrm(); rm_w8(mrm_reg, read_rm8()); break;
    case 0x8B: modrm(); R[mrm_reg] = read_rm16(); break;
    case 0x8C: modrm(); write_rm16(S[mrm_reg & 3]); break;
    case 0x8D: modrm(); R[mrm_reg] = mrm_off; break;
    case 0x8E: modrm(); S[mrm_reg & 3] = read_rm16();
               if ((mrm_reg & 3) == SS) ss_block = 2;
               break;
    case 0x8F: modrm(); { uint16_t v = pop16(); write_rm16(v); } break;

    case 0x90: break;
    case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
        int r = op & 7;
        uint16_t t = R[AX]; R[AX] = R[r]; R[r] = t;
        break;
    }
    case 0x98: R[AX] = (uint16_t)(int16_t)(int8_t)(R[AX] & 0xFF); break;
    case 0x99: R[DX] = (R[AX] & 0x8000) ? 0xFFFF : 0; break;
    case 0x9A: {
        uint16_t off = fetch16(), seg = fetch16();
        push16(S[CS]); push16(IP);
        S[CS] = seg; IP = off;
        break;
    }
    case 0x9B: break;
    case 0x9C: push16(get_flags()); break;
    case 0x9D: set_flags(pop16()); break;
    case 0x9E: {
        uint8_t h = R[AX] >> 8;
        fCF = h & 1; fPF = (h >> 2) & 1; fAF = (h >> 4) & 1;
        fZF = (h >> 6) & 1; fSF = (h >> 7) & 1;
        break;
    }
    case 0x9F: R[AX] = (R[AX] & 0x00FF) | ((get_flags() & 0xFF) << 8); break;   /* LAHF: AH <- flags */

    case 0xA0: { uint16_t a = fetch16(); R[AX] = (R[AX] & 0xFF00) | rd8(S[seg_ovr ? seg_ovr-1 : DS], a); } break;
    case 0xA1: { uint16_t a = fetch16(); R[AX] = rd16(S[seg_ovr ? seg_ovr-1 : DS], a); } break;
    case 0xA2: { uint16_t a = fetch16(); wr8(S[seg_ovr ? seg_ovr-1 : DS], a, R[AX] & 0xFF); } break;
    case 0xA3: { uint16_t a = fetch16(); wr16(S[seg_ovr ? seg_ovr-1 : DS], a, R[AX]); } break;

    case 0xA4: case 0xA5: case 0xA6: case 0xA7:
    case 0xAA: case 0xAB: case 0xAC: case 0xAD: case 0xAE: case 0xAF: {
        int w = op & 1;
        int is_cmps = (op == 0xA6 || op == 0xA7);
        int is_scas = (op == 0xAE || op == 0xAF);
        int is_lods = (op == 0xAC || op == 0xAD);
        int is_stos = (op == 0xAA || op == 0xAB);
        int is_movs = (op == 0xA4 || op == 0xA5);
        uint16_t sseg = S[seg_ovr ? seg_ovr - 1 : DS];
        do {
            if (rep && R[CX] == 0) break;     /* REP with CX=0: no-op */
#ifdef STRDBG
            if ((op & 0xFE) == 0xA6 && rep)   /* repe/repne cmpsb/cmpsw */
                fprintf(stderr, "  [strdbg] %04X:%04X cmps w=%d CX=%04X SI=%04X([%02X]) DI=%04X([%02X]) ZF=%d\n",
                        S[CS], IP, w, R[CX], R[SI],
                        w ? rd16(sseg, R[SI]) & 0xFF : rd8(sseg, R[SI]),
                        R[DI],
                        w ? rd16(S[ES], R[DI]) & 0xFF : rd8(S[ES], R[DI]),
                        fZF);
#endif
            if (is_movs) {
                if (w) wr16(S[ES], R[DI], rd16(sseg, R[SI]));
                else   wr8(S[ES], R[DI], rd8(sseg, R[SI]));
                R[SI] = (uint16_t)(R[SI] + (w ? DIRV*2 : DIRV));
                R[DI] = (uint16_t)(R[DI] + (w ? DIRV*2 : DIRV));
            } else if (is_cmps) {
                if (w) sub16(rd16(sseg, R[SI]), rd16(S[ES], R[DI]), 0);
                else   sub8(rd8(sseg, R[SI]), rd8(S[ES], R[DI]), 0);
                R[SI] = (uint16_t)(R[SI] + (w ? DIRV*2 : DIRV));
                R[DI] = (uint16_t)(R[DI] + (w ? DIRV*2 : DIRV));
            } else if (is_scas) {
                /* SCAS compares AL/AX with ES:[DI] and advances DI only */
                if (w) sub16(R[AX], rd16(S[ES], R[DI]), 0);
                else   sub8(R[AX] & 0xFF, rd8(S[ES], R[DI]), 0);
                R[DI] = (uint16_t)(R[DI] + (w ? DIRV*2 : DIRV));
            } else if (is_lods) {
                if (w) R[AX] = rd16(sseg, R[SI]);
                else   R[AX] = (R[AX] & 0xFF00) | rd8(sseg, R[SI]);
                R[SI] = (uint16_t)(R[SI] + (w ? DIRV*2 : DIRV));
            } else if (is_stos) {
                if (w) wr16(S[ES], R[DI], R[AX]);
                else   wr8(S[ES], R[DI], R[AX] & 0xFF);
                R[DI] = (uint16_t)(R[DI] + (w ? DIRV*2 : DIRV));
            }
            if (rep) {
                R[CX]--;
                if (is_cmps || is_scas) {
                    if (rep == 1 && !fZF) break;
                    if (rep == 2 && fZF) break;
                }
            } else break;
        } while (1);
        break;
    }

    case 0xA8: { uint8_t imm = fetch8(); set_szp8((R[AX] & 0xFF) & imm); fCF=fOF=fAF=0; } break;
    case 0xA9: { uint16_t imm = fetch16(); set_szp16(R[AX] & imm); fCF=fOF=fAF=0; } break;

    case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5:
    case 0xB6: case 0xB7:
        rm_w8(op & 7, fetch8());
        break;
    case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD:
    case 0xBE: case 0xBF:
        R[op & 7] = fetch16();
        break;

    case 0xC0: case 0xC1: {               /* 186 shift-imm (harmless) */
        int cnt;
        uint16_t v;
        modrm();
        cnt = fetch8();
        if (op == 0xC0) { v = read_rm8(); do_shift(mrm_reg, 0, &v, cnt); write_rm8((uint8_t)v); }
        else             { v = read_rm16(); do_shift(mrm_reg, 1, &v, cnt); write_rm16(v); }
        break;
    }
    case 0xC2: { uint16_t n = fetch16(); IP = pop16(); R[SP] = (uint16_t)(R[SP] + n); } break;
    case 0xC3: IP = pop16(); break;
    case 0xC4: modrm(); R[mrm_reg] = rd16(mrm_seg, mrm_off); S[ES] = rd16(mrm_seg, mrm_off + 2); break;
    case 0xC5: modrm(); R[mrm_reg] = rd16(mrm_seg, mrm_off); S[DS] = rd16(mrm_seg, mrm_off + 2); break;
    case 0xC6: modrm(); write_rm8(fetch8()); break;
    case 0xC7: modrm(); write_rm16(fetch16()); break;
    case 0xC8: case 0xC9: break;
    case 0xCA: { uint16_t n = fetch16(); IP = pop16(); S[CS] = pop16(); R[SP] = (uint16_t)(R[SP] + n); } break;
    case 0xCB: IP = pop16(); S[CS] = pop16(); break;
    case 0xCC: do_int(3); break;
    case 0xCD: do_int(fetch8()); break;
    case 0xCE: if (fOF) do_int(4); break;
    case 0xCF: iret_sim(); break;

    case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
        int cnt;
        uint16_t v;
        modrm();
        cnt = (op == 0xD0 || op == 0xD1) ? 1 : (R[CX] & 0xFF);
        if (op == 0xD0 || op == 0xD2) { v = read_rm8(); do_shift(mrm_reg, 0, &v, cnt); write_rm8((uint8_t)v); }
        else                          { v = read_rm16(); do_shift(mrm_reg, 1, &v, cnt); write_rm16(v); }
        break;
    }
    case 0xD4: {                          /* AAM */
        uint8_t base = fetch8(); (void)base;
        R[AX] = (uint16_t)(((R[AX] & 0xFF) / 10) << 8 | ((R[AX] & 0xFF) % 10));
        set_szp8((uint8_t)R[AX]);
        break;
    }
    case 0xD5: {                          /* AAD */
        uint8_t base = fetch8(); (void)base;
        R[AX] = (uint16_t)((((R[AX] >> 8) * 10) + (R[AX] & 0xFF)) & 0xFF);
        set_szp8((uint8_t)R[AX]);
        break;
    }
    case 0xD6: R[AX] = (R[AX] & 0xFF00) | (fCF ? 0xFF : 0x00); break;
    case 0xD7: R[AX] = (R[AX] & 0xFF00) | rd8(S[seg_ovr ? seg_ovr-1 : DS], (uint16_t)(R[BX] + (R[AX] & 0xFF))); break;
    case 0xD8: case 0xD9: case 0xDA: case 0xDB:
    case 0xDC: case 0xDD: case 0xDE: case 0xDF:
        modrm();
        break;

    case 0xE0: { int8_t d = (int8_t)fetch8(); R[CX]--;
                 if (R[CX] != 0 && !fZF) IP = (uint16_t)(IP + d); } break;
    case 0xE1: { int8_t d = (int8_t)fetch8(); R[CX]--;
                 if (R[CX] != 0 && fZF) IP = (uint16_t)(IP + d); } break;
    case 0xE2: { int8_t d = (int8_t)fetch8(); R[CX]--;
                 if (R[CX] != 0) IP = (uint16_t)(IP + d); } break;
    case 0xE3: { int8_t d = (int8_t)fetch8(); if (R[CX] == 0) IP = (uint16_t)(IP + d); } break;

    case 0xE4: { uint8_t p = fetch8(); R[AX] = (R[AX] & 0xFF00) | port_in(p); } break;
    case 0xE5: { uint8_t p = fetch8(); R[AX] = (uint16_t)(port_in(p) | (port_in((uint8_t)(p+1)) << 8)); } break;
    case 0xE6: { uint8_t p = fetch8(); port_out(p, R[AX] & 0xFF); } break;
    case 0xE7: { uint8_t p = fetch8(); port_out(p, R[AX] & 0xFF); port_out((uint8_t)(p+1), R[AX] >> 8); } break;

    case 0xE8: { int16_t d = (int16_t)fetch16(); push16(IP); IP = (uint16_t)(IP + d); } break;
    case 0xE9: { int16_t d = (int16_t)fetch16(); IP = (uint16_t)(IP + d); } break;
    case 0xEA: { uint16_t o = fetch16(), s = fetch16(); IP = o; S[CS] = s; } break;
    case 0xEB: { int8_t d = (int8_t)fetch8(); IP = (uint16_t)(IP + d); } break;

    case 0xEC: R[AX] = (R[AX] & 0xFF00) | port_in(R[DX] & 0xFF); break;
    case 0xED: { int p = R[DX] & 0xFF; R[AX] = (uint16_t)(port_in((uint8_t)p) | (port_in((uint8_t)(p+1)) << 8)); } break;
    case 0xEE: port_out(R[DX] & 0xFF, R[AX] & 0xFF); break;
    case 0xEF: { int p = R[DX] & 0xFF; port_out((uint8_t)p, R[AX] & 0xFF); port_out((uint8_t)(p+1), R[AX] >> 8); } break;

    case 0xF4: halted = 1; break;
    case 0xF5: fCF = !fCF; break;
    case 0xF8: fCF = 0; break;
    case 0xF9: fCF = 1; break;
    case 0xFA: fIF = 0; break;
    case 0xFB: fIF = 1; break;
    case 0xFC: fDF = 0; break;
    case 0xFD: fDF = 1; break;

    case 0xF1:                            /* ROM BIOS service trap */
        bios_service((IP - 1) >> 1);
        break;

    case 0xF6: {
        modrm();
        switch (mrm_reg) {
        case 0: case 1: { uint8_t imm = fetch8();
                          set_szp8(read_rm8() & imm); fCF=fOF=fAF=0; } break;
        case 2: write_rm8((uint8_t)~read_rm8()); break;
        case 3: { uint8_t v = read_rm8(); write_rm8(sub8(0, v, 0)); } break;
        case 4: {
            unsigned p = (unsigned)(R[AX] & 0xFF) * read_rm8();
            R[AX] = (uint16_t)p;
            fCF = fOF = (R[AX] >> 8) != 0;
            break;
        }
        case 5: {
            int p = (int)(int8_t)(R[AX] & 0xFF) * (int8_t)read_rm8();
            R[AX] = (uint16_t)p;
            fCF = fOF = (p < -128 || p > 127);
            break;
        }
        case 6: {
            uint16_t v = read_rm8();
            unsigned n = R[AX], q, r;
            if (v == 0) { div_fault_log(0, 0, R[AX], v); break; }
            q = n / v; r = n % v;
            if (q > 0xFF) { div_fault_log(0, 0, R[AX], v); break; }
            R[AX] = (uint16_t)((r << 8) | q);
            break;
        }
        case 7: {
            int8_t v = (int8_t)read_rm8();
            int n = (int16_t)R[AX], q, r;
            if (v == 0) { div_fault_log(0, 0, R[AX], v); break; }
            q = n / v; r = n % v;
            if (q > 127 || q < -128) { div_fault_log(0, 1, (uint16_t)R[AX], (uint8_t)v); break; }
            R[AX] = (uint16_t)(((r & 0xFF) << 8) | (q & 0xFF));
            break;
        }
        }
        break;
    }
    case 0xF7: {
        modrm();
        switch (mrm_reg) {
        case 0: case 1: { uint16_t imm = fetch16();
                          set_szp16(read_rm16() & imm); fCF=fOF=fAF=0; } break;
        case 2: write_rm16((uint16_t)~read_rm16()); break;
        case 3: { uint16_t v = read_rm16(); write_rm16(sub16(0, v, 0)); } break;
        case 4: {
            uint32_t p = (uint32_t)R[AX] * read_rm16();
            R[AX] = (uint16_t)p; R[DX] = (uint16_t)(p >> 16);
            fCF = fOF = R[DX] != 0;
            break;
        }
        case 5: {
            int32_t p = (int32_t)(int16_t)R[AX] * (int16_t)read_rm16();
            R[AX] = (uint16_t)p; R[DX] = (uint16_t)((uint32_t)p >> 16);
            fCF = fOF = (p < -32768 || p > 32767);
            break;
        }
        case 6: {
            uint32_t v = read_rm16();
            uint32_t n = ((uint32_t)R[DX] << 16) | R[AX], q, r;
            if (v == 0) { div_fault_log(0, 0, R[AX], v); break; }
            q = n / v; r = n % v;
            if (q > 0xFFFF) { div_fault_log(1, 0, ((unsigned)R[DX] << 16) | R[AX], v); break; }
            R[AX] = (uint16_t)q; R[DX] = (uint16_t)r;
            break;
        }
        case 7: {
            int32_t v = (int16_t)read_rm16();
            int32_t n = (int32_t)(((uint32_t)R[DX] << 16) | R[AX]);
            int32_t q, r;
            if (v == 0) { div_fault_log(0, 0, R[AX], v); break; }
            q = n / v; r = n % v;
            if (q > 32767 || q < -32768) { div_fault_log(1, 1, (uint32_t)(((int32_t)(int16_t)R[DX] << 16) | (int16_t)R[AX]), (uint16_t)v); break; }
            R[AX] = (uint16_t)q; R[DX] = (uint16_t)r;
            break;
        }
        }
        break;
    }

    case 0xFE: {
        modrm();
        switch (mrm_reg) {
        case 0: { int cf = fCF; uint8_t v = read_rm8();
                  write_rm8(add8(v, 1, 0)); fCF = cf; } break;
        case 1: { int cf = fCF; uint8_t v = read_rm8();
                  write_rm8(sub8(v, 1, 0)); fCF = cf; } break;
        }
        break;
    }
    case 0xFF: {
        modrm();
        switch (mrm_reg) {
        case 0: { int cf = fCF; uint16_t v = read_rm16();
                  write_rm16(add16(v, 1, 0)); fCF = cf; } break;
        case 1: { int cf = fCF; uint16_t v = read_rm16();
                  write_rm16(sub16(v, 1, 0)); fCF = cf; } break;
        case 2: { uint16_t off = read_rm16();
                  push16(IP); IP = off; } break;
        case 3: { uint16_t off = rd16(mrm_seg, mrm_off);
                  uint16_t seg = rd16(mrm_seg, mrm_off + 2);
                  push16(S[CS]); push16(IP);
                  IP = off; S[CS] = seg; } break;
        case 4: IP = read_rm16(); break;
        case 5: { uint16_t off = rd16(mrm_seg, mrm_off);
                  uint16_t seg = rd16(mrm_seg, mrm_off + 2);
                  IP = off; S[CS] = seg; } break;
        case 6: push16(read_rm16()); break;
        }
        break;
    }

    default:
        break;
    }
}

static void run(int32_t max_instrs) {
    int32_t n = max_instrs;
    while (n > 0) {
        if (halted) {
            i8086_poll_events();
            if (halted) break;
            continue;
        }
        step();
        n--;
        total_instrs++;
        if (instrs_to_tick > 0) instrs_to_tick--;
        if (ss_block) ss_block--;
        if (fTF) {
            fTF = 0;
            do_int(1);
        }
        if (instrs_to_tick == 0 || kq_head != kq_tail)
            i8086_poll_events();
    }
}

/* ------------------------------------------------------------------ */
/* Ports                                                               */
/* ------------------------------------------------------------------ */

uint8_t port_in(uint8_t p) {
    switch (p) {
    case 0x60:
        if (kq_head != kq_tail) return kq[kq_head];
        return 0;
    case 0x61: return 0x00;
    case 0x20: return 0x00;
    case 0x21: return 0x00;
    case 0x40: case 0x41: case 0x42: case 0x43: return 0x00;
    case 0x64: return 0x14;
    default: return 0xFF;
    }
}

void port_out(uint8_t p, uint8_t v) {
    switch (p) {
    case 0x61:
        if (v & 0x80) {                   /* keyboard reset: consume scancode */
            if (kq_head != kq_tail)
                kq_head = (kq_head + 1) % KQ_SIZE;
        }
        break;
    default:
        break;
    }
}

/* ------------------------------------------------------------------ */
/* Exported API                                                        */
/* ------------------------------------------------------------------ */

EMSCRIPTEN_KEEPALIVE
void vm_start(void) {
    machine_init();
}

EMSCRIPTEN_KEEPALIVE
int vm_run(int max_instrs) {
    run(max_instrs);
    return (int)(total_instrs & 0x7FFFFFFF);
}

EMSCRIPTEN_KEEPALIVE
void display_key_event(int down, int scancode) {
    if (down) kbd_push_scancode(scancode & 0xFF);
    else      kbd_push_scancode((scancode & 0xFF) | 0x80);
}

EMSCRIPTEN_KEEPALIVE
void machine_reset(void) {
    machine_init();
}

EMSCRIPTEN_KEEPALIVE
uint8_t *pdf_get_screen_ptr(void) {
    return &mem[CRT_BASE];
}

EMSCRIPTEN_KEEPALIVE
int pdf_get_cursor(void) {
    return (cur_row() << 8) | cur_col();
}

EMSCRIPTEN_KEEPALIVE
int pdf_is_screen_dirty(void) {
    return screen_dirty;
}

EMSCRIPTEN_KEEPALIVE
void pdf_clear_dirty(void) {
    screen_dirty = 0;
}

EMSCRIPTEN_KEEPALIVE
uint8_t *pdf_get_disk_buffer(int n) {
    return n ? diskB : diskA;
}

EMSCRIPTEN_KEEPALIVE
uint64_t pdf_total_instrs(void) {
    return total_instrs;
}

/* Debug helper: dump physical memory [from, to) to a file (native only). */
EMSCRIPTEN_KEEPALIVE
int pdf_dump_mem(const char *path, int from, int to) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    if (from < 0) from = 0;
    if (to > MEMSIZE) to = MEMSIZE;
    fwrite(mem + from, 1, to - from, f);
    fclose(f);
    return to - from;
}
