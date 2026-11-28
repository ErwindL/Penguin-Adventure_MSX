/* Z80 instruction semantics shared by the interpreter (z80.c) and the recompiled code (tools/recomp).
   Everything here is flag-exact and takes the CPU state; no T-states (callers account for those). */
#ifndef Z80OPS_H
#define Z80OPS_H
#include "z80.h"

#define Z_F_(z) ((z)->r[Z_F])
#define Z_A_(z) ((z)->r[Z_A])
#define SZXY(r) (uint8_t)(((r) & (FL_S | FL_Y | FL_X)) | ((r) ? 0 : FL_Z))
static inline uint8_t z80_par(uint8_t v) { return __builtin_parity(v) ? 0 : FL_PV; }

static inline void z80_alu8(Z80 *z, int op, uint8_t v) {
    uint8_t *pf = &z->r[Z_F], *pa = &z->r[Z_A];
    unsigned a = *pa, r, cy;
    switch (op) {
    case 0: case 1:
        cy = (op == 1) ? (*pf & FL_C) : 0; r = a + v + cy;
        { uint8_t res = (uint8_t)r;
          *pf = SZXY(res) | ((a ^ v ^ res) & FL_H) | (((a ^ res) & (v ^ res) & 0x80) >> 5) | ((r >> 8) & 1);
          *pa = res; }
        break;
    case 2: case 3: case 7:
        cy = (op == 3) ? (*pf & FL_C) : 0; r = a - v - cy;
        { uint8_t res = (uint8_t)r;
          uint8_t f = FL_N | ((a ^ v ^ res) & FL_H) | (((a ^ v) & (a ^ res) & 0x80) >> 5) | ((r >> 8) & 1);
          if (op == 7) f |= (v & (FL_X | FL_Y)) | (res & FL_S) | (res ? 0 : FL_Z);
          else { f |= SZXY(res); *pa = res; }
          *pf = f; }
        break;
    case 4: *pa &= v; *pf = SZXY(*pa) | FL_H | z80_par(*pa); break;
    case 5: *pa ^= v; *pf = SZXY(*pa) | z80_par(*pa); break;
    default: *pa |= v; *pf = SZXY(*pa) | z80_par(*pa); break;
    }
}
static inline uint8_t z80_inc8(Z80 *z, uint8_t v) {
    uint8_t r = v + 1;
    z->r[Z_F] = (z->r[Z_F] & FL_C) | SZXY(r) | ((v & 0xF) == 0xF ? FL_H : 0) | (v == 0x7F ? FL_PV : 0);
    return r;
}
static inline uint8_t z80_dec8(Z80 *z, uint8_t v) {
    uint8_t r = v - 1;
    z->r[Z_F] = (z->r[Z_F] & FL_C) | FL_N | SZXY(r) | ((v & 0xF) == 0 ? FL_H : 0) | (v == 0x80 ? FL_PV : 0);
    return r;
}
static inline uint16_t z80_add16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a + b;
    z->r[Z_F] = (z->r[Z_F] & (FL_S | FL_Z | FL_PV)) | (((a ^ b ^ r) >> 8) & FL_H) | ((r >> 8) & (FL_X | FL_Y)) | ((r >> 16) & 1);
    return (uint16_t)r;
}
static inline uint16_t z80_adc16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a + b + (z->r[Z_F] & FL_C); uint16_t res = (uint16_t)r;
    z->r[Z_F] = ((res >> 8) & (FL_S | FL_X | FL_Y)) | (res ? 0 : FL_Z) | (((a ^ b ^ res) >> 8) & FL_H) |
        ((((a ^ res) & (b ^ res) & 0x8000) >> 13)) | ((r >> 16) & 1);
    return res;
}
static inline uint16_t z80_sbc16(Z80 *z, uint16_t a, uint16_t b) {
    uint32_t r = (uint32_t)a - b - (z->r[Z_F] & FL_C); uint16_t res = (uint16_t)r;
    z->r[Z_F] = FL_N | ((res >> 8) & (FL_S | FL_X | FL_Y)) | (res ? 0 : FL_Z) | (((a ^ b ^ res) >> 8) & FL_H) |
        ((((a ^ b) & (a ^ res) & 0x8000) >> 13)) | ((r >> 16) & 1);
    return res;
}
static inline uint8_t z80_rot(Z80 *z, int y, uint8_t v) {
    uint8_t c, r, f = z->r[Z_F];
    switch (y) {
    case 0: c = v >> 7; r = (uint8_t)(v << 1 | c); break;
    case 1: c = v & 1; r = (uint8_t)(v >> 1 | c << 7); break;
    case 2: c = v >> 7; r = (uint8_t)(v << 1 | (f & FL_C)); break;
    case 3: c = v & 1; r = (uint8_t)(v >> 1 | (f & FL_C) << 7); break;
    case 4: c = v >> 7; r = (uint8_t)(v << 1); break;
    case 5: c = v & 1; r = (uint8_t)(v >> 1 | (v & 0x80)); break;
    case 6: c = v >> 7; r = (uint8_t)(v << 1 | 1); break;
    default: c = v & 1; r = v >> 1; break;
    }
    z->r[Z_F] = SZXY(r) | z80_par(r) | c;
    return r;
}
/* RLCA/RRCA/RLA/RRA (y = 0..3) */
static inline void z80_rota(Z80 *z, int y) {
    uint8_t a = z->r[Z_A], f = z->r[Z_F], c;
    switch (y) {
    case 0: c = a >> 7; a = (uint8_t)(a << 1 | c); break;
    case 1: c = a & 1; a = (uint8_t)(a >> 1 | c << 7); break;
    case 2: c = a >> 7; a = (uint8_t)(a << 1 | (f & FL_C)); break;
    default: c = a & 1; a = (uint8_t)(a >> 1 | (f & FL_C) << 7); break;
    }
    z->r[Z_A] = a; z->r[Z_F] = (f & (FL_S | FL_Z | FL_PV)) | (a & (FL_X | FL_Y)) | c;
}
static inline void z80_daa(Z80 *z) {
    uint8_t a = z->r[Z_A], f = z->r[Z_F], add = 0, c = f & FL_C;
    if ((f & FL_H) || (a & 0xF) > 9) add |= 6;
    if (c || a > 0x99) { add |= 0x60; c = 1; }
    uint8_t h;
    if (f & FL_N) { h = ((f & FL_H) && (a & 0xF) < 6) ? FL_H : 0; a -= add; }
    else { h = (a & 0xF) > 9 ? FL_H : 0; a += add; }
    z->r[Z_A] = a;
    z->r[Z_F] = (f & FL_N) | c | h | SZXY(a) | z80_par(a);
}
static inline void z80_cpl(Z80 *z) {
    uint8_t a = (uint8_t)~z->r[Z_A]; z->r[Z_A] = a;
    z->r[Z_F] = (z->r[Z_F] & (FL_S | FL_Z | FL_PV | FL_C)) | FL_H | FL_N | (a & (FL_X | FL_Y));
}
static inline void z80_scf(Z80 *z) { z->r[Z_F] = (z->r[Z_F] & (FL_S | FL_Z | FL_PV)) | FL_C | (z->r[Z_A] & (FL_X | FL_Y)); }
static inline void z80_ccf(Z80 *z) {
    uint8_t f = z->r[Z_F];
    z->r[Z_F] = (f & (FL_S | FL_Z | FL_PV)) | ((f & FL_C) ? FL_H : FL_C) | (z->r[Z_A] & (FL_X | FL_Y));
}
static inline void z80_neg(Z80 *z) { uint8_t a = z->r[Z_A]; z->r[Z_A] = 0; z80_alu8(z, 2, a); }
static inline int z80_cc(const Z80 *z, int c) {
    uint8_t f = z->r[Z_F];
    switch (c) {
    case 0: return !(f & FL_Z); case 1: return f & FL_Z;
    case 2: return !(f & FL_C); case 3: return f & FL_C;
    case 4: return !(f & FL_PV); case 5: return f & FL_PV;
    case 6: return !(f & FL_S); default: return f & FL_S;
    }
}
/* CB group on a value: x = 0 rotate/shift (y selects), 1 BIT y, 2 RES y, 3 SET y. xy supplies the X/Y flags for BIT.
   Returns the result to write back (for BIT the value itself; the caller must not write it). */
