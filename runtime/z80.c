/* Full Z80 interpreter: documented + common undocumented opcodes (IXH/IXL, SLL, DDCB register copies),
   X/Y flags computed. T-states are the standard Z80 counts (+ z->m1_wait per M1 fetch). */
#include "z80.h"
#include <string.h>

static uint8_t PAR[256];
static int tables_ready;

#define F z->r[Z_F]
#define A z->r[Z_A]
#define SZXY(r) (uint8_t)(((r) & (FL_S | FL_Y | FL_X)) | ((r) ? 0 : FL_Z))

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

void z80_reset(Z80 *z) {
    memset(z->r, 0xFF, 8); memset(z->r2, 0xFF, 8);
    z->ix = z->iy = 0xFFFF; z->sp = 0xFFFF; z->pc = 0;
    z->i = z->rr = 0; z->iff1 = z->iff2 = 0; z->im = 0; z->halted = 0; z->ei_pending = 0;
}
void z80_init(Z80 *z) {
    if (!tables_ready) {
        for (int i = 0; i < 256; i++) { int p = 1; for (int b = 0; b < 8; b++) if (i >> b & 1) p ^= 1; PAR[i] = p ? FL_PV : 0; }
        tables_ready = 1;
    }
    z80_reset(z);
}

/* ---------- ALU ---------- */
static void alu8(Z80 *z, int op, uint8_t v) {
    unsigned a = A, r, cy;
    switch (op) {
    case 0: case 1:
        cy = (op == 1) ? (F & FL_C) : 0; r = a + v + cy;
        { uint8_t res = (uint8_t)r;
          F = SZXY(res) | ((a ^ v ^ res) & FL_H) | (((a ^ res) & (v ^ res) & 0x80) >> 5) | ((r >> 8) & 1);
          A = res; }
        break;
    case 2: case 3: case 7:
        cy = (op == 3) ? (F & FL_C) : 0; r = a - v - cy;
        { uint8_t res = (uint8_t)r;
          F = FL_N | ((a ^ v ^ res) & FL_H) | (((a ^ v) & (a ^ res) & 0x80) >> 5) | ((r >> 8) & 1);
          if (op == 7) F |= (v & (FL_X | FL_Y)) | (res & FL_S) | (res ? 0 : FL_Z);
          else { F |= SZXY(res); A = res; } }
        break;
    case 4: A &= v; F = SZXY(A) | FL_H | PAR[A]; break;
    case 5: A ^= v; F = SZXY(A) | PAR[A]; break;
    case 6: A |= v; F = SZXY(A) | PAR[A]; break;
    }
}
static uint8_t inc8(Z80 *z, uint8_t v) {
    uint8_t r = v + 1;
    F = (F & FL_C) | SZXY(r) | ((v & 0xF) == 0xF ? FL_H : 0) | (v == 0x7F ? FL_PV : 0);
    return r;
}
static uint8_t dec8(Z80 *z, uint8_t v) {
    uint8_t r = v - 1;
    F = (F & FL_C) | FL_N | SZXY(r) | ((v & 0xF) == 0 ? FL_H : 0) | (v == 0x80 ? FL_PV : 0);
    return r;
}
static uint16_t add16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a + b;
    F = (F & (FL_S | FL_Z | FL_PV)) | (((a ^ b ^ r) >> 8) & FL_H) | ((r >> 8) & (FL_X | FL_Y)) | ((r >> 16) & 1);
    return (uint16_t)r;
}
static uint16_t adc16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a + b + (F & FL_C); uint16_t res = (uint16_t)r;
    F = ((res >> 8) & (FL_S | FL_X | FL_Y)) | (res ? 0 : FL_Z) | (((a ^ b ^ res) >> 8) & FL_H) |
        ((((a ^ res) & (b ^ res) & 0x8000) >> 13)) | ((r >> 16) & 1);
    return res;
}
static uint16_t sbc16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a - b - (F & FL_C); uint16_t res = (uint16_t)r;
    F = FL_N | ((res >> 8) & (FL_S | FL_X | FL_Y)) | (res ? 0 : FL_Z) | (((a ^ b ^ res) >> 8) & FL_H) |
        ((((a ^ b) & (a ^ res) & 0x8000) >> 13)) | ((r >> 16) & 1);
    return res;
}
static uint8_t rot(Z80 *z, int y, uint8_t v) {
    uint8_t c, r;
    switch (y) {
    case 0: c = v >> 7; r = (uint8_t)(v << 1 | c); break;
    case 1: c = v & 1; r = (uint8_t)(v >> 1 | c << 7); break;
    case 2: c = v >> 7; r = (uint8_t)(v << 1 | (F & FL_C)); break;
    case 3: c = v & 1; r = (uint8_t)(v >> 1 | (F & FL_C) << 7); break;
    case 4: c = v >> 7; r = (uint8_t)(v << 1); break;
    case 5: c = v & 1; r = (uint8_t)(v >> 1 | (v & 0x80)); break;
    case 6: c = v >> 7; r = (uint8_t)(v << 1 | 1); break;
    default: c = v & 1; r = v >> 1; break;
    }
    F = SZXY(r) | PAR[r] | c;
    return r;
}
static void daa(Z80 *z) {
    uint8_t a = A, add = 0, c = F & FL_C;
    if ((F & FL_H) || (a & 0xF) > 9) add |= 6;
    if (c || a > 0x99) { add |= 0x60; c = 1; }
    uint8_t h;
    if (F & FL_N) { h = ((F & FL_H) && (a & 0xF) < 6) ? FL_H : 0; a -= add; }
    else { h = (a & 0xF) > 9 ? FL_H : 0; a += add; }
    A = a;
    F = (F & FL_N) | c | h | SZXY(a) | PAR[a];
}
static int cc(Z80 *z, int c) {
    switch (c) {
    case 0: return !(F & FL_Z); case 1: return F & FL_Z;
    case 2: return !(F & FL_C); case 3: return F & FL_C;
    case 4: return !(F & FL_PV); case 5: return F & FL_PV;
    case 6: return !(F & FL_S); default: return F & FL_S;
    }
}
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
    uint8_t v, r;
    uint16_t addr = indexed ? addr_pre : Z_HL(z);
    if (indexed || zz == 6) v = RD(z, addr); else v = z->r[zz];
    switch (x) {
    case 0: r = rot(z, y, v); break;
    case 1: {
        uint8_t m = v & (1 << y);
        uint8_t xy = (indexed || zz == 6) ? (uint8_t)(addr >> 8) : v;
        F = (F & FL_C) | FL_H | (m ? 0 : (FL_Z | FL_PV)) | (m & FL_S) | (xy & (FL_X | FL_Y));
        T(indexed ? 20 : (zz == 6 ? 12 : 8));
        return;
    }
    case 2: r = v & ~(1 << y); break;
    default: r = v | (1 << y); break;
    }
    if (indexed) { WR(z, addr, r); if (zz != 6) z->r[zz] = r; T(23); }
    else if (zz == 6) { WR(z, addr, r); T(15); }
    else { z->r[zz] = r; T(8); }
}

