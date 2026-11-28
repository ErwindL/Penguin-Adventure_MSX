/* Runs zexdoc.com / zexall.com on the Z80 core with a minimal CP/M BDOS shim. */
#include "z80.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t mem[65536];
static int done, errors;
static uint8_t rd(void *u, uint16_t a) { (void)u; return mem[a]; }
static void wr(void *u, uint16_t a, uint8_t v) { (void)u; mem[a] = v; }
static uint8_t in(void *u, uint16_t p) { (void)u; (void)p; return 0xFF; }
static void out(void *u, uint16_t p, uint8_t v) { (void)u; (void)p; (void)v; }
static char line[4096]; static int ll;
static void putc_(char c) {
    putchar(c); fflush(stdout);
    if (c == '\n') { line[ll] = 0; if (strstr(line, "ERROR")) errors++; ll = 0; }
    else if (ll < 4000) line[ll++] = c;
}
static int hook(Z80 *z, uint16_t pc) {
    if (pc == 0) { done = 1; return 1; }
    if (pc == 5) {
        if (z->r[Z_C] == 2) putc_((char)z->r[Z_E]);
        else if (z->r[Z_C] == 9) for (uint16_t a = Z_DE(z); mem[a] != '$'; a++) putc_((char)mem[a]);
        z->pc = z80_pop16(z); return 1;
    }
    return 0;
}
int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: test_zex zexdoc.com\n"); return 2; }
    FILE *f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 2; }
    size_t n = fread(mem + 0x100, 1, 0xF000, f); fclose(f); (void)n;
    Z80 z; memset(&z, 0, sizeof z); z80_init(&z);
    z.rd = rd; z.wr = wr; z.in = in; z.out = out; z.hook = hook; z.hook_limit = 0x10;
    z.pc = 0x100; z.sp = 0xF000;
    while (!done) z80_step(&z);
    printf("\nerrors: %d\n", errors);
    return errors ? 1 : 0;
}
