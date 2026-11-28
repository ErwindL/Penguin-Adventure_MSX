#include "engine.h"
#include <string.h>
#include <stdlib.h>

RtFn rt_tab[16][0x8000];
int rt_engine = RT_INTERP;
int rt_ring_on;
RtMiss rt_miss[256]; int rt_nmiss;
uint64_t rt_bios_steps, rt_ram_steps;
static const RtEntry *reg_tab; static int reg_n; static const uint8_t (*reg_cov)[0x1000];
static struct { uint8_t bank; uint16_t pc; } ring[256]; static unsigned ring_i;

static uint32_t crc32_of(const uint8_t *p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); }
    return ~c;
}
int rt_register(const RtEntry *e, int n, const uint8_t (*cov)[0x1000], uint32_t rom_len, uint32_t rom_crc) {
    if (msx.rom_mask > 15) return -1;
    if (!msx.rom || msx.rom_size < rom_len || crc32_of(msx.rom, rom_len) != rom_crc) {
        fprintf(stderr, "the recompiled engine was generated from a different ROM (expected %u bytes, CRC32 %08X); using the interpreter\n", rom_len, rom_crc);
        return -1;
    }
    for (int i = 0; i < n; i++) rt_tab[e[i].bank][e[i].pc - 0x4000] = e[i].fn;
    reg_tab = e; reg_n = n; reg_cov = cov;
    return 0;
}
int rt_available(void) { return reg_n > 0; }
int rt_set_engine(int e) {
    if (e != RT_INTERP && !rt_available()) return -1;
    rt_engine = e; msx.cpu.blockmode = (uint8_t)(e != RT_INTERP);
    return 0;
}
void rt_note(uint16_t pc) { ring[ring_i & 255].bank = msx.bank[(pc - 0x4000u) >> 13]; ring[ring_i & 255].pc = pc; ring_i++; }
void rt_print_ring(FILE *f, int n) {
    if (n > 256) n = 256;
    for (int k = n; k >= 1; k--) {
        if ((unsigned)k > ring_i) continue;
        unsigned i = (ring_i - (unsigned)k) & 255; int b = ring[i].bank, pc = ring[i].pc, ent = pc;
        for (int j = 0; j < reg_n; j++) if (reg_tab[j].bank == b && reg_tab[j].pc == pc) { ent = reg_tab[j].entry; break; }
        fprintf(f, "  f_%02X_%04X%s (bank %d, pc %04X)\n", b, ent, ent == pc ? "" : "+", b, pc);
    }
}

/* Code that is not native (BIOS, RAM code, coverage misses) has no block boundaries, so it polls (vblank events, EI delay,
   IRQ acceptance) before every instruction. Instruction starts covered by native code are exempt: there the poll happens
   at block leaders. Both engines apply the same rule. */
static inline int covered(uint16_t pc) {
    uint32_t o = (uint32_t)pc - 0x4000u;
    return o < 0x8000u && reg_cov && (reg_cov[msx.bank[o >> 13]][o >> 3] >> (o & 7) & 1);
}

void rt_slow(void) {
    Z80 *z = &msx.cpu; uint16_t pc = z->pc;
    if ((uint32_t)pc - 0x4000u < 0x8000u) {
        if (rt_engine == RT_RECOMP) {
            uint8_t b = msx.bank[(pc - 0x4000u) >> 13]; int i;
            for (i = 0; i < rt_nmiss; i++) if (rt_miss[i].bank == b && rt_miss[i].pc == pc) break;
            if (i == rt_nmiss && i < 256) { rt_miss[i].bank = b; rt_miss[i].pc = pc; rt_nmiss++; }
            if (i < 256) rt_miss[i].count++;
        }
    } else if (pc < 0x4000) rt_bios_steps++; else rt_ram_steps++;
    int cov = covered(pc);
    if (!cov && rt_boundary(pc)) return;   /* vblank stop or IRQ accepted: the driver continues at z->pc */
#ifdef RT_TRACE
    if (!cov) rt_trace_rec(pc, 1);
#endif
    int ei = z->ei_pending;   /* EI delay: the instruction after EI is never interrupted, the next poll may accept */
    z80_step(z);
    if (ei) z->ei_pending = 0;
}

int rt_boundary(uint16_t pc) {
    Z80 *z = &msx.cpu; z->pc = pc;
    if (z->cycles >= z->next_event) { msx_sync(); if (msx.stop) { z->next_event = 0; return 1; } }
    if (z->ei_pending) { z->ei_pending = 0; return 0; }
    if (z->irq && z->iff1) { z80_irq_accept(z); return 2; }
    return 0;
}

