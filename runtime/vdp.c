/* TMS9918A */
#include "msxrt.h"
#include <string.h>

static const uint32_t PAL[16] = {
    0x000000, 0x000000, 0x21C842, 0x5EDC78, 0x5455ED, 0x7D76FC, 0xD4524D, 0x42EBF5,
    0xFC5554, 0xFF7978, 0xD4C154, 0xE6CE80, 0x21B03B, 0xC95BBA, 0xCCCCCC, 0xFFFFFF };

#define V msx.vdp
uint32_t vdp_backdrop(void) { return PAL[msx.vdp.reg[7] & 15]; }
static void update_irq(void) { msx.cpu.irq = ((V.status & 0x80) && (V.reg[1] & 0x20)) ? 1 : 0; }

void vdp_write_reg(int r, uint8_t v) { V.reg[r & 7] = v; update_irq(); }
void vdp_set_read_addr(uint16_t a) { V.addr = a & 0x3FFF; V.buf = V.vram[V.addr]; V.addr = (V.addr + 1) & 0x3FFF; V.latch = 0; }
void vdp_set_write_addr(uint16_t a) { V.addr = a & 0x3FFF; V.latch = 0; }
void vdp_write_data(uint8_t v) { V.latch = 0; V.buf = v; V.vram[V.addr] = v; V.addr = (V.addr + 1) & 0x3FFF; }
uint8_t vdp_read_data(void) {
    V.latch = 0; uint8_t r = V.buf; V.buf = V.vram[V.addr]; V.addr = (V.addr + 1) & 0x3FFF; return r;
}
void vdp_write_ctrl(uint8_t v) {
    if (!V.latch) { V.data_latch = v; V.latch = 1; return; }
    V.latch = 0;
    if (v & 0x80) vdp_write_reg(v & 7, V.data_latch);
    else {
        V.addr = (uint16_t)(((v & 0x3F) << 8) | V.data_latch);
        if (!(v & 0x40)) { V.buf = V.vram[V.addr]; V.addr = (V.addr + 1) & 0x3FFF; }
    }
}
uint8_t vdp_read_status(void) {
    uint8_t s = V.status; V.latch = 0;
    V.status &= 0x1F;   /* clears F, 5S, C */
    update_irq();
    return s;
}

/* ---- rendering ---- */
static void render_sprites(uint8_t line_idx[192][256], uint8_t hasidx[192]) { (void)line_idx; (void)hasidx; }

static void draw_sprites(void) {
    uint8_t r1 = V.reg[1];
    int size16 = r1 & 2, mag = r1 & 1;
    int sz = (size16 ? 16 : 8) * (mag ? 2 : 1);
    uint16_t sat = (uint16_t)((V.reg[5] & 0x7F) << 7), spt = (uint16_t)((V.reg[6] & 7) << 11);
    int n = 0;
    for (; n < 32; n++) if (V.vram[sat + n * 4] == 0xD0) break;
    uint8_t fifth = 0; int have5 = 0;
    (void)render_sprites;
    for (int y = 0; y < 192; y++) {
        uint8_t occ[256]; uint8_t drawn[256];
        memset(occ, 0, sizeof occ); memset(drawn, 0, sizeof drawn);
        int count = 0;
        for (int s = 0; s < n; s++) {
            int sy = V.vram[sat + s * 4]; if (sy >= 0xE0) sy -= 256;
            sy += 1;
            int row = y - sy;
            if (row < 0 || row >= sz) continue;
            if (++count > 4) {
                if (!have5 && !(V.status & 0x40)) { have5 = 1; fifth = (uint8_t)s; }
                break;
            }
            int sx = V.vram[sat + s * 4 + 1];
            int pat = V.vram[sat + s * 4 + 2];
            int col = V.vram[sat + s * 4 + 3];
            if (col & 0x80) sx -= 32;
            col &= 15;
            int prow = mag ? row >> 1 : row;
            if (size16) pat &= 0xFC;
            for (int px = 0; px < sz; px++) {
                int pcol = mag ? px >> 1 : px;
                uint8_t b;
                if (size16) {
                    int quad = (pcol >= 8 ? 2 : 0) + (prow >= 8 ? 1 : 0);
                    b = V.vram[spt + (pat + quad) * 8 + (prow & 7)] >> (7 - (pcol & 7));
                } else b = V.vram[spt + pat * 8 + prow] >> (7 - pcol);
                if (!(b & 1)) continue;
                int x = sx + px; if (x < 0 || x > 255) continue;
                if (occ[x]) V.status |= 0x20; else occ[x] = 1;
                if (col && !drawn[x]) { drawn[x] = 1; msx.fb[y][x] = PAL[col]; }
            }
        }
    }
    if (have5) V.status = (uint8_t)((V.status & 0xE0) | 0x40 | fifth);
}

