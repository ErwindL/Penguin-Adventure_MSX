/* Savestate round trip, both engines: play the input script to frame 2000, save, play on to 3000 and digest RAM+VRAM;
   load the frame-2000 state into a freshly reset machine, play to 3000 and compare the digests.
   Also checks the refusal paths (wrong ROM, bad magic, version, truncation) leave the machine untouched.
   Usage: test_savestate rom script [save_frame] [end_frame] */
#include "engine.h"
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

int rt_generated_init(void);
typedef struct { int frame, down, applied; char key[32]; } Ev;
static Ev evs[4096]; static int nev;

static int load_script(const char *path) {
    FILE *f = fopen(path, "r"); char line[256];
    if (!f) return -1;
    while (fgets(line, sizeof line, f) && nev < 4096) {
        int fr; char k[32], d[16];
        if (line[0] == '#' || sscanf(line, "%d %31s %15s", &fr, k, d) != 3) continue;
        evs[nev].frame = fr; snprintf(evs[nev].key, sizeof evs[nev].key, "%s", k); evs[nev].down = !strcmp(d, "down"); nev++;
    }
    fclose(f); return 0;
}
static void run_to(int frames) {
    while ((int)msx.frame < frames) {
        for (int i = 0; i < nev; i++) if (!evs[i].applied && evs[i].frame <= (int)msx.frame) { evs[i].applied = 1; msx_key_set(evs[i].key, evs[i].down); }
        msx_run_frame();
        int n; int16_t t[2048]; while ((n = msx_audio_read(t, 2048)) > 0) {}
    }
}
static uint32_t digest(void) {
    uint32_t a = msx_crc32(msx.ram, sizeof msx.ram), b = msx_crc32(msx.vdp.vram, sizeof msx.vdp.vram);
    uint32_t c = msx_crc32((const uint8_t *)msx.fb, sizeof msx.fb);
    return a ^ (b * 31u) ^ (c * 131u) ^ (uint32_t)msx.cpu.cycles ^ msx.cpu.pc ^ (uint32_t)msx.psg.nev;
}
static int check(const char *what, int ok) { if (!ok) printf("FAIL: %s\n", what); return !ok; }

static int one(int engine, const char *name, int sf, int ef) {
    int bad = 0;
    rt_set_engine(engine); msx_reset(); msx.log = NULL;
    for (int i = 0; i < nev; i++) evs[i].applied = 0;
    run_to(sf);
    uint8_t *st = malloc(msx_state_size()), *st2 = malloc(msx_state_size());
    size_t n = msx_state_save(st, msx_state_size());
    bad |= check("save returned size", n == msx_state_size());
    int applied_at_save[4096]; for (int i = 0; i < nev; i++) applied_at_save[i] = evs[i].applied;
    run_to(ef);
    uint32_t dA = digest(), ramA = msx_crc32(msx.ram, sizeof msx.ram);

    msx_reset(); msx.log = NULL;     /* fresh machine */
    for (int i = 0; i < nev; i++) evs[i].applied = applied_at_save[i];
    bad |= check("load", msx_state_load(st, n) == 0);
    bad |= check("frame restored", (int)msx.frame == sf);
    msx_state_save(st2, msx_state_size());
    /* round trip: identical except the engine field is the same here, host pointers are not in the blob proper */
    bad |= check("save(load(x)) == x (RAM/VRAM/CPU)", !memcmp(st + 28 + offsetof(MSX, ram), st2 + 28 + offsetof(MSX, ram), sizeof msx.ram)
                 && !memcmp(st + 28 + offsetof(MSX, cpu.r), st2 + 28 + offsetof(MSX, cpu.r), 40));
    run_to(ef);
    uint32_t dB = digest(), ramB = msx_crc32(msx.ram, sizeof msx.ram);
    printf("%s: save@%d run to %d: digest %08X vs %08X, ram %08X vs %08X\n", name, sf, ef, dA, dB, ramA, ramB);
    bad |= check("digest after resume equals uninterrupted run", dA == dB && ramA == ramB);

    /* refusals leave the machine untouched */
    uint32_t before = digest();
    uint8_t *bad_st = malloc(n); memcpy(bad_st, st, n);
    bad_st[0] ^= 1;                                  bad |= check("bad magic refused", msx_state_load(bad_st, n) == MSX_STATE_BAD_MAGIC);
    memcpy(bad_st, st, n); bad_st[8] = 99;           bad |= check("bad version refused", msx_state_load(bad_st, n) == MSX_STATE_BAD_VERSION);
    memcpy(bad_st, st, n); bad_st[12] ^= 0xFF;       bad |= check("wrong ROM refused", msx_state_load(bad_st, n) == MSX_STATE_WRONG_ROM);
    memcpy(bad_st, st, n); bad_st[16] ^= 1;          bad |= check("struct size mismatch refused", msx_state_load(bad_st, n) == MSX_STATE_BAD_SIZE);
    bad |= check("truncated refused", msx_state_load(st, n - 1) == MSX_STATE_TRUNCATED);
    bad |= check("short header refused", msx_state_load(st, 10) == MSX_STATE_TRUNCATED);
    bad |= check("machine untouched after refusals", digest() == before);
    free(bad_st); free(st); free(st2);
    return bad;
}
int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: test_savestate rom script [save_frame] [end_frame]\n"); return 2; }
    int sf = argc > 3 ? atoi(argv[3]) : 2000, ef = argc > 4 ? atoi(argv[4]) : 3000;
    if (msx_load_rom(argv[1])) { fprintf(stderr, "cannot read rom\n"); return 77; }
    if (load_script(argv[2])) { fprintf(stderr, "cannot read script\n"); return 77; }
    if (rt_generated_init()) { fprintf(stderr, "no recompiled engine\n"); return 77; }
    int bad = one(RT_RECOMP, "recomp", sf, ef);
    bad |= one(RT_INTERP, "interp", sf, ef);
    printf("savestate: %s\n", bad ? "FAIL" : "ok");
    return bad;
}
