/* BIOS high-level emulation: page 0 entry points handled in C, followed by RET. */
#include "msxrt.h"
#include <string.h>

#define RA z->r[Z_A]
#define RF z->r[Z_F]

static void ret(Z80 *z) { z->pc = z80_pop16(z); z->cycles += 10; }

static void keyint(Z80 *z) {
    Z80 s = *z;  /* BIOS pushes all registers, pops them at the end */
    interp_call(0xFD9A);                       /* CALL H.KEYI */
    uint8_t st = vdp_read_status();            /* IN A,(99h) */
    if (st & 0x80) {
        interp_call(0xFD9F);                   /* CALL H.TIMI */
        uint16_t j = (uint16_t)(msx.ram[0xFC9E] | msx.ram[0xFC9F] << 8); j++;
        msx.ram[0xFC9E] = (uint8_t)j; msx.ram[0xFC9F] = j >> 8;
    }
    memcpy(z->r, s.r, 8); memcpy(z->r2, s.r2, 8);
    z->ix = s.ix; z->iy = s.iy; z->i = s.i; z->sp = s.sp;
    z->pc = z80_pop16(z);                      /* EI; RETI */
    z->iff1 = z->iff2 = 1; z->ei_pending = 1;
    z->cycles += 100;
}

static int joydir(int m) {
    static const int t[16] = {0, 1, 5, 0, 7, 8, 6, 7, 3, 2, 4, 3, 0, 1, 5, 0};
    return t[m & 15];
}

int bios_hle(uint16_t addr) {
    Z80 *z = &msx.cpu;
    msx.bios_calls++;
    if (msx.trace && msx.log) fprintf(msx.log, "BIOS %04X AF=%04X BC=%04X DE=%04X HL=%04X\n", addr, Z_AF(z), Z_BC(z), Z_DE(z), Z_HL(z));
    switch (addr) {
    case 0x0038: keyint(z); return 1;
    case 0x0020: { /* DCOMPR */
        uint16_t hl = Z_HL(z), de = Z_DE(z);
        RF = (uint8_t)((RF & (FL_C ^ 0xFF)) | FL_N);
        RF = (uint8_t)(FL_N | (hl == de ? FL_Z : 0) | (hl < de ? FL_C : 0)); break; }
    case 0x0024: break;                                   /* ENASLT */
    case 0x0047: { uint8_t r = z->r[Z_C] & 7, v = z->r[Z_B]; vdp_write_reg(r, v); msx.ram[0xF3DF + r] = v; break; }
    case 0x004A: vdp_set_read_addr(Z_HL(z)); RA = vdp_read_data(); break;
    case 0x004D: vdp_set_write_addr(Z_HL(z)); vdp_write_data(RA); break;
    case 0x0050: vdp_set_read_addr(Z_HL(z)); break;
    case 0x0053: vdp_set_write_addr(Z_HL(z)); break;
    case 0x0056: { /* FILVRM */
        uint16_t bc = Z_BC(z); vdp_set_write_addr(Z_HL(z));
        for (uint32_t n = bc ? bc : 0x10000; n; n--) vdp_write_data(RA);
        Z_SET_BC(z, 0); break; }
    case 0x0059: { /* LDIRMV */
        uint16_t bc = Z_BC(z), de = Z_DE(z); vdp_set_read_addr(Z_HL(z));
        for (uint32_t n = bc ? bc : 0x10000; n; n--) mem_write8(de++, vdp_read_data());
        break; }
    case 0x005C: { /* LDIRVM */
        uint16_t bc = Z_BC(z), hl = Z_HL(z); vdp_set_write_addr(Z_DE(z));
        for (uint32_t n = bc ? bc : 0x10000; n; n--) vdp_write_data(mem_read8(hl++));
        break; }
    case 0x0093: psg_write_reg(RA & 15, z->r[Z_E]); break;
    case 0x0096: RA = psg_read_reg(RA & 15); break;
    case 0x0138: RA = 0; break;                           /* RSLREG */
    case 0x013E: RA = vdp_read_status(); break;           /* RDVDP */
    case 0x0141: RA = msx_snsmat(RA); break;              /* SNSMAT */
    case 0x00D5: { /* GTSTCK */
        uint8_t k, a = RA;
        if (a == 0) { uint8_t r = msx.keys[8]; k = (uint8_t)(((r >> 5) & 1) | ((r >> 6) & 1) << 1 | ((r >> 4) & 1) << 2 | ((r >> 7) & 1) << 3); }
        else k = a <= 2 ? (uint8_t)(msx.joy[a - 1] & 15) : 0;
        RA = (uint8_t)joydir(k); break; }
    case 0x00D8: { /* GTTRIG */
        uint8_t a = RA, p = 0;
        if (a == 0) p = msx.keys[8] & 1;
        else if (a <= 2) p = (msx.joy[a - 1] >> 4) & 1;
        else if (a <= 4) p = (msx.joy[a - 3] >> 5) & 1;
        RA = p ? 0xFF : 0; break; }
    default: {
        int idx = addr >> 3;
        if (!(msx.seen_bios[idx >> 3] & (1 << (idx & 7)))) {
            msx.seen_bios[idx >> 3] |= (uint8_t)(1 << (idx & 7));
            msx.unknown_bios++;
            if (msx.log) fprintf(msx.log, "UNKNOWN BIOS/page0 address %04X (RET)\n", addr);
        }
        break; }
    }
    ret(z);
    return 1;
}