void vdp_render(void) {
    uint8_t r0 = V.reg[0], r1 = V.reg[1];
    uint32_t bd = PAL[V.reg[7] & 15];
    if (!(r1 & 0x40)) {
        for (int y = 0; y < 192; y++) for (int x = 0; x < 256; x++) msx.fb[y][x] = bd;
        return;
    }
    uint16_t nt = (uint16_t)((V.reg[2] & 0x0F) << 10);
    int text = r1 & 0x10, multi = r1 & 0x08, g2 = r0 & 2;
    if (text) {
        uint32_t fg = PAL[V.reg[7] >> 4] , bg = bd; if (!(V.reg[7] >> 4)) fg = PAL[1];
        uint16_t pg = (uint16_t)((V.reg[4] & 7) << 11);
        for (int y = 0; y < 192; y++) {
            for (int x = 0; x < 8; x++) msx.fb[y][x] = msx.fb[y][248 + x] = bg;
            for (int c = 0; c < 40; c++) {
                uint8_t b = V.vram[pg + V.vram[nt + (y >> 3) * 40 + c] * 8 + (y & 7)];
                for (int p = 0; p < 6; p++) msx.fb[y][8 + c * 6 + p] = (b >> (7 - p) & 1) ? fg : bg;
            }
        }
        return;
    }
    for (int y = 0; y < 192; y++) {
        int ty = y >> 3, ly = y & 7;
        for (int tx = 0; tx < 32; tx++) {
            uint8_t name = V.vram[nt + ty * 32 + tx];
            uint8_t b, fgc, bgc;
            if (g2) {
                int idx = ((ty >> 3) << 8 | name);
                uint16_t pmask = (uint16_t)(((V.reg[4] & 3) << 8) | 0xFF), cmask = (uint16_t)(((V.reg[3] & 0x7F) << 3) | 7);
                uint16_t pa = (uint16_t)(((V.reg[4] & 4) << 11) + ((idx & pmask) << 3) + ly);
                uint16_t ca = (uint16_t)(((V.reg[3] & 0x80) << 6) + ((idx & cmask) << 3) + ly);
                b = V.vram[pa & 0x3FFF]; uint8_t c = V.vram[ca & 0x3FFF]; fgc = c >> 4; bgc = c & 15;
            } else if (multi) {
                uint16_t pg = (uint16_t)((V.reg[4] & 7) << 11);
                uint8_t c = V.vram[pg + name * 8 + (ty & 3) * 2 + ((y >> 2) & 1)];
                for (int p = 0; p < 8; p++) { int k = p < 4 ? c >> 4 : c & 15; msx.fb[y][tx * 8 + p] = k ? PAL[k] : bd; }
                continue;
            } else {
                uint16_t pg = (uint16_t)((V.reg[4] & 7) << 11), ct = (uint16_t)(V.reg[3] << 6);
                b = V.vram[pg + name * 8 + ly]; uint8_t c = V.vram[ct + (name >> 3)]; fgc = c >> 4; bgc = c & 15;
            }
            for (int p = 0; p < 8; p++) {
                int k = (b >> (7 - p) & 1) ? fgc : bgc;
                msx.fb[y][tx * 8 + p] = k ? PAL[k] : bd;
            }
        }
    }
    draw_sprites();
}