/* ---------- ED ---------- */
static void block(Z80 *z, int y, int zz) {
    int dir = (y & 1) ? -1 : 1; int rep = y >= 6;
    uint16_t hl = Z_HL(z), bc, de;
    switch (zz) {
    case 0: { /* LDI/LDD/LDIR/LDDR */
        uint8_t v = RD(z, hl); de = Z_DE(z); WR(z, de, v);
        Z_SET_HL(z, hl + dir); Z_SET_DE(z, de + dir); bc = Z_BC(z) - 1; Z_SET_BC(z, bc);
        uint8_t n = v + A;
        F = (F & (FL_S | FL_Z | FL_C)) | ((n & 2) ? FL_Y : 0) | (n & FL_X) | (bc ? FL_PV : 0);
        if (rep && bc) { z->pc -= 2; T(21); } else T(16);
        break; }
    case 1: { /* CPI/CPD/CPIR/CPDR */
        uint8_t v = RD(z, hl); uint8_t r = A - v; bc = Z_BC(z) - 1; Z_SET_BC(z, bc); Z_SET_HL(z, hl + dir);
        uint8_t h = (A ^ v ^ r) & FL_H; uint8_t n = r - (h ? 1 : 0);
        F = (F & FL_C) | FL_N | h | (r & FL_S) | (r ? 0 : FL_Z) | ((n & 2) ? FL_Y : 0) | (n & FL_X) | (bc ? FL_PV : 0);
        if (rep && bc && r) { z->pc -= 2; T(21); } else T(16);
        break; }
    case 2: { /* INI/IND/INIR/INDR */
        uint8_t v = z->in(z->ud, Z_BC(z)); WR(z, hl, v); z->r[Z_B]--; Z_SET_HL(z, hl + dir);
        uint8_t b = z->r[Z_B];
        unsigned k = v + ((z->r[Z_C] + dir) & 0xFF);
        F = SZXY(b) | ((v & 0x80) ? FL_N : 0) | (k > 255 ? (FL_H | FL_C) : 0) | PAR[(k & 7) ^ b];
        if (rep && b) { z->pc -= 2; T(21); } else T(16);
        break; }
    default: { /* OUTI/OUTD/OTIR/OTDR */
        uint8_t v = RD(z, hl); z->r[Z_B]--; z->out(z->ud, Z_BC(z), v); Z_SET_HL(z, hl + dir);
        uint8_t b = z->r[Z_B];
        unsigned k = v + (z->r[Z_L]);
        F = SZXY(b) | ((v & 0x80) ? FL_N : 0) | (k > 255 ? (FL_H | FL_C) : 0) | PAR[(k & 7) ^ b];
        if (rep && b) { z->pc -= 2; T(21); } else T(16);
        break; }
    }
}
static void op_ed(Z80 *z) {
    uint8_t op = M1(z);
    int x = op >> 6, y = (op >> 3) & 7, zz = op & 7, p = y >> 1, q = y & 1;
    if (x == 2) { if (zz < 4 && y >= 4) block(z, y, zz); else T(8); return; }
    if (x != 1) { T(8); return; }
    switch (zz) {
    case 0: { uint8_t v = z->in(z->ud, Z_BC(z)); F = (F & FL_C) | SZXY(v) | PAR[v]; if (y != 6) z->r[y] = v; T(12); break; }
    case 1: z->out(z->ud, Z_BC(z), y == 6 ? 0 : z->r[y]); T(12); break;
    case 2: { uint16_t hl = Z_HL(z), v = getrp(z, p, NULL); { uint16_t res = q ? adc16(z, hl, v) : sbc16(z, hl, v); Z_SET_HL(z, res); } T(15); break; }
    case 3: { uint16_t nn = FETCH16(z);
        if (q) setrp(z, p, NULL, RD16(z, nn)); else WR16(z, nn, getrp(z, p, NULL));
        T(20); break; }
    case 4: { uint8_t a = A; A = 0; alu8(z, 2, a); T(8); break; }
    case 5: z->pc = z80_pop16(z); z->iff1 = z->iff2; T(14); break;
    case 6: z->im = (y & 3) < 2 ? 0 : ((y & 3) == 2 ? 1 : 2); T(8); break;
    default:
        switch (y) {
        case 0: z->i = A; T(9); break;
        case 1: z->rr = A; T(9); break;
        case 2: A = z->i; F = (F & FL_C) | SZXY(A) | (z->iff2 ? FL_PV : 0); T(9); break;
        case 3: A = z->rr; F = (F & FL_C) | SZXY(A) | (z->iff2 ? FL_PV : 0); T(9); break;
        case 4: { uint8_t m = RD(z, Z_HL(z)); WR(z, Z_HL(z), (uint8_t)(A << 4 | (m >> 4))); /* RRD */
                  uint8_t nm = (uint8_t)(m & 0xF); (void)nm; A = (A & 0xF0) | (m & 0x0F); F = (F & FL_C) | SZXY(A) | PAR[A]; T(18); break; }
        case 5: { uint8_t m = RD(z, Z_HL(z)); WR(z, Z_HL(z), (uint8_t)(m << 4 | (A & 0x0F))); /* RLD */
                  A = (A & 0xF0) | (m >> 4); F = (F & FL_C) | SZXY(A) | PAR[A]; T(18); break; }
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
            default: { int8_t d = (int8_t)FETCH(z); if (cc(z, y - 4)) { z->pc += d; T(12); } else T(7); break; }
            }
            break;
        case 1:
            if (!q) { setrp(z, p, ixy, FETCH16(z)); T(10); }
            else { uint16_t hl = getrp(z, 2, ixy); uint16_t r = add16(z, hl, getrp(z, p, ixy)); setrp(z, 2, ixy, r); T(11); }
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
            if (y == 6) { uint16_t a = ea(z, ixy); uint8_t v = RD(z, a); WR(z, a, zz == 4 ? inc8(z, v) : dec8(z, v)); T(11 + ix8); }
            else { uint8_t *r = reg(z, y, ixy); *r = zz == 4 ? inc8(z, *r) : dec8(z, *r); T(4); }
            break;
        case 6:
            if (y == 6) { uint16_t a = ea(z, ixy); uint8_t n = FETCH(z); WR(z, a, n); T(10 + (ixy ? 5 : 0)); }
            else { *reg(z, y, ixy) = FETCH(z); T(7); }
            break;
        default:
            switch (y) {
            case 0: { uint8_t c = A >> 7; A = (uint8_t)(A << 1 | c); F = (F & (FL_S | FL_Z | FL_PV)) | (A & (FL_X | FL_Y)) | c; break; }
            case 1: { uint8_t c = A & 1; A = (uint8_t)(A >> 1 | c << 7); F = (F & (FL_S | FL_Z | FL_PV)) | (A & (FL_X | FL_Y)) | c; break; }
            case 2: { uint8_t c = A >> 7; A = (uint8_t)(A << 1 | (F & FL_C)); F = (F & (FL_S | FL_Z | FL_PV)) | (A & (FL_X | FL_Y)) | c; break; }
            case 3: { uint8_t c = A & 1; A = (uint8_t)(A >> 1 | (F & FL_C) << 7); F = (F & (FL_S | FL_Z | FL_PV)) | (A & (FL_X | FL_Y)) | c; break; }
            case 4: daa(z); break;
            case 5: A = ~A; F = (F & (FL_S | FL_Z | FL_PV | FL_C)) | FL_H | FL_N | (A & (FL_X | FL_Y)); break;
            case 6: F = (F & (FL_S | FL_Z | FL_PV)) | FL_C | (A & (FL_X | FL_Y)); break;
            default: F = (F & (FL_S | FL_Z | FL_PV)) | ((F & FL_C) ? FL_H : FL_C) | (A & (FL_X | FL_Y)); break;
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
        if (zz == 6) { uint16_t a = ea(z, ixy); alu8(z, y, RD(z, a)); T(7 + ix8); }
        else { alu8(z, y, *reg(z, zz, ixy)); T(4); }
        break;
    default:
        switch (zz) {
        case 0: if (cc(z, y)) { z->pc = z80_pop16(z); T(11); } else T(5); break;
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
        case 2: { uint16_t nn = FETCH16(z); if (cc(z, y)) z->pc = nn; T(10); break; }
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
        case 4: { uint16_t nn = FETCH16(z); if (cc(z, y)) { z80_push16(z, z->pc); z->pc = nn; T(17); } else T(10); break; }
        case 5:
            if (!q) { uint16_t v = p == 3 ? Z_AF(z) : getrp(z, p, ixy); z80_push16(z, v); T(11); }
            else if (p == 0) { uint16_t nn = FETCH16(z); z80_push16(z, z->pc); z->pc = nn; T(17); }
            break;
        case 6: alu8(z, y, FETCH(z)); T(7); break;
        default: z80_push16(z, z->pc); z->pc = (uint16_t)(y * 8); T(11); break;
        }
    }
}

int z80_step(Z80 *z) {
    uint64_t c0 = z->cycles;
    if (z->hook && z->pc < z->hook_limit && !z->halted) {
        if (z->hook(z, z->pc)) goto done;
    }
    {
        int was_ei = z->ei_pending; z->ei_pending = 0;
        if (z->irq && z->iff1 && !was_ei) {
            z->halted = 0; z->iff1 = z->iff2 = 0;
            z->rr = (uint8_t)((z->rr & 0x80) | ((z->rr + 1) & 0x7F));
            if (z->im == 2) { z80_push16(z, z->pc); z->pc = RD16(z, (uint16_t)(z->i << 8 | 0xFF)); T(19); }
            else { z80_push16(z, z->pc); z->pc = 0x38; T(13); }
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
            else if (op == 0xCB) { int8_t d = (int8_t)FETCH(z); op_cb(z, ixy, (uint16_t)(*ixy + d), 1); }
            else op_main(z, op, ixy);
        } else op_main(z, op, NULL);
    }
done:
    if (z->event && z->cycles >= z->next_event) z->event(z);
    return (int)(z->cycles - c0);
}

void z80_run_until(Z80 *z, uint64_t cycles) { while (z->cycles < cycles) z80_step(z); }
