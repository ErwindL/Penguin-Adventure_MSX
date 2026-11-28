/* Focused unit tests for Z80 flags and instruction behaviour. */
#include "z80.h"
#include <stdio.h>
#include <string.h>

static uint8_t mem[65536]; static uint8_t last_out;
static uint8_t rd(void *u, uint16_t a) { (void)u; return mem[a]; }
static void wr(void *u, uint16_t a, uint8_t v) { (void)u; mem[a] = v; }
static uint8_t in(void *u, uint16_t p) { (void)u; (void)p; return 0x80; }
static void out(void *u, uint16_t p, uint8_t v) { (void)u; (void)p; last_out = v; }
static Z80 z; static int fails, total;

static void run(const uint8_t *code, int n, int insns) {
    memset(mem + 0x100, 0, 0x100); memcpy(mem + 0x100, code, (size_t)n);
    z.pc = 0x100; z.sp = 0xF000;
    for (int i = 0; i < insns; i++) z80_step(&z);
}
static void chk(const char *name, long got, long want) {
    total++;
    if (got != want) { fails++; printf("FAIL %s: got %lX want %lX\n", name, got, want); }
}
#define A z.r[Z_A]
#define F z.r[Z_F]
#define FMASK 0xD7   /* S Z H PV N C (X/Y checked separately where relevant) */
#define SETUP(a, f) do { z80_init(&z); z.rd = rd; z.wr = wr; z.in = in; z.out = out; A = (a); F = (f); z.cycles = 0; } while (0)

