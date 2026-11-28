/* Full Z80 interpreter: documented + common undocumented opcodes (IXH/IXL, SLL, DDCB register copies),
   X/Y flags computed. T-states are the standard Z80 counts (+ z->m1_wait per M1 fetch). */
#include "z80.h"
#include "z80ops.h"
#include <string.h>

#define F z->r[Z_F]
#define A z->r[Z_A]

static inline uint8_t RD(Z80 *z, uint16_t a) { return z->rd(z->ud, a); }
static inline void WR(Z80 *z, uint16_t a, uint8_t v) { z->wr(z->ud, a, v); }
static inline uint16_t RD16(Z80 *z, uint16_t a) { uint8_t l = RD(z, a); return (uint16_t)(l | RD(z, (uint16_t)(a + 1)) << 8); }
static inline void WR16(Z80 *z, uint16_t a, uint16_t v) { WR(z, a, (uint8_t)v); WR(z, (uint16_t)(a + 1), v >> 8); }
static inline uint8_t FETCH(Z80 *z) { return RD(z, z->pc++); }
static inline uint16_t FETCH16(Z80 *z) { uint8_t l = FETCH(z); return (uint16_t)(l | FETCH(z) << 8); }
static inline uint8_t M1(Z80 *z) { /* opcode fetch */
    z->rr = (uint8_t)((z->rr & 0x80) | ((z->rr + 1) & 0x7F));
    z->cycles += z->m1_wait;
    return FETCH(z);
}
void z80_push16(Z80 *z, uint16_t v) { z->sp--; WR(z, z->sp, v >> 8); z->sp--; WR(z, z->sp, (uint8_t)v); }
uint16_t z80_pop16(Z80 *z) { uint8_t l = RD(z, z->sp++); uint8_t h = RD(z, z->sp++); return (uint16_t)(l | h << 8); }
#define T(n) (z->cycles += (n))

void z80_irq_accept(Z80 *z) {
    z->halted = 0; z->iff1 = z->iff2 = 0;
    z->rr = (uint8_t)((z->rr & 0x80) | ((z->rr + 1) & 0x7F));
    if (z->im == 2) { z80_push16(z, z->pc); z->pc = RD16(z, (uint16_t)(z->i << 8 | 0xFF)); T(19); }
    else { z80_push16(z, z->pc); z->pc = 0x38; T(13); }
}

void z80_reset(Z80 *z) {
    memset(z->r, 0xFF, 8); memset(z->r2, 0xFF, 8);
    z->ix = z->iy = 0xFFFF; z->sp = 0xFFFF; z->pc = 0;
    z->i = z->rr = 0; z->iff1 = z->iff2 = 0; z->im = 0; z->halted = 0; z->ei_pending = 0;
}
void z80_init(Z80 *z) { z80_reset(z); }

static inline uint8_t *reg(Z80 *z, int i, uint16_t *ixy) {
    if (ixy) { if (i == 4) return (uint8_t *)ixy + 1; if (i == 5) return (uint8_t *)ixy; }
    return &z->r[i];
}
static inline uint16_t getrp(Z80 *z, int p, uint16_t *ixy) {
    switch (p) { case 0: return Z_BC(z); case 1: return Z_DE(z); case 2: return ixy ? *ixy : Z_HL(z); default: return z->sp; }
}
static inline void setrp(Z80 *z, int p, uint16_t *ixy, uint16_t v) {
    switch (p) { case 0: Z_SET_BC(z, v); break; case 1: Z_SET_DE(z, v); break; case 2: if (ixy) *ixy = v; else Z_SET_HL(z, v); break; default: z->sp = v; }
}
static inline uint16_t ea(Z80 *z, uint16_t *ixy) {
    if (ixy) { int8_t d = (int8_t)FETCH(z); return (uint16_t)(*ixy + d); }
    return Z_HL(z);
}

/* ---------- CB ---------- */
static void op_cb(Z80 *z, uint16_t *ixy, uint16_t addr_pre, int indexed) {
    /* indexed: DDCB/FDCB form, displacement already applied in addr_pre; opcode fetched here */
    uint8_t op = indexed ? FETCH(z) : M1(z);
    int x = op >> 6, y = (op >> 3) & 7, zz = op & 7;
    (void)ixy;
    uint16_t addr = indexed ? addr_pre : Z_HL(z);
    int mem = indexed || zz == 6;
    uint8_t v = mem ? RD(z, addr) : z->r[zz];
    uint8_t r = z80_cb(z, x, y, v, mem ? (uint8_t)(addr >> 8) : v);
    if (x == 1) { T(indexed ? 20 : (zz == 6 ? 12 : 8)); return; }
    if (indexed) { WR(z, addr, r); if (zz != 6) z->r[zz] = r; T(23); }
    else if (zz == 6) { WR(z, addr, r); T(15); }
    else { z->r[zz] = r; T(8); }
}