#ifdef RT_TRACE
typedef struct { uint16_t pc, sp, af, bc, de, hl; uint64_t cyc, ne; uint8_t rr, irq, iff, ei; } TraceRec;
static TraceRec *tbuf; static size_t tn, tpos, tcap; int rt_trace_mode;
static uint8_t seen[16][0x8000]; static unsigned nseen; static TraceRec last;
void rt_trace_reset(void) { tpos = 0; if (rt_trace_mode == 1) tn = 0; memset(&last, 0, sizeof last); }
void rt_trace_stats(FILE *f) { fprintf(f, "native block labels executed: %u of %d\n", nseen, reg_n); }
void rt_trace_poll(uint16_t pc) { rt_trace_rec(pc, 0); }
void rt_trace_rec(uint16_t pc, int slow) {
    Z80 *z = &msx.cpu;
    TraceRec r; memset(&r, 0, sizeof r);
    r.pc = pc; r.sp = z->sp; r.af = Z_AF(z); r.bc = Z_BC(z); r.de = Z_DE(z); r.hl = Z_HL(z); r.cyc = z->cycles; r.rr = z->rr; r.ne = z->next_event; r.irq = (uint8_t)(z->irq | (slow << 4)); r.iff = z->iff1; r.ei = z->ei_pending;
    if (!slow) { uint8_t *sp = &seen[msx.bank[(pc - 0x4000u) >> 13]][pc - 0x4000u]; if (!*sp) { *sp = 1; if (rt_tab[msx.bank[(pc - 0x4000u) >> 13]][pc - 0x4000u]) nseen++; } }
    /* collapse spinning on JR $ (the native code fast-forwards it) */
    int same = r.pc == last.pc && r.sp == last.sp && r.af == last.af && r.bc == last.bc && r.de == last.de && r.hl == last.hl && tpos + tn > 0;
    if (same && r.cyc == last.cyc) { last = r; return; }   /* re-poll after a vblank stop */
    last = r;
    if (rt_trace_mode == 1) {
        if (tn == tcap) { tcap = tcap ? tcap * 2 : 1 << 20; tbuf = realloc(tbuf, tcap * sizeof *tbuf); }
        tbuf[tn++] = r;
    } else if (rt_trace_mode == 2) {
        if (tpos < tn && memcmp(&r, &tbuf[tpos], sizeof r)) {
            fprintf(stderr, "TRACE MISMATCH at poll #%zu\n", tpos);
            for (size_t i = tpos >= 6 ? tpos - 6 : 0; i <= tpos; i++)
                fprintf(stderr, "  interp #%zu pc=%04X sp=%04X AF=%04X BC=%04X DE=%04X HL=%04X cyc=%llu R=%02X ne=%llu irq=%d iff=%d ei=%d\n", i, tbuf[i].pc, tbuf[i].sp, tbuf[i].af, tbuf[i].bc, tbuf[i].de, tbuf[i].hl, (unsigned long long)tbuf[i].cyc, tbuf[i].rr, (unsigned long long)tbuf[i].ne, tbuf[i].irq, tbuf[i].iff, tbuf[i].ei);
            fprintf(stderr, "  recomp #%zu pc=%04X sp=%04X AF=%04X BC=%04X DE=%04X HL=%04X cyc=%llu R=%02X ne=%llu irq=%d iff=%d ei=%d\n", tpos, r.pc, r.sp, r.af, r.bc, r.de, r.hl, (unsigned long long)r.cyc, r.rr, (unsigned long long)r.ne, r.irq, r.iff, r.ei);
            exit(3);
        }
        tpos++;
    }
}
#endif

static inline int is_leader(uint16_t pc) { return (uint32_t)pc - 0x4000u < 0x8000u && rt_tab[msx.bank[(pc - 0x4000u) >> 13]][pc - 0x4000u]; }

void rt_run_frame(void) {
    Z80 *z = &msx.cpu;
    if (rt_engine == RT_RECOMP) {
        unsigned long guard = 0;
        while (!msx.stop) { if (++guard > 20000000ul) { msx.stop = 1; break; } rt_enter(z->pc); }
    } else {
        unsigned long guard = 0;   /* a loop in code whose bank was remapped under it never reaches a block boundary */
        while (!msx.stop) {
            if (++guard > 20000000ul) { msx.stop = 1; break; }
            uint16_t pc0 = z->pc; int cov = covered(pc0), r = 0;
            if (is_leader(pc0)) {
#ifdef RT_TRACE
                rt_trace_poll(pc0);
#endif
                r = rt_boundary(pc0);
            } else if (!cov) r = rt_boundary(pc0);
            if (r == 1) break;
            if (r == 2) continue;
#ifdef RT_TRACE
            if (!cov) rt_trace_rec(pc0, 1);
#endif
            int ei = z->ei_pending;
            z80_step(z);
            if (ei) z->ei_pending = 0;
        }
    }
}

void rt_report(FILE *f) {
    fprintf(f, "coverage: %d interpreter fallback address(es) in ROM; %llu BIOS/page-0 steps, %llu RAM-code steps\n",
            rt_nmiss, (unsigned long long)rt_bios_steps, (unsigned long long)rt_ram_steps);
    for (int i = 0; i < rt_nmiss && i < 256; i++)
        fprintf(f, "  MISS bank %d pc %04X (%llu steps)\n", rt_miss[i].bank, rt_miss[i].pc, (unsigned long long)rt_miss[i].count);
}

uint8_t (*rt_covmap)[0x8000];
void rt_cov_enable(void) { if (!rt_covmap) rt_covmap = calloc(16, 0x8000); }
int rt_cov_write(const char *path) {
    FILE *f = fopen(path, "w"); if (!f) { perror(path); return -1; }
    int tot[16] = {0};
    for (int j = 0; j < reg_n; j++) tot[reg_tab[j].bank & 15]++;
    fprintf(f, "# penguin block coverage: native block labels executed (recompiled engine)\n# labels %d\n", reg_n);
    for (int b = 0; b < 16; b++) if (tot[b]) fprintf(f, "# bank %d total %d\n", b, tot[b]);
    int hit = 0;
    for (int j = 0; j < reg_n; j++)
        if (rt_covmap && rt_covmap[reg_tab[j].bank & 15][reg_tab[j].pc - 0x4000u]) { fprintf(f, "E %X %04X\n", reg_tab[j].bank, reg_tab[j].pc); hit++; }
        else fprintf(f, "M %X %04X\n", reg_tab[j].bank, reg_tab[j].pc);   /* not executed (for coverage.py --missing) */
    fclose(f);
    fprintf(stderr, "coverage: %d of %d native block labels executed -> %s\n", hit, reg_n, path);
    return 0;
}
