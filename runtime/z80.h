/* Z80 core: state struct and interpreter entry points. Independent of the MSX machine. */
#ifndef Z80_H
#define Z80_H
#include <stdint.h>

/* Register file layout: r[] = B C D E H L F A (same order as the Z80 opcode encoding,
   index 6 is F instead of (HL)). Little-endian host assumed for IX/IY byte access. */
enum { Z_B, Z_C, Z_D, Z_E, Z_H, Z_L, Z_F, Z_A };
enum { FL_C = 0x01, FL_N = 0x02, FL_PV = 0x04, FL_X = 0x08, FL_H = 0x10, FL_Y = 0x20, FL_Z = 0x40, FL_S = 0x80 };

typedef struct Z80 Z80;
struct Z80 {
    uint8_t r[8], r2[8];            /* main and alternate sets */
    uint16_t ix, iy, sp, pc;
    uint8_t i, rr;                  /* I and R registers */
    uint8_t iff1, iff2, im, halted;
    uint8_t ei_pending;             /* interrupts are not accepted right after EI */
    uint8_t irq;                    /* maskable interrupt line (level) */
    uint8_t m1_wait;                /* extra T-states per M1 cycle (MSX: 1) */
    uint8_t blockmode;              /* 1: z80_step neither accepts IRQs nor calls event(); the engine polls at block boundaries */
    uint64_t cycles;                /* T-states executed; recompiled code may add to this too */
    uint64_t next_event;            /* when cycles >= next_event, event() is called */
    void *ud;
    uint8_t (*rd)(void *ud, uint16_t addr);
    void (*wr)(void *ud, uint16_t addr, uint8_t v);
    uint8_t (*in)(void *ud, uint16_t port);
    void (*out)(void *ud, uint16_t port, uint8_t v);
    /* HLE hook: called before fetching when pc < hook_limit; return 1 if it handled the address. */
    int (*hook)(Z80 *z, uint16_t pc);
    uint16_t hook_limit;
    void (*event)(Z80 *z);
};

#define Z_BC(z) ((uint16_t)((z)->r[Z_B] << 8 | (z)->r[Z_C]))
#define Z_DE(z) ((uint16_t)((z)->r[Z_D] << 8 | (z)->r[Z_E]))
#define Z_HL(z) ((uint16_t)((z)->r[Z_H] << 8 | (z)->r[Z_L]))
#define Z_AF(z) ((uint16_t)((z)->r[Z_A] << 8 | (z)->r[Z_F]))
#define Z_SET_BC(z, v) ((z)->r[Z_B] = (v) >> 8, (z)->r[Z_C] = (uint8_t)(v))
#define Z_SET_DE(z, v) ((z)->r[Z_D] = (v) >> 8, (z)->r[Z_E] = (uint8_t)(v))
#define Z_SET_HL(z, v) ((z)->r[Z_H] = (v) >> 8, (z)->r[Z_L] = (uint8_t)(v))
#define Z_SET_AF(z, v) ((z)->r[Z_A] = (v) >> 8, (z)->r[Z_F] = (uint8_t)(v))

void z80_init(Z80 *z);                    /* tables + reset state (callbacks untouched) */
void z80_reset(Z80 *z);
int  z80_step(Z80 *z);                    /* one instruction (or interrupt accept / HLE hook); returns T-states */
void z80_run_until(Z80 *z, uint64_t cycles);
void z80_irq_accept(Z80 *z);              /* take the maskable interrupt now (pushes pc, jumps to 0038h or the IM2 vector) */
void z80_push16(Z80 *z, uint16_t v);
uint16_t z80_pop16(Z80 *z);
#endif