/* ---------- ED ---------- */
static void block(Z80 *z, int y, int zz) {
    if (z80_blockop(z, y, zz)) { z->pc -= 2; T(21); } else T(16);
}
static void op_ed(Z80 *z) {
    uint8_t op = M1(z);
    int x = op >> 6, y = (op >> 3) & 7, zz = op & 7, p = y >> 1, q = y & 1;
    if (x == 2) { if (zz < 4 && y >= 4) block(z, y, zz); else T(8); return; }
    if (x != 1) { T(8); return; }
    switch (zz) {
    case 0: { uint8_t v = z->in(z->ud, Z_BC(z)); z80_in_flags(z, v); if (y != 6) z->r[y] = v; T(12); break; }
    case 1: z->out(z->ud, Z_BC(z), y == 6 ? 0 : z->r[y]); T(12); break;
    case 2: { uint16_t hl = Z_HL(z), v = getrp(z, p, NULL); { uint16_t res = q ? z80_adc16(z, hl, v) : z80_sbc16(z, hl, v); Z_SET_HL(z, res); } T(15); break; }
    case 3: { uint16_t nn = FETCH16(z);
        if (q) setrp(z, p, NULL, RD16(z, nn)); else WR16(z, nn, getrp(z, p, NULL));
        T(20); break; }
    case 4: z80_neg(z); T(8); break;
    case 5: z->pc = z80_pop16(z); z->iff1 = z->iff2; T(14); break;
    case 6: z->im = (y & 3) < 2 ? 0 : ((y & 3) == 2 ? 1 : 2); T(8); break;
    default:
        switch (y) {
        case 0: z->i = A; T(9); break;
        case 1: z->rr = A; T(9); break;
        case 2: z80_ld_a_ir(z, z->i); T(9); break;
        case 3: z80_ld_a_ir(z, z->rr); T(9); break;
        case 4: WR(z, Z_HL(z), z80_rrd(z, RD(z, Z_HL(z)))); T(18); break;
        case 5: WR(z, Z_HL(z), z80_rld(z, RD(z, Z_HL(z)))); T(18); break;
        default: T(8); break;
        }
    }
}