int main(void) {
    /* ADD */
    SETUP(0x7F, 0); run((uint8_t[]){0xC6, 0x01}, 2, 1); chk("add 7F+1 A", A, 0x80); chk("add 7F+1 F", F & FMASK, 0x94); /* S H PV */
    SETUP(0xFF, 0); run((uint8_t[]){0xC6, 0x01}, 2, 1); chk("add FF+1 A", A, 0); chk("add FF+1 F", F & FMASK, 0x51); /* Z H C */
    /* ADC */
    SETUP(0x0F, FL_C); run((uint8_t[]){0xCE, 0x00}, 2, 1); chk("adc A", A, 0x10); chk("adc F", F & FMASK, 0x10);
    SETUP(0x80, FL_C); run((uint8_t[]){0xCE, 0x7F}, 2, 1); chk("adc 80+7F+1 A", A, 0); chk("adc F", F & FMASK, 0x51);
    /* SUB / CP / SBC */
    SETUP(0x80, 0); run((uint8_t[]){0xD6, 0x01}, 2, 1); chk("sub A", A, 0x7F); chk("sub F", F & FMASK, 0x16); /* H PV N */
    SETUP(0x00, 0); run((uint8_t[]){0xD6, 0x01}, 2, 1); chk("sub 0-1 A", A, 0xFF); chk("sub 0-1 F", F & FMASK, 0x93); /* S H N C */
    SETUP(0x40, 0); run((uint8_t[]){0xFE, 0x40}, 2, 1); chk("cp eq A", A, 0x40); chk("cp eq F", F & FMASK, 0x42);
    SETUP(0x10, FL_C); run((uint8_t[]){0xDE, 0x0F}, 2, 1); chk("sbc A", A, 0x00); chk("sbc F", F & FMASK, 0x52);
    /* logic */
    SETUP(0xF0, 0xFF); run((uint8_t[]){0xE6, 0x0F}, 2, 1); chk("and A", A, 0); chk("and F", F & FMASK, 0x54);
    SETUP(0xFF, 0xFF); run((uint8_t[]){0xEE, 0x0F}, 2, 1); chk("xor A", A, 0xF0); chk("xor F", F & FMASK, 0x84);
    SETUP(0x00, 0xFF); run((uint8_t[]){0xF6, 0x00}, 2, 1); chk("or F", F & FMASK, 0x44);
    /* INC / DEC keep C */
    SETUP(0, FL_C); z.r[Z_B] = 0x7F; run((uint8_t[]){0x04}, 1, 1); chk("inc B", z.r[Z_B], 0x80); chk("inc F", F & FMASK, 0x95);
    SETUP(0, 0); z.r[Z_B] = 0x80; run((uint8_t[]){0x05}, 1, 1); chk("dec B", z.r[Z_B], 0x7F); chk("dec F", F & FMASK, 0x16);
    SETUP(0, 0); z.r[Z_B] = 0xFF; run((uint8_t[]){0x04}, 1, 1); chk("inc FF F", F & FMASK, 0x50);
    /* DAA */
    SETUP(0x15, 0); run((uint8_t[]){0xC6, 0x27, 0x27}, 3, 2); chk("daa 15+27", A, 0x42);
    SETUP(0x99, 0); run((uint8_t[]){0xC6, 0x01, 0x27}, 3, 2); chk("daa 99+1 A", A, 0x00); chk("daa 99+1 F", F & FMASK, 0x55);
    SETUP(0x42, 0); run((uint8_t[]){0xD6, 0x15, 0x27}, 3, 2); chk("daa 42-15", A, 0x27);
    /* NEG */
    SETUP(0x80, 0); run((uint8_t[]){0xED, 0x44}, 2, 1); chk("neg 80 A", A, 0x80); chk("neg 80 F", F & FMASK, 0x87);
    SETUP(0x01, 0); run((uint8_t[]){0xED, 0x44}, 2, 1); chk("neg 01 A", A, 0xFF); chk("neg 01 F", F & FMASK, 0x93);
    /* rotates */
    SETUP(0x81, 0); run((uint8_t[]){0x07}, 1, 1); chk("rlca A", A, 0x03); chk("rlca C", F & 1, 1);
    SETUP(0x01, 0); z.r[Z_B] = 0x81; run((uint8_t[]){0xCB, 0x00}, 2, 1); chk("rlc b", z.r[Z_B], 0x03); chk("rlc F", F & FMASK, 0x05);
    SETUP(0, FL_C); z.r[Z_B] = 0x00; run((uint8_t[]){0xCB, 0x18}, 2, 1); chk("rr b", z.r[Z_B], 0x80); chk("rr F", F & FMASK, 0x80);
    SETUP(0, 0); z.r[Z_B] = 0x81; run((uint8_t[]){0xCB, 0x28}, 2, 1); chk("sra b", z.r[Z_B], 0xC0); chk("sra F", F & FMASK, 0x85);
    SETUP(0, 0); z.r[Z_B] = 0x81; run((uint8_t[]){0xCB, 0x38}, 2, 1); chk("srl b", z.r[Z_B], 0x40); chk("srl C", F & 1, 1);
    /* BIT / SET / RES */
    SETUP(0, FL_C); z.r[Z_B] = 0x80; run((uint8_t[]){0xCB, 0x78}, 2, 1); chk("bit 7 F", F & FMASK, 0x91);
    SETUP(0, 0); z.r[Z_B] = 0x00; run((uint8_t[]){0xCB, 0x40}, 2, 1); chk("bit 0 F", F & FMASK, 0x54);
    SETUP(0, 0); z.r[Z_B] = 0; run((uint8_t[]){0xCB, 0xC0, 0xCB, 0x80}, 4, 1); chk("set 0,b", z.r[Z_B], 1);
    /* ADD HL / ADC HL / SBC HL */
    SETUP(0, FL_Z); Z_SET_HL(&z, 0x0FFF); Z_SET_BC(&z, 1); run((uint8_t[]){0x09}, 1, 1); chk("add hl", Z_HL(&z), 0x1000); chk("add hl F", F & FMASK, 0x50);
    SETUP(0, 0); Z_SET_HL(&z, 0x8000); Z_SET_BC(&z, 0x8000); run((uint8_t[]){0xED, 0x4A}, 2, 1); chk("adc hl", Z_HL(&z), 0); chk("adc hl F", F & FMASK, 0x45);
    SETUP(0, 0); Z_SET_HL(&z, 0x0000); Z_SET_BC(&z, 0x0001); run((uint8_t[]){0xED, 0x42}, 2, 1); chk("sbc hl", Z_HL(&z), 0xFFFF); chk("sbc hl F", F & FMASK, 0x93);
    /* LDI / LDIR */
    SETUP(0, 0); Z_SET_HL(&z, 0x200); Z_SET_DE(&z, 0x300); Z_SET_BC(&z, 2);
    memset(mem, 0, sizeof mem); mem[0x200] = 0x55; mem[0x201] = 0x66;
    { uint8_t c[] = {0xED, 0xA0}; memcpy(mem + 0x100, c, 2); z.pc = 0x100; z80_step(&z); }
    chk("ldi mem", mem[0x300], 0x55); chk("ldi BC", Z_BC(&z), 1); chk("ldi F PV", F & FL_PV, FL_PV);
    SETUP(0, 0); Z_SET_HL(&z, 0x200); Z_SET_DE(&z, 0x300); Z_SET_BC(&z, 2);
    memset(mem, 0, sizeof mem); mem[0x200] = 0x55; mem[0x201] = 0x66; { uint8_t c[] = {0xED, 0xB0}; memcpy(mem + 0x100, c, 2); z.pc = 0x100; z80_step(&z); z80_step(&z); }
    chk("ldir mem", mem[0x301], 0x66); chk("ldir BC", Z_BC(&z), 0); chk("ldir F PV", F & FL_PV, 0); chk("ldir pc", z.pc, 0x102);
    /* CPI / CPIR */
    SETUP(0x66, 0); Z_SET_HL(&z, 0x200); Z_SET_BC(&z, 5); memset(mem, 0, sizeof mem); mem[0x200] = 1; mem[0x201] = 0x66;
    { uint8_t c[] = {0xED, 0xB1}; memcpy(mem + 0x100, c, 2); z.pc = 0x100; z80_step(&z); z80_step(&z); }
    chk("cpir HL", Z_HL(&z), 0x202); chk("cpir BC", Z_BC(&z), 3); chk("cpir Z", F & FL_Z, FL_Z); chk("cpir PV", F & FL_PV, FL_PV);
    /* misc: EX, EXX, push/pop, call/ret, DJNZ, IX */
    SETUP(0, 0); Z_SET_BC(&z, 0x1234); run((uint8_t[]){0xC5, 0xD1}, 2, 2); chk("push/pop", Z_DE(&z), 0x1234);
    SETUP(0, 0); run((uint8_t[]){0xCD, 0x10, 0x01, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x3E, 0x42, 0xC9}, 19, 3); chk("call/ret A", A, 0x42); chk("call/ret sp", z.sp, 0xF000);
    SETUP(0, 0); z.r[Z_B] = 3; run((uint8_t[]){0x3C, 0x10, 0xFD}, 3, 7); chk("djnz loop A", A, 3);
    SETUP(0, 0); z.ix = 0x200; mem[0x205] = 0; run((uint8_t[]){0xDD, 0x36, 0x05, 0x99, 0xDD, 0x7E, 0x05}, 7, 2); chk("ld (ix+5),n / ld a,(ix+5)", A, 0x99);
    SETUP(0, 0); run((uint8_t[]){0xDD, 0x21, 0x34, 0x12, 0xDD, 0x7C}, 6, 2); chk("ld ixh", A, 0x12);
    SETUP(0, 0); z.ix = 0x200; run((uint8_t[]){0xDD, 0xCB, 0x02, 0xC6, 0xDD, 0xCB, 0x02, 0x46}, 8, 1); chk("set 0,(ix+2)", mem[0x202], 1);
    SETUP(0x12, 0); Z_SET_HL(&z, 0x200); mem[0x200] = 0x34; run((uint8_t[]){0xED, 0x6F}, 2, 1); chk("rld A", A, 0x13); chk("rld mem", mem[0x200], 0x42);
    SETUP(0x12, 0); Z_SET_HL(&z, 0x200); mem[0x200] = 0x34; run((uint8_t[]){0xED, 0x67}, 2, 1); chk("rrd A", A, 0x14); chk("rrd mem", mem[0x200], 0x23);
    /* interrupts */
    SETUP(0, 0); z.m1_wait = 0; z.iff1 = 1; z.irq = 1; run((uint8_t[]){0x00}, 1, 1); chk("irq pc", z.pc, 0x38); chk("irq iff", z.iff1, 0);
    /* cycle counts */
    SETUP(0, 0); z.m1_wait = 0; run((uint8_t[]){0x3E, 0x00}, 2, 1); chk("ld a,n T", (long)z.cycles, 7);
    SETUP(0, 0); z.m1_wait = 0; run((uint8_t[]){0xCD, 0x00, 0x02}, 3, 1); chk("call T", (long)z.cycles, 17);
    SETUP(0, 0); z.m1_wait = 0; run((uint8_t[]){0xDD, 0x7E, 0x00}, 3, 1); chk("ld a,(ix+d) T", (long)z.cycles, 19);

    printf("%d checks, %d failed\n", total, fails);
    return fails ? 1 : 0;
}
