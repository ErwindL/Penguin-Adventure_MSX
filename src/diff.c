#include "msxrt.h"
#include "engine.h"
#include "diff.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { C_CPU, C_CYCLES, C_RAM, C_VRAM, C_VDP, C_PSG, C_BANK, C_N };
static const char *cname[C_N] = {"cpu registers", "cycles", "RAM C000-FFFF", "VRAM", "VDP registers", "PSG registers", "mapper banks"};
typedef struct { uint64_t h[C_N]; } Dig;

static uint64_t fnv(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ull; }
    return h;
}
static void digest(Dig *d) {
    const Z80 *z = &msx.cpu; uint64_t h = 0xcbf29ce484222325ull;
    h = fnv(h, z->r, 8); h = fnv(h, z->r2, 8); h = fnv(h, &z->ix, 2); h = fnv(h, &z->iy, 2); h = fnv(h, &z->sp, 2); h = fnv(h, &z->pc, 2);
    h = fnv(h, &z->i, 1); h = fnv(h, &z->rr, 1); h = fnv(h, &z->iff1, 1); h = fnv(h, &z->iff2, 1); h = fnv(h, &z->im, 1);
    h = fnv(h, &z->ei_pending, 1); h = fnv(h, &z->irq, 1);
    d->h[C_CPU] = h;
    d->h[C_CYCLES] = z->cycles;
    d->h[C_RAM] = fnv(0xcbf29ce484222325ull, msx.ram + 0xC000, 0x4000);
    d->h[C_VRAM] = fnv(0xcbf29ce484222325ull, msx.vdp.vram, sizeof msx.vdp.vram);
    h = fnv(0xcbf29ce484222325ull, msx.vdp.reg, 8); h = fnv(h, &msx.vdp.status, 1); h = fnv(h, &msx.vdp.latch, 1); h = fnv(h, &msx.vdp.addr, 2);
    d->h[C_VDP] = h;
    h = fnv(0xcbf29ce484222325ull, msx.psg.reg, 16); h = fnv(h, &msx.psg.sel, 1);
    d->h[C_PSG] = h;
    d->h[C_BANK] = fnv(0xcbf29ce484222325ull, msx.bank, 4);
}
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + (double)t.tv_nsec * 1e-9; }

static void run_to(int engine, int frames, void (*apply)(int), void (*reset_events)(void), Dig *out, Dig *cmp, int *bad_frame, double *secs) {
    rt_set_engine(engine); reset_events(); msx_reset();
    rt_ring_on = engine == RT_RECOMP;
#ifdef RT_TRACE
    rt_trace_mode = engine == RT_RECOMP ? 2 : 1; rt_trace_reset();
#endif
    double t0 = now();
    while ((int)msx.frame < frames) {
        apply((int)msx.frame);
        msx_run_frame();
        int f = (int)msx.frame - 1;
        Dig d; digest(&d);
        if (out) out[f] = d;
        if (cmp && memcmp(&d, &cmp[f], sizeof d)) { *bad_frame = f; break; }
    }
    *secs = now() - t0;
}

static void bytes_diff(const char *name, const uint8_t *a, const uint8_t *b, size_t n, unsigned base) {
    int shown = 0; size_t cnt = 0;
    for (size_t i = 0; i < n; i++) if (a[i] != b[i]) { cnt++; if (shown < 12) { printf("    %s %04zX: interp %02X recomp %02X\n", name, base + i, a[i], b[i]); shown++; } }
    if (cnt) printf("  %s: %zu byte(s) differ\n", name, cnt);
}

int diff_run(int frames, void (*apply)(int), void (*reset_events)(void)) {
    if (!rt_available()) { fprintf(stderr, "--diff needs the recompiled engine (configure with -DPENGUIN_ROM=...)\n"); return 2; }
    Dig *ref = calloc((size_t)frames + 1, sizeof(Dig));
    double ta, tb; int bad = -1;
    run_to(RT_INTERP_BLOCKS, frames, apply, reset_events, ref, NULL, &bad, &ta);
    uint64_t cyc_a = msx.cpu.cycles;
    run_to(RT_RECOMP, frames, apply, reset_events, NULL, ref, &bad, &tb);
    printf("speed: interpreter (block-boundary IRQ mode) %.0f frames/s, recompiled %.0f frames/s\n",
           frames / ta, (bad < 0 ? frames : bad + 1) / tb);
    if (bad >= 0) {
        MSX *snap = malloc(sizeof *snap); memcpy(snap, &msx, sizeof *snap);
        Dig d; digest(&d);
        printf("DIVERGENCE at vblank %d (state after frame %d):\n", bad + 1, bad);
        for (int c = 0; c < C_N; c++) if (d.h[c] != ref[bad].h[c]) printf("  differs: %s\n", cname[c]);
        /* rerun the interpreter to the same vblank for a byte-level comparison */
        double t; int dummy = -1;
        run_to(RT_INTERP_BLOCKS, bad + 1, apply, reset_events, NULL, NULL, &dummy, &t);
        const Z80 *a = &msx.cpu, *b = &snap->cpu;
        printf("  cpu interp: pc=%04X sp=%04X cyc=%llu AF=%04X BC=%04X DE=%04X HL=%04X IX=%04X IY=%04X iff=%d/%d ei=%d R=%02X\n", a->pc, a->sp,
               (unsigned long long)a->cycles, Z_AF(a), Z_BC(a), Z_DE(a), Z_HL(a), a->ix, a->iy, a->iff1, a->iff2, a->ei_pending, a->rr);
        printf("  cpu recomp: pc=%04X sp=%04X cyc=%llu AF=%04X BC=%04X DE=%04X HL=%04X IX=%04X IY=%04X iff=%d/%d ei=%d R=%02X\n", b->pc, b->sp,
               (unsigned long long)b->cycles, Z_AF(b), Z_BC(b), Z_DE(b), Z_HL(b), b->ix, b->iy, b->iff1, b->iff2, b->ei_pending, b->rr);
        bytes_diff("RAM", msx.ram + 0xC000, snap->ram + 0xC000, 0x4000, 0xC000);
        bytes_diff("VRAM", msx.vdp.vram, snap->vdp.vram, sizeof msx.vdp.vram, 0);
        bytes_diff("VDPreg", msx.vdp.reg, snap->vdp.reg, 8, 0);
        bytes_diff("PSGreg", msx.psg.reg, snap->psg.reg, 16, 0);
        bytes_diff("bank", msx.bank, snap->bank, 4, 0);
        printf("last native entries before the divergence (recompiled run, oldest first):\n");
        rt_engine = RT_RECOMP;
        rt_print_ring(stdout, 40);
        rt_report(stdout);
        free(snap); free(ref);
        return 1;
    }
    printf("diff: %d vblanks identical (RAM, VRAM, VDP/PSG regs, banks, CPU incl. R and cycles); final cycles %llu\n", frames, (unsigned long long)cyc_a);
    rt_engine = RT_RECOMP;
    rt_report(stdout);
#ifdef RT_TRACE
    rt_trace_stats(stdout);
#endif
    free(ref);
    return rt_nmiss ? 1 : 0;
}
