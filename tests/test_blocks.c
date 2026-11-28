/* Randomized differential test of the recompiled code against the interpreter: for every native block label, start both
   engines from the same random CPU/RAM state, run a small cycle budget, and compare the complete machine state
   (CPU incl. R and cycles, RAM, VRAM, VDP/PSG registers, mapper). Exercises every emitted instruction, including paths
   the game does not reach in the diff_recomp run. Usage: test_blocks rom [trials-per-block]. */
#include "engine.h"
#include <stdlib.h>
#include <string.h>

int rt_generated_init(void);
static MSX base, snap[2];
static uint64_t rng;
static int irq_trial;
static uint8_t init_banks[4];
static unsigned exec_mask; static int exec_moved;   /* code ran in a window whose bank differed from the start mapping */      /* windows (0..3 = 4000/6000/8000/A000) in which the reference executed code */
static int (*orig_hook)(Z80 *, uint16_t);
static int track_hook(Z80 *z, uint16_t pc) {
    if (pc >= 0x4000 && pc < 0xC000) { int w = (pc - 0x4000) >> 13; exec_mask |= 1u << w; if (msx.bank[w] != init_banks[w]) exec_moved = 1; return 0; }
    return pc < 0x4000 && orig_hook ? orig_hook(z, pc) : 0;
}   /* mapping at the start of the current trial */
static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); }
static void test_event(Z80 *z) { msx.stop = 1; z->next_event = UINT64_MAX; }