static inline uint8_t z80_cb(Z80 *z, int x, int y, uint8_t v, uint8_t xy) {
    switch (x) {
    case 0: return z80_rot(z, y, v);
    case 1: {
        uint8_t m = v & (1 << y);
        z->r[Z_F] = (z->r[Z_F] & FL_C) | FL_H | (m ? 0 : (FL_Z | FL_PV)) | (m & FL_S) | (xy & (FL_X | FL_Y));
        return v; }
    case 2: return v & ~(1 << y);
    default: return v | (1 << y);
    }
}
static inline void z80_ld_a_ir(Z80 *z, uint8_t v) {   /* LD A,I / LD A,R */
    z->r[Z_A] = v; z->r[Z_F] = (z->r[Z_F] & FL_C) | SZXY(v) | (z->iff2 ? FL_PV : 0);
}
static inline void z80_in_flags(Z80 *z, uint8_t v) { z->r[Z_F] = (z->r[Z_F] & FL_C) | SZXY(v) | z80_par(v); }

/* ED block instructions. y = 4..7 (bit0: decrement, bit1: repeat), zz = 0..3 (LD, CP, IN, OUT).
   Returns 1 when the instruction repeats (the caller re-executes it and charges 21 T-states instead of 16). */
static inline int z80_blockop(Z80 *z, int y, int zz) {
    int dir = (y & 1) ? -1 : 1; int rep = y >= 6;
    uint16_t hl = Z_HL(z), bc, de;
    uint8_t *pf = &z->r[Z_F], a = z->r[Z_A];
    switch (zz) {
    case 0: { /* LDI/LDD/LDIR/LDDR */
        uint8_t v = z->rd(z->ud, hl); de = Z_DE(z); z->wr(z->ud, de, v);
        Z_SET_HL(z, hl + dir); Z_SET_DE(z, de + dir); bc = Z_BC(z) - 1; Z_SET_BC(z, bc);
        uint8_t n = v + a;
        *pf = (*pf & (FL_S | FL_Z | FL_C)) | ((n & 2) ? FL_Y : 0) | (n & FL_X) | (bc ? FL_PV : 0);
        return rep && bc; }
    case 1: { /* CPI/CPD/CPIR/CPDR */
        uint8_t v = z->rd(z->ud, hl); uint8_t r = a - v; bc = Z_BC(z) - 1; Z_SET_BC(z, bc); Z_SET_HL(z, hl + dir);
        uint8_t h = (a ^ v ^ r) & FL_H; uint8_t n = r - (h ? 1 : 0);
        *pf = (*pf & FL_C) | FL_N | h | (r & FL_S) | (r ? 0 : FL_Z) | ((n & 2) ? FL_Y : 0) | (n & FL_X) | (bc ? FL_PV : 0);
        return rep && bc && r; }
    case 2: { /* INI/IND/INIR/INDR */
        uint8_t v = z->in(z->ud, Z_BC(z)); z->wr(z->ud, hl, v); z->r[Z_B]--; Z_SET_HL(z, hl + dir);
        uint8_t b = z->r[Z_B];
        unsigned k = v + ((z->r[Z_C] + dir) & 0xFF);
        *pf = SZXY(b) | ((v & 0x80) ? FL_N : 0) | (k > 255 ? (FL_H | FL_C) : 0) | z80_par((uint8_t)((k & 7) ^ b));
        return rep && b; }
    default: { /* OUTI/OUTD/OTIR/OTDR */
        uint8_t v = z->rd(z->ud, hl); z->r[Z_B]--; z->out(z->ud, Z_BC(z), v); Z_SET_HL(z, hl + dir);
        uint8_t b = z->r[Z_B];
        unsigned k = v + (z->r[Z_L]);
        *pf = SZXY(b) | ((v & 0x80) ? FL_N : 0) | (k > 255 ? (FL_H | FL_C) : 0) | z80_par((uint8_t)((k & 7) ^ b));
        return rep && b; }
    }
}
/* RRD/RLD (ED 67 / ED 6F) on the byte m at (HL); returns the new (HL) byte. */
static inline uint8_t z80_rrd(Z80 *z, uint8_t m) {
    uint8_t a = z->r[Z_A], nm = (uint8_t)(a << 4 | (m >> 4));
    a = (a & 0xF0) | (m & 0x0F); z->r[Z_A] = a; z->r[Z_F] = (z->r[Z_F] & FL_C) | SZXY(a) | z80_par(a);
    return nm;
}
static inline uint8_t z80_rld(Z80 *z, uint8_t m) {
    uint8_t a = z->r[Z_A], nm = (uint8_t)(m << 4 | (a & 0x0F));
    a = (a & 0xF0) | (m >> 4); z->r[Z_A] = a; z->r[Z_F] = (z->r[Z_F] & FL_C) | SZXY(a) | z80_par(a);
    return nm;
}
#endif
