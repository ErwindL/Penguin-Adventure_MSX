/* AY-3-8910, 1.7897725 MHz. Synth ticks every 8 PSG clocks (223722 Hz); tone toggles every period ticks. */
#include "msxrt.h"
#include <math.h>
#include <string.h>

#define P msx.psg
#define TICK_HZ (1789772.5 / 8.0)

static const uint8_t REGMASK[16] = {0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0xFF, 0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF};
static float VOLT[16];

static void env_restart(void) {
    uint8_t s = P.reg[13] & 15;
    P.econt = s & 8; P.eatt = s & 4; P.ealt = s & 2; P.ehold = s & 1;
    P.edir = P.eatt ? 1 : 0; P.estep = P.eatt ? 0 : 15; P.evol = P.estep; P.ecnt = 0;
}
static void apply(int r, uint8_t v) {
    P.reg[r] = v & REGMASK[r];
    if (r == 13) env_restart();
}
void psg_write_reg(int r, uint8_t v) {
    r &= 15;
    if (P.nev < 4096) { P.ev[P.nev].ts = msx.cpu.cycles; P.ev[P.nev].reg = (uint8_t)r; P.ev[P.nev].val = v; P.nev++; }
    else apply(r, v);
}
uint8_t psg_read_reg(int r) {
    r &= 15;
    if (r == 14) {
        int port = (P.reg[15] >> 6) & 1;
        return (uint8_t)(0x40 | (~msx.joy[port] & 0x3F));
    }
    return P.reg[r];
}

static void tick(void) {
    for (int c = 0; c < 3; c++) {
        uint32_t per = (uint32_t)(P.reg[c * 2] | (P.reg[c * 2 + 1] << 8)); if (per < 1) per = 1;
        if (++P.tcnt[c] >= per) { P.tcnt[c] = 0; P.tout[c] ^= 1; }
    }
    uint32_t np = P.reg[6] & 31; if (np < 1) np = 1; np *= 2;
    if (++P.ncnt >= np) {
        P.ncnt = 0;
        uint32_t fb = (P.lfsr ^ (P.lfsr >> 3)) & 1;
        P.lfsr = (P.lfsr >> 1) | (fb << 16);
        P.nout = P.lfsr & 1;
    }
    uint32_t ep = (uint32_t)(P.reg[11] | (P.reg[12] << 8)); if (ep < 1) ep = 1; ep *= 2;
    if (++P.ecnt >= ep) {
        P.ecnt = 0;
        if (P.edir != 2) {
            P.estep += P.edir ? 1 : -1;
            if (P.estep < 0 || P.estep > 15) {
                int end = P.edir ? 15 : 0;
                if (!P.econt) { P.evol = 0; P.edir = 2; }
                else if (P.ehold) { P.evol = P.ealt ? 15 - end : end; P.edir = 2; }
                else { if (P.ealt) P.edir = !P.edir; P.estep = P.edir ? 0 : 15; }
            }
            if (P.edir != 2) P.evol = P.estep;
        }
    }
}
static float mix(void) {
    float o = 0; uint8_t m = P.reg[7];
    for (int c = 0; c < 3; c++) {
        int t = (m >> c & 1) | P.tout[c];
        int n = (m >> (c + 3) & 1) | P.nout;
        if (t & n) { uint8_t v = P.reg[8 + c]; o += VOLT[(v & 16) ? P.evol : (v & 15)]; }
    }
    return o;
}

void psg_generate(int16_t *out, int n, uint64_t start) {
    static int init;
    if (!init) { for (int i = 0; i < 16; i++) VOLT[i] = i ? (float)pow(2.0, (i - 15) / 2.0) : 0; init = 1; }
    int e = 0;
    for (int i = 0; i < n; i++) {
        while (e < P.nev && (P.ev[e].ts - start) * (uint64_t)n / MSX_FRAME_CYCLES <= (uint64_t)i) { apply(P.ev[e].reg, P.ev[e].val); e++; }
        P.tickfrac += TICK_HZ / MSX_AUDIO_HZ;
        int nt = (int)P.tickfrac; P.tickfrac -= nt;
        float acc = 0;
        for (int k = 0; k < nt; k++) { tick(); acc += mix(); }
        acc = nt ? acc / nt : mix();
        out[i] = (int16_t)(acc * 0.3f * 32767.0f / 1.0f);
    }
    for (; e < P.nev; e++) apply(P.ev[e].reg, P.ev[e].val);
    P.nev = 0;
}
