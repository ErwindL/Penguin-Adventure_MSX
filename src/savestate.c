#include "savestate.h"
#include "msxrt.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int slot_path(int slot, char *out, size_t n, int create) {
    char *pref = SDL_GetPrefPath("", "penguin-adventure");
    if (!pref) return -1;
    char dir[1100]; snprintf(dir, sizeof dir, "%sstate/%08X", pref, msx_rom_crc32());
    SDL_free(pref);
    if (create) { char up[1100]; snprintf(up, sizeof up, "%s", dir); char *sl = strrchr(up, '/'); if (sl) { *sl = 0; SDL_CreateDirectory(up); } SDL_CreateDirectory(dir); }
    snprintf(out, n, "%s/state%d.sav", dir, slot);
    return 0;
}
static void msg(char *err, int n, const char *m) { snprintf(err, (size_t)n, "%s", m); }

int savestate_save(int slot, char *err, int errn) {
    char path[1200], tmp[1210];
    if (slot_path(slot, path, sizeof path, 1)) { msg(err, errn, "No save directory"); return -1; }
    size_t n = msx_state_size(); uint8_t *buf = malloc(n);
    if (!buf || msx_state_save(buf, n) != n) { free(buf); msg(err, errn, "Save failed"); return -1; }
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    int ok = f && fwrite(buf, 1, n, f) == n;
    if (f && fclose(f)) ok = 0;
    free(buf);
    if (ok) { remove(path); ok = rename(tmp, path) == 0; }
    if (!ok) { remove(tmp); msg(err, errn, "Cannot write state file"); return -1; }
    return 0;
}

int savestate_load(int slot, char *err, int errn) {
    char path[1200];
    if (slot_path(slot, path, sizeof path, 0)) { msg(err, errn, "No save directory"); return -1; }
    FILE *f = fopen(path, "rb");
    if (!f) { msg(err, errn, "Slot is empty"); return -1; }
    size_t n = msx_state_size() + 16, got; uint8_t *buf = malloc(n);
    got = buf ? fread(buf, 1, n, f) : 0; fclose(f);
    int e = got ? msx_state_load(buf, got) : MSX_STATE_TRUNCATED;
    free(buf);
    if (e) { snprintf(err, (size_t)errn, "Load failed: %s", msx_state_strerror(e)); return -1; }
    return 0;
}
