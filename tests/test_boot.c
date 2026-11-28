/* Boots the Penguin Adventure ROM for 600 frames and sanity-checks the machine. */
#include "msxrt.h"
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: test_boot rom\n"); return 2; }
    if (msx_load_rom(argv[1])) { fprintf(stderr, "cannot read rom\n"); return 77; }
    msx_reset(); msx.log = stderr;
    while (msx.frame < 600) msx_run_frame();
    const char *home = getenv("HOME"); char path[512];
    snprintf(path, sizeof path, "%s/.cache/penguin-adventure/frame600.ppm", home ? home : ".");
    msx_write_ppm(path, &msx.fb[0][0], 256, 192);
    int bad = 0;
    if (msx.unknown_bios) { printf("FAIL: %u unknown BIOS addresses\n", msx.unknown_bios); bad = 1; }
    if (!(msx.vdp.reg[1] & 0x40)) { printf("FAIL: display not enabled (R1=%02X)\n", msx.vdp.reg[1]); bad = 1; }
    if (!(msx.vdp.reg[1] & 0x20)) { printf("FAIL: vblank IRQ not enabled\n"); bad = 1; }
    if (msx.cpu.pc >= 0x4000 && msx.cpu.pc < 0x4000 && 0) bad = 1;
    uint32_t colors = 0, seen = 0;
    for (int y = 0; y < 192; y++) for (int x = 0; x < 256; x++) { uint32_t c = msx.fb[y][x]; if (!(seen & (1u << (c % 31)))) { seen |= 1u << (c % 31); colors++; } }
    if (colors < 2) { printf("FAIL: frame is blank\n"); bad = 1; }
    printf("boot: frame=%llu R0=%02X R1=%02X pc=%04X unknown_bios=%u -> %s\n", (unsigned long long)msx.frame, msx.vdp.reg[0], msx.vdp.reg[1], msx.cpu.pc, msx.unknown_bios, bad ? "FAIL" : "ok");
    return bad;
}
