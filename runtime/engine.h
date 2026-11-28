/* Execution engines: the Z80 interpreter and the statically recompiled game code (tools/recomp).
   The recompiled code keeps the whole machine state in msx.cpu / msx.ram (real Z80 stack); native functions
   `void f_BB_AAAA(uint16_t pc)` are registered per (bank, address) of every basic-block leader.
   Control flow rules:
   - CALL: push the return address, rt_enter() the target, continue natively only if pc == return address and
     sp is back; otherwise the native frame returns and the driver loop (rt_run_frame) dispatches z->pc.
   - Every basic block starts with RT_POLL: cycles/vblank events, EI delay, IRQ acceptance. A vblank stop or an
     accepted IRQ unwinds all native frames (state is entirely in msx), the driver then continues at z->pc. */
#ifndef ENGINE_H
#define ENGINE_H
#include "msxrt.h"
#include "z80ops.h"

typedef void (*RtFn)(uint16_t pc);
typedef struct { uint8_t bank; uint16_t pc, entry; RtFn fn; } RtEntry;

enum { RT_INTERP = 0, RT_INTERP_BLOCKS = 1, RT_RECOMP = 2 };

extern RtFn rt_tab[16][0x8000];     /* [bank][pc - 0x4000] -> native code for the block starting there */
extern int rt_engine;
extern int rt_ring_on;

int  rt_register(const RtEntry *e, int n, const uint8_t (*cov)[0x1000], uint32_t rom_len, uint32_t rom_crc);   /* generated code calls this; returns 0 on success, -1 if the loaded ROM is not the one it was generated from */
int  rt_available(void);                     /* a table has been registered */
int  rt_set_engine(int engine);              /* RT_RECOMP / RT_INTERP_BLOCKS need a table; returns 0 on success */
void rt_run_frame(void);                     /* run until the next vblank (blockmode engines) */
int  rt_boundary(uint16_t pc);               /* block-boundary poll: 0 proceed, 1 vblank stop, 2 IRQ accepted */
void rt_slow(void);                          /* one interpreter step at z->pc (BIOS HLE, RAM hooks, coverage misses) */
void rt_note(uint16_t pc);                   /* ring buffer of dispatched native entries (diff diagnostics) */

typedef struct { uint8_t bank; uint16_t pc; uint64_t count; } RtMiss;
extern RtMiss rt_miss[256]; extern int rt_nmiss;
extern uint64_t rt_bios_steps, rt_ram_steps;
void rt_report(FILE *f);                     /* coverage summary */
extern uint8_t (*rt_covmap)[0x8000];         /* non-NULL: RT_POLL records executed block labels, [bank][pc - 0x4000] */
void rt_cov_enable(void);
int  rt_cov_write(const char *path);         /* "# labels N" / "# bank B total N" / "E <bank hex> <pc hex>" lines; 0 on success */
void rt_print_ring(FILE *f, int n);
#ifdef RT_TRACE
extern int rt_trace_mode;   /* 1 record polls, 2 compare against the recording and report the first mismatch */
void rt_trace_reset(void);
void rt_trace_stats(FILE *f);
void rt_trace_rec(uint16_t pc, int slow);
#endif          /* last n dispatched native entries */

static inline void rt_enter(uint16_t pc) {
    Z80 *z = &msx.cpu; z->pc = pc;
    if ((uint32_t)pc - 0x4000u < 0x8000u) {
        RtFn f = rt_tab[msx.bank[(pc - 0x4000u) >> 13]][pc - 0x4000u];
        if (f) { if (__builtin_expect(rt_ring_on, 0)) rt_note(pc); f(pc); return; }
    }
    rt_slow();
}

/* ---- helpers used by generated code ---- */
#ifdef RT_TRACE
void rt_trace_poll(uint16_t pc);
#define RT_TRACE_POLL(P) rt_trace_poll(P)
#else
#define RT_TRACE_POLL(P) ((void)0)
#endif
static inline void rt_cov_hit(uint16_t pc) { rt_covmap[msx.bank[(pc - 0x4000u) >> 13]][pc - 0x4000u] = 1; }
#define RT_POLL(P) do { RT_TRACE_POLL(P); if (__builtin_expect(rt_covmap != 0, 0)) rt_cov_hit(P); if (__builtin_expect(z->cycles >= z->next_event || (z->ei_pending | (z->irq & z->iff1)), 0)) { if (rt_boundary(P)) return; } } while (0)
static inline void rt_push16(Z80 *z, uint16_t v) { z->sp--; mem_write8(z->sp, (uint8_t)(v >> 8)); z->sp--; mem_write8(z->sp, (uint8_t)v); }
static inline uint16_t rt_pop16(Z80 *z) { uint8_t l = mem_read8(z->sp++); uint8_t h = mem_read8(z->sp++); return (uint16_t)(l | h << 8); }
static inline void rt_write16(uint16_t a, uint16_t v) { mem_write8(a, (uint8_t)v); mem_write8((uint16_t)(a + 1), (uint8_t)(v >> 8)); }
/* JR $ / JP $: fast-forward to the first poll at or after next_event (same cycle count as spinning) */
static inline void rt_idle(Z80 *z, unsigned per, uint16_t pc) {
    uint64_t n = (z->next_event > z->cycles && !(z->irq && z->iff1)) ? (z->next_event - z->cycles + per - 1) / per : 1;
#ifdef RT_TRACE
    for (uint64_t i = 1; i < n; i++) { z->cycles += per; z->rr = (uint8_t)((z->rr & 0x80) | ((z->rr + 1) & 0x7F)); rt_trace_poll(pc); }
    z->cycles += per; z->rr = (uint8_t)((z->rr & 0x80) | ((z->rr + 1) & 0x7F));
#else
    (void)pc;
    z->cycles += n * per;
    z->rr = (uint8_t)((z->rr & 0x80) | ((z->rr + n) & 0x7F));   /* one M1 per iteration */
#endif
}
/* RT_CALLW: the call site lives in window W (1..3) with bank B; continue natively only if the callee left that mapping alone */
#define RT_CALLW(T, RET, W, B) do { uint16_t sp0_ = z->sp; rt_push16(z, (RET)); rt_enter(T); if (z->pc != (RET) || z->sp != sp0_ || msx.bank[W] != (B)) return; } while (0)
#define RT_CALL(T, RET) do { uint16_t sp0_ = z->sp; rt_push16(z, (RET)); rt_enter(T); if (z->pc != (RET) || z->sp != sp0_) return; } while (0)
#endif
