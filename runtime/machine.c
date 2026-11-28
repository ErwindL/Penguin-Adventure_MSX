#include "msxrt.h"
#include <stdlib.h>
#include <string.h>

MSX msx;

uint8_t mem_read8(uint16_t a) {
    if (a < 0x4000) return msx.bios[a];
    if (a < 0xC000) {
        uint32_t off = (uint32_t)msx.bank[(a - 0x4000) >> 13] * 0x2000 + (a & 0x1FFF);
        return off < msx.rom_size ? msx.rom[off] : 0xFF;
    }
    return msx.ram[a];
}
void mem_write8(uint16_t a, uint8_t v) {
    if (a >= 0xC000) { msx.ram[a] = v; return; }
    if (a >= 0x6000 && a < 0x8000) msx.bank[(a >> 11) & 3] = (uint8_t)(v & msx.rom_mask);
}
uint8_t msx_snsmat(int row) { return row >= 0 && row < 11 ? (uint8_t)~msx.keys[row] : 0xFF; }

uint8_t io_in(uint16_t port) {
    switch (port & 0xFF) {
    case 0x98: return vdp_read_data();
    case 0x99: return vdp_read_status();
    case 0xA2: return psg_read_reg(msx.psg.sel);
    case 0xA8: return 0;
    case 0xA9: return msx_snsmat(msx.ppi_c & 0x0F);
    case 0xAA: return msx.ppi_c;
    default: return 0xFF;
    }
}
void io_out(uint16_t port, uint8_t v) {
    switch (port & 0xFF) {
    case 0x98: vdp_write_data(v); break;
    case 0x99: vdp_write_ctrl(v); break;
    case 0xA0: msx.psg.sel = v & 15; break;
    case 0xA1: psg_write_reg(msx.psg.sel, v); break;
    case 0xAA: msx.ppi_c = v; break;
    case 0xAB: if (!(v & 0x80)) { int b = (v >> 1) & 7; if (v & 1) msx.ppi_c |= 1 << b; else msx.ppi_c &= ~(1 << b); } break;
    default: break;
    }
}
static uint8_t c_rd(void *u, uint16_t a) { (void)u; return mem_read8(a); }
static void c_wr(void *u, uint16_t a, uint8_t v) { (void)u; mem_write8(a, v); }
static uint8_t c_in(void *u, uint16_t p) { (void)u; return io_in(p); }
static void c_out(void *u, uint16_t p, uint8_t v) { (void)u; io_out(p, v); }
static int c_hook(Z80 *z, uint16_t pc) { (void)z; return bios_hle(pc); }

int msx_load_rom(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint32_t banks = ((uint32_t)n + 0x1FFF) / 0x2000, pow2 = 1;
    while (pow2 < banks) pow2 <<= 1;
    free(msx.rom);
    msx.rom = calloc(pow2, 0x2000); msx.rom_size = pow2 * 0x2000; msx.rom_mask = pow2 - 1;
    memset(msx.rom, 0xFF, msx.rom_size);
    if (fread(msx.rom, 1, (size_t)n, f) != (size_t)n) { fclose(f); return -1; }
    fclose(f);
    return 0;
}

static void do_vblank(void) {
    uint64_t start = msx.next_vblank - MSX_FRAME_CYCLES;
    vdp_render();
    msx.vdp.status |= 0x80;
    msx.cpu.irq = (msx.vdp.reg[1] & 0x20) ? 1 : 0;
    msx.frame++;
    int16_t buf[MSX_AUDIO_PER_FRAME];
    psg_generate(buf, MSX_AUDIO_PER_FRAME, start);
    for (int i = 0; i < MSX_AUDIO_PER_FRAME; i++) { msx.audio[msx.a_wr & (MSX_AUDIO_RING - 1)] = buf[i]; msx.a_wr++; }
}
static void on_event(Z80 *z) {
    while (z->cycles >= msx.next_vblank) { msx.next_vblank += MSX_FRAME_CYCLES; do_vblank(); }
    z->next_event = msx.next_vblank;
}
void msx_sync(void) { if (msx.cpu.cycles >= msx.cpu.next_event) on_event(&msx.cpu); }

int msx_audio_read(int16_t *out, int max) {
    int n = 0;
    while (n < max && msx.a_rd != msx.a_wr) out[n++] = msx.audio[msx.a_rd++ & (MSX_AUDIO_RING - 1)];
    return n;
}

void msx_reset(void) {
    uint8_t *rom = msx.rom; uint32_t rs = msx.rom_size, rm = msx.rom_mask;
    int tr = msx.trace, cs = msx.charset; FILE *lg = msx.log;
    memset(&msx, 0, sizeof msx);
    msx.rom = rom; msx.rom_size = rs; msx.rom_mask = rm; msx.trace = tr; msx.charset = cs; msx.log = lg;
    memset(msx.bios, 0xC9, sizeof msx.bios);
    msx.bios[6] = 0x98; msx.bios[7] = 0x98;
    msx.bios[0x2B] = (uint8_t)msx.charset; msx.bios[0x2C] = 0; msx.bios[0x2D] = 0; msx.bios[0x2E] = 0;
    memset(msx.ram + 0xFD9A, 0xC9, 0x10000 - 0xFD9A);   /* hooks: RET */
    msx.ram[0xFCC1] = 0;                                  /* EXPTBL */
    msx.bank[0] = 0; msx.bank[1] = 1 & msx.rom_mask; msx.bank[2] = 2 & msx.rom_mask; msx.bank[3] = 3 & msx.rom_mask;
    for (int i = 0; i < 16; i++) msx.ram[0xF3DF + i] = 0;
    msx.psg.reg[7] = 0xFF; msx.psg.lfsr = 1;
    Z80 *z = &msx.cpu;
    z80_init(z);
    z->rd = c_rd; z->wr = c_wr; z->in = c_in; z->out = c_out; z->hook = c_hook; z->hook_limit = 0x4000;
    z->event = on_event; z->m1_wait = 1;
    z->sp = 0xF380;
    z->pc = (uint16_t)(mem_read8(0x4002) | mem_read8(0x4003) << 8);   /* cart INIT */
    msx.next_vblank = MSX_FRAME_CYCLES; z->next_event = msx.next_vblank;
    msx.vdp.status = 0;
}

int interp_step(void) { return z80_step(&msx.cpu); }
void interp_run_until(uint64_t c) { z80_run_until(&msx.cpu, c); }

#define SENTINEL 0x0003
void interp_call(uint16_t addr) {
    Z80 *z = &msx.cpu; uint16_t sp0 = z->sp;
    z80_push16(z, SENTINEL); z->pc = addr;
    while (!(z->pc == SENTINEL && z->sp == sp0)) {
        if (z->halted && !z->irq) { /* avoid hanging forever */ z->cycles += 4; msx_sync(); continue; }
        interp_step();
    }
}

void msx_run_frame(void) {
    uint64_t f = msx.frame;
    while (msx.frame == f) interp_step();
}