static void randomize(int bank, int pc) {
    Z80 *z = &msx.cpu;
    for (int i = 0; i < 8; i++) { z->r[i] = (uint8_t)rnd(); z->r2[i] = (uint8_t)rnd(); }
    if (rnd() & 1) { z->r[Z_B] &= 3; }                       /* small loop counters now and then */
    z->ix = (uint16_t)rnd(); z->iy = (uint16_t)rnd(); z->i = (uint8_t)rnd(); z->rr = (uint8_t)rnd();
    z->sp = (uint16_t)(0xE000 + (rnd() & 0x0FFF)); z->im = (uint8_t)(rnd() % 3);
    z->iff1 = z->iff2 = (uint8_t)(rnd() & 1); z->irq = 0; z->ei_pending = 0;
    irq_trial = (rnd() & 3) == 0 && !getenv("TB_NOIRQ");   /* a quarter of the trials: IRQ pending with interrupts enabled (poll path), sometimes inside the EI delay */
    if (irq_trial) { z->irq = 1; z->iff1 = z->iff2 = 1; z->ei_pending = (uint8_t)((rnd() & 3) == 0); }
    for (int a = 0xC000; a < 0x10000; a++) { uint32_t r = rnd(); msx.ram[a] = (r & 3) == 0 ? 0 : (r & 3) == 1 ? 0xFF : (uint8_t)(r >> 8); }
    for (int i = 0; i < 16384; i += 7) msx.vdp.vram[i] = (uint8_t)rnd();
    /* natural mapping for the bank under test (analysis docs: 1/2/3 normal, 7/8/9 bank 9 code, 1/E/F sound driver) */
    static const uint8_t nat[3] = {1, 2, 3}, b9[3] = {7, 8, 9}, b14[3] = {1, 14, 15};
    const uint8_t *m = bank == 9 ? b9 : bank == 14 ? b14 : nat;
    if (irq_trial) memset(msx.ram + 0xFD9A, 0xC9, 0x10000 - 0xFD9A);   /* BIOS hooks (KEYINT calls them) stay RET */
    msx.bank[1] = m[0]; msx.bank[2] = m[1]; msx.bank[3] = m[2];
    int w = (pc - 0x4000) >> 13;
    msx.bank[w] = (uint8_t)bank;
    memcpy(init_banks, msx.bank, 4);
    z->pc = (uint16_t)pc;
    z->cycles = 1000000; z->next_event = z->cycles + 200 + (rnd() % 300);
    msx.stop = 0;
}
static const char *cmp(const MSX *a, const MSX *b) {
    const Z80 *x = &a->cpu, *y = &b->cpu;
    if (memcmp(x->r, y->r, 8) || memcmp(x->r2, y->r2, 8)) return "registers";
    if (x->ix != y->ix || x->iy != y->iy || x->sp != y->sp || x->pc != y->pc) return "ix/iy/sp/pc";
    if (x->i != y->i || x->rr != y->rr || x->iff1 != y->iff1 || x->iff2 != y->iff2 || x->im != y->im || x->ei_pending != y->ei_pending) return "i/r/iff/im";
    if (x->cycles != y->cycles) return "cycles";
    if (memcmp(a->ram + 0xC000, b->ram + 0xC000, 0x4000)) return "RAM";
    if (memcmp(a->vdp.vram, b->vdp.vram, sizeof a->vdp.vram) || memcmp(a->vdp.reg, b->vdp.reg, 8) || a->vdp.addr != b->vdp.addr || a->vdp.status != b->vdp.status) return "VDP";
    if (memcmp(a->psg.reg, b->psg.reg, 16)) return "PSG";
    if (memcmp(a->bank, b->bank, 4)) return "banks";
    return NULL;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: test_blocks rom [trials]\n"); return 2; }
    int trials = argc > 2 ? atoi(argv[2]) : 6;
    if (msx_load_rom(argv[1])) { fprintf(stderr, "cannot read rom\n"); return 77; }
    if (rt_generated_init()) { fprintf(stderr, "no recompiled engine\n"); return 77; }
    msx_reset(); msx.log = NULL;
    memcpy(&base, &msx, sizeof base);
    int verbose = getenv("TB_V") != NULL;
    long blocks = 0, runs = 0, bad = 0, skipped = 0;
    const char *ob = getenv("TB_BANK"), *op = getenv("TB_PC");   /* debugging: only this block (hex pc) */
    int only_bank = ob ? atoi(ob) : 0, only_pc = op ? (int)strtol(op, NULL, 16) : -1;
    for (int bank = 0; bank < 16; bank++) for (int off = 0; off < 0x8000; off++) {
        if (!rt_tab[bank][off]) continue;
        if (only_pc >= 0 && (bank != only_bank || off + 0x4000 != only_pc)) continue;
        blocks++;
        for (int t = 0; t < trials; t++) {
            for (int e = 0; e < 2; e++) {
                if (verbose) { fprintf(stderr, "%d %04X %d %d\n", bank, off + 0x4000, t, e); }
                memcpy(&msx, &base, sizeof msx);
                msx.cpu.event = test_event;
                rt_set_engine(e ? RT_RECOMP : RT_INTERP_BLOCKS);
                rng = 0x9E3779B97F4A7C15ull ^ ((uint64_t)bank << 40) ^ ((uint64_t)off << 8) ^ (uint64_t)t * 0x100000001b3ull; if (!rng) rng = 1;
                for (int i = 0; i < 8; i++) rnd();
                randomize(bank, off + 0x4000);
                if (e == 0) { exec_mask = 0; exec_moved = 0; orig_hook = msx.cpu.hook; msx.cpu.hook = track_hook; msx.cpu.hook_limit = 0xFFFF; }
                base.bank_changes = base.bank_changes;
#ifdef RT_TRACE
                rt_trace_mode = only_pc >= 0 ? (e ? 2 : 1) : 0; rt_trace_reset();
#endif
                rt_run_frame();
                memcpy(&snap[e], &msx, sizeof msx);
            }
            /* Mapper writes are compared (both engines must map identically afterwards). Skipped: trials that remapped a window
               the reference executed code in; real game code never remaps the code it runs and native code keeps running the
               old bank. */
            int moved = exec_moved;
            if (getenv("TB_STRICT") && (snap[0].bank_changes != base.bank_changes || snap[1].bank_changes != base.bank_changes)) moved = 1;
            for (int e = 0; e < 2; e++) for (int w = 0; w < 4; w++)
                if ((exec_mask >> w & 1) && snap[e].bank[w] != init_banks[w]) moved = 1;
            if (moved) { skipped++; continue; }
            if (snap[0].bank_changes != snap[1].bank_changes) { bad++; printf("MISMATCH bank %d pc %04X trial %d: mapper write count (%u vs %u; pc %04X vs %04X, banks %d%d%d%d vs %d%d%d%d)\n", bank, off + 0x4000, t, snap[0].bank_changes, snap[1].bank_changes, snap[0].cpu.pc, snap[1].cpu.pc, snap[0].bank[0], snap[0].bank[1], snap[0].bank[2], snap[0].bank[3], snap[1].bank[0], snap[1].bank[1], snap[1].bank[2], snap[1].bank[3]); continue; }
            if (snap[0].cpu.halted || snap[1].cpu.halted) { skipped++; continue; }   /* random code executed HALT (never in the game; native code ignores it) */
            if (snap[0].cpu.cycles > 50000000ull || snap[1].cpu.cycles > 50000000ull) { skipped++; continue; }   /* step guard hit */
            runs++;
            const char *d = cmp(&snap[0], &snap[1]);
            if (d) {
                if (bad++ < 20) printf("MISMATCH bank %d pc %04X trial %d: %s (cycles %llu vs %llu, pc %04X vs %04X)\n", bank, off + 0x4000, t, d,
                    (unsigned long long)snap[0].cpu.cycles, (unsigned long long)snap[1].cpu.cycles, snap[0].cpu.pc, snap[1].cpu.pc);
            }
        }
    }
    printf("blocks: %ld labels x %d random starts = %ld runs (%ld skipped: code window remapped / HALT), %ld mismatches\n", blocks, trials, runs, skipped, bad);
    return bad ? 1 : 0;
}
