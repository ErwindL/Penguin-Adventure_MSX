/* Sanity check of the plain interpreter engine (RT_INTERP, the one without block-boundary polling): plays the first
   3000 frames of tests/input_play.txt and checks that the game reaches the same gameplay state as the recompiled
   engine (RAM byte E000 at a few frames). Not a lockstep comparison: the engines may differ by a few cycles.
   Usage: test_interp_play rom script [frames]. */
#include "engine.h"
#include <stdlib.h>
#include <string.h>

int rt_generated_init(void);
typedef struct { int frame, down; char key[32]; } Ev;
static Ev evs[2048]; static int nev;

static int load_script(const char *path) {
    FILE *f = fopen(path, "r"); char line[256];
    if (!f) return -1;
    while (fgets(line, sizeof line, f) && nev < 2048) {
        int fr; char k[32], d[16];
        if (line[0] == '#' || sscanf(line, "%d %31s %15s", &fr, k, d) != 3) continue;
        evs[nev].frame = fr; snprintf(evs[nev].key, sizeof evs[nev].key, "%s", k); evs[nev].down = !strcmp(d, "down"); nev++;
    }
    fclose(f); return 0;
}
static void play(int engine, int frames, const int *at, int n, uint8_t *state) {
    int next = 0;
    rt_set_engine(engine); msx_reset(); msx.log = NULL;
    while ((int)msx.frame < frames) {
        for (int i = next; i < nev; i++) if (evs[i].frame <= (int)msx.frame) msx_key_set(evs[i].key, evs[i].down);
        while (next < nev && evs[next].frame <= (int)msx.frame) next++;
        msx_run_frame();
        for (int i = 0; i < n; i++) if ((int)msx.frame == at[i]) state[i] = msx.ram[0xE000];
    }
}
int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: test_interp_play rom script [frames]\n"); return 2; }
    int frames = argc > 3 ? atoi(argv[3]) : 3000;
    if (msx_load_rom(argv[1])) { fprintf(stderr, "cannot read rom\n"); return 77; }
    if (load_script(argv[2])) { fprintf(stderr, "cannot read script\n"); return 77; }
    if (rt_generated_init()) { fprintf(stderr, "no recompiled engine\n"); return 77; }
    int at[3] = { frames / 3, 2 * frames / 3, frames };
    uint8_t a[3] = {0}, b[3] = {0};
    play(RT_INTERP, frames, at, 3, a);
    play(RT_RECOMP, frames, at, 3, b);
    int bad = 0;
    for (int i = 0; i < 3; i++) {
        printf("frame %d: E000 interp %02X recomp %02X\n", at[i], a[i], b[i]);
        if (a[i] != b[i]) bad = 1;
    }
    if (a[2] == 0) { printf("FAIL: interpreter state is zero (not in gameplay)\n"); bad = 1; }
    printf("interp_play: %s\n", bad ? "FAIL" : "ok");
    return bad;
}