/* ---------- main page ---------- */
static void op_main(Z80 *z, uint8_t op, uint16_t *ixy) {
    int x = op >> 6, y = (op >> 3) & 7, zz = op & 7, p = y >> 1, q = y & 1;
    int ix8 = ixy ? 8 : 0; /* extra T-states for (IX+d) forms */
    switch (x) {
    case 0:
        switch (zz) {
        case 0:
            switch (y) {
            case 0: T(4); break;
            case 1: { uint8_t t = z->r[Z_A]; z->r[Z_A] = z->r2[Z_A]; z->r2[Z_A] = t; t = F; F = z->r2[Z_F]; z->r2[Z_F] = t; T(4); break; }
            case 2: { int8_t d = (int8_t)FETCH(z); if (--z->r[Z_B]) { z->pc += d; T(13); } else T(8); break; }
            case 3: { int8_t d = (int8_t)FETCH(z); z->pc += d; T(12); break; }
            default: { int8_t d = (int8_t)FETCH(z); if (z80_cc(z, y - 4)) { z->pc += d; T(12); } else T(7); break; }
            }
            break;
        case 1:
            if (!q) { setrp(z, p, ixy, FETCH16(z)); T(10); }
            else { uint16_t hl = getrp(z, 2, ixy); uint16_t r = z80_add16(z, hl, getrp(z, p, ixy)); setrp(z, 2, ixy, r); T(11); }
            break;
        case 2:
            switch (p) {
            case 0: if (!q) WR(z, Z_BC(z), A); else A = RD(z, Z_BC(z)); T(7); break;
            case 1: if (!q) WR(z, Z_DE(z), A); else A = RD(z, Z_DE(z)); T(7); break;
            case 2: { uint16_t nn = FETCH16(z); if (!q) WR16(z, nn, getrp(z, 2, ixy)); else setrp(z, 2, ixy, RD16(z, nn)); T(16); break; }
            default: { uint16_t nn = FETCH16(z); if (!q) WR(z, nn, A); else A = RD(z, nn); T(13); break; }
            }
            break;
        case 3: setrp(z, p, ixy, (uint16_t)(getrp(z, p, ixy) + (q ? -1 : 1))); T(6); break;
        case 4: case 5:
            if (y == 6) { uint16_t a = ea(z, ixy); uint8_t v = RD(z, a); WR(z, a, zz == 4 ? z80_inc8(z, v) : z80_dec8(z, v)); T(11 + ix8); }
            else { uint8_t *r = reg(z, y, ixy); *r = zz == 4 ? z80_inc8(z, *r) : z80_dec8(z, *r); T(4); }
            break;
        case 6:
            if (y == 6) { uint16_t a = ea(z, ixy); uint8_t n = FETCH(z); WR(z, a, n); T(10 + (ixy ? 5 : 0)); }
            else { *reg(z, y, ixy) = FETCH(z); T(7); }
            break;
        default:
            switch (y) {
            case 0: case 1: case 2: case 3: z80_rota(z, y); break;
            case 4: z80_daa(z); break;
            case 5: z80_cpl(z); break;
            case 6: z80_scf(z); break;
            default: z80_ccf(z); break;
            }
            T(4);
        }
        break;
    case 1:
        if (op == 0x76) { z->halted = 1; T(4); break; }
        if (zz == 6) { uint16_t a = ea(z, ixy); z->r[y] = RD(z, a); T(7 + ix8); }
        else if (y == 6) { uint16_t a = ea(z, ixy); WR(z, a, z->r[zz]); T(7 + ix8); }
        else { *reg(z, y, ixy) = *reg(z, zz, ixy); T(4); }
        break;
    case 2:
        if (zz == 6) { uint16_t a = ea(z, ixy); z80_alu8(z, y, RD(z, a)); T(7 + ix8); }
        else { z80_alu8(z, y, *reg(z, zz, ixy)); T(4); }
        break;
    default:
        switch (zz) {
        case 0: if (z80_cc(z, y)) { z->pc = z80_pop16(z); T(11); } else T(5); break;
        case 1:
            if (!q) {
                uint16_t v = z80_pop16(z);
                if (p == 3) Z_SET_AF(z, v); else setrp(z, p, ixy, v);
                T(10);
            } else switch (p) {
                case 0: z->pc = z80_pop16(z); T(10); break;
                case 1: for (int i = 0; i < 6; i++) { uint8_t t = z->r[i]; z->r[i] = z->r2[i]; z->r2[i] = t; } T(4); break;
                case 2: z->pc = getrp(z, 2, ixy); T(4); break;
                default: z->sp = getrp(z, 2, ixy); T(6); break;
            }
            break;
        case 2: { uint16_t nn = FETCH16(z); if (z80_cc(z, y)) z->pc = nn; T(10); break; }
        case 3:
            switch (y) {
            case 0: z->pc = FETCH16(z); T(10); break;
            case 1: break; /* CB handled by caller */
            case 2: { uint8_t n = FETCH(z); z->out(z->ud, (uint16_t)(A << 8 | n), A); T(11); break; }
            case 3: { uint8_t n = FETCH(z); A = z->in(z->ud, (uint16_t)(A << 8 | n)); T(11); break; }
            case 4: { uint16_t t = RD16(z, z->sp); WR16(z, z->sp, getrp(z, 2, ixy)); setrp(z, 2, ixy, t); T(19); break; }
            case 5: { uint16_t d = Z_DE(z), h = Z_HL(z); Z_SET_DE(z, h); Z_SET_HL(z, d); T(4); break; }
            case 6: z->iff1 = z->iff2 = 0; T(4); break;
            default: z->iff1 = z->iff2 = 1; z->ei_pending = 1; T(4); break;
            }
            break;
        case 4: { uint16_t nn = FETCH16(z); if (z80_cc(z, y)) { z80_push16(z, z->pc); z->pc = nn; T(17); } else T(10); break; }
        case 5:
            if (!q) { uint16_t v = p == 3 ? Z_AF(z) : getrp(z, p, ixy); z80_push16(z, v); T(11); }
            else if (p == 0) { uint16_t nn = FETCH16(z); z80_push16(z, z->pc); z->pc = nn; T(17); }
            break;
        case 6: z80_alu8(z, y, FETCH(z)); T(7); break;
        default: z80_push16(z, z->pc); z->pc = (uint16_t)(y * 8); T(11); break;
        }
    }
}

int z80_step(Z80 *z) {
    uint64_t c0 = z->cycles;
    if (z->hook && z->pc < z->hook_limit && !z->halted) {
        if (z->hook(z, z->pc)) goto done;
    }
    if (!z->blockmode) {
        int was_ei = z->ei_pending; z->ei_pending = 0;
        if (z->irq && z->iff1 && !was_ei) {
            z80_irq_accept(z);
            goto done;
        }
    }
    if (z->halted) { z->rr = (uint8_t)((z->rr & 0x80) | ((z->rr + 1) & 0x7F)); T(4); goto done; }
    {
        uint8_t op = M1(z);
        if (op == 0xCB) op_cb(z, NULL, 0, 0);
        else if (op == 0xED) op_ed(z);
        else if (op == 0xDD || op == 0xFD) {
            uint16_t *ixy = op == 0xDD ? &z->ix : &z->iy;
            T(4);
            for (;;) {
                op = M1(z);
                if (op == 0xDD) { ixy = &z->ix; T(4); continue; }
                if (op == 0xFD) { ixy = &z->iy; T(4); continue; }
                break;
            }
            if (op == 0xED) op_ed(z);
            else if (op == 0xCB) { z->cycles -= 4; /* the last prefix is part of the 23/20 T-states of DD/FD CB */ int8_t d = (int8_t)FETCH(z); op_cb(z, ixy, (uint16_t)(*ixy + d), 1); }
            else op_main(z, op, ixy);
        } else op_main(z, op, NULL);
    }
done:
    if (!z->blockmode && z->event && z->cycles >= z->next_event) z->event(z);
    return (int)(z->cycles - c0);
}

void z80_run_until(Z80 *z, uint64_t cycles) { while (z->cycles < cycles) z80_step(z); }
