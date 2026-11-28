/* Frontend: SDL3 window/audio/input, or --headless for tests. */
#include "msxrt.h"
#include "engine.h"
#include "diff.h"
#include "frontend.h"
#include "settings.h"
#ifdef PENGUIN_RECOMP
int rt_generated_init(void);   /* build/generated/recomp_tab.c */
#endif
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

typedef struct { int frame; char key[32]; int down; int applied; int poke_addr, poke_val; } InEv;
static InEv *evs; static int nev;

static int load_script(const char *path) {
    FILE *f = fopen(path, "r"); if (!f) { perror(path); return -1; }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        int fr; char k[32], d[16]; unsigned pa = 0, pv = 0;
        if (line[0] == '#') continue;
        if (sscanf(line, "%d poke %x %x", &fr, &pa, &pv) == 3) {   /* "<frame> poke <hex addr> <hex value>": RAM write (testing) */
            evs = realloc(evs, sizeof(InEv) * (size_t)(nev + 1));
            memset(&evs[nev], 0, sizeof(InEv)); evs[nev].frame = fr; snprintf(evs[nev].key, sizeof evs[nev].key, "poke");
            evs[nev].poke_addr = (int)(pa & 0xFFFF); evs[nev].poke_val = (int)(pv & 0xFF); nev++; continue;
        }
        if (sscanf(line, "%d %31s %15s", &fr, k, d) != 3) continue;
        evs = realloc(evs, sizeof(InEv) * (size_t)(nev + 1));
        memset(&evs[nev], 0, sizeof(InEv));
        evs[nev].frame = fr; snprintf(evs[nev].key, sizeof evs[nev].key, "%s", k); evs[nev].down = !strcmp(d, "down"); nev++;
    }
    fclose(f); return 0;
}
/* Every input reaches the machine through input_set(), only at frame boundaries (before msx_run_frame), in the same way
   for scripts (headless/--replay) and live GUI input; with --record each actual state change is written as a script line. */
static FILE *rec; static uint32_t rec_crc;
static void rec_open(const char *path) {
    rec = fopen(path, "w"); if (!rec) { perror(path); exit(2); }
    char d[64]; time_t t = time(NULL); strftime(d, sizeof d, "%Y-%m-%d %H:%M:%S", localtime(&t));
    fprintf(rec, "# penguin-adventure input recording; rom crc32 %08X; recorded %s\n", rec_crc, d); fflush(rec);
}
int fe_recording(void) { return rec != NULL; }
static void rec_close(void) { if (rec) { fclose(rec); rec = NULL; } }
static int key_state(const char *name) {
    int r, b; if (msx_key_by_name(name, &r, &b)) return -1;
    return ((r < 0 ? msx.joy[0] : msx.keys[r]) >> b) & 1;
}
void input_set(const char *name, int down) {
    int cur = key_state(name); if (cur < 0 || cur == down) return;   /* unknown key or no change */
    msx_key_set(name, down);
    if (rec) { fprintf(rec, "%d %s %s\n", (int)msx.frame, name, down ? "down" : "up"); fflush(rec); }
}
void apply_events(int frame) {
    for (int i = 0; i < nev; i++) if (!evs[i].applied && evs[i].frame <= frame) {
        evs[i].applied = 1;
        if (!strcmp(evs[i].key, "poke")) {
            if (evs[i].poke_addr >= 0xC000) { msx.ram[evs[i].poke_addr] = (uint8_t)evs[i].poke_val;
                if (rec) { fprintf(rec, "%d poke %04X %02X\n", (int)msx.frame, evs[i].poke_addr, evs[i].poke_val); fflush(rec); } }
        } else input_set(evs[i].key, evs[i].down);
    }
}
int events_pending(void) { for (int i = 0; i < nev; i++) if (!evs[i].applied) return 1; return 0; }

static void reset_events(void) { for (int i = 0; i < nev; i++) evs[i].applied = 0; }

static void put_le(FILE *f, uint32_t v, int n) { for (int i = 0; i < n; i++) fputc((v >> (8 * i)) & 255, f); }
static int write_wav(const char *path, const int16_t *s, size_t n) {
    FILE *f = fopen(path, "wb"); if (!f) return -1;
    fwrite("RIFF", 1, 4, f); put_le(f, (uint32_t)(36 + n * 2), 4); fwrite("WAVEfmt ", 1, 8, f);
    put_le(f, 16, 4); put_le(f, 1, 2); put_le(f, 1, 2); put_le(f, MSX_AUDIO_HZ, 4); put_le(f, MSX_AUDIO_HZ * 2, 4); put_le(f, 2, 2); put_le(f, 16, 2);
    fwrite("data", 1, 4, f); put_le(f, (uint32_t)(n * 2), 4); fwrite(s, 2, n, f); fclose(f); return 0;
}

typedef struct { int n; char path[512]; int done; } Dump;
static void save_img(const char *p) {
    size_t l = strlen(p);
    if (l > 4 && !strcmp(p + l - 4, ".ppm")) msx_write_ppm(p, &msx.fb[0][0], 256, 192);
    else msx_write_png(p, &msx.fb[0][0], 256, 192);
}

/* --watch path:addr,addr,... : write "<frame> v v ..." (hex) whenever a watched RAM byte changed (headless; for tools/autoplay.py) */
static FILE *watch_f; static uint16_t watch_a[64]; static int watch_n; static uint8_t watch_prev[64]; static int watch_init;
static void watch_frame(void) {
    if (!watch_f) return;
    int ch = !watch_init; watch_init = 1;
    for (int i = 0; i < watch_n; i++) if (msx.ram[watch_a[i]] != watch_prev[i]) { ch = 1; watch_prev[i] = msx.ram[watch_a[i]]; }
    if (!ch) return;
    fprintf(watch_f, "%u", (unsigned)msx.frame);
    for (int i = 0; i < watch_n; i++) fprintf(watch_f, " %02X", watch_prev[i]);
    fputc('\n', watch_f);
}

typedef struct { Settings *s; Dump *d; int n; int w, h; const char *menu; } ScreenDumps;
static int headless(int frames, Dump *fd, int nfd, Dump *rd, int nrd, const char *wav, ScreenDumps *sd) {
    size_t cap = (size_t)frames * MSX_AUDIO_PER_FRAME + 4096, wn = 0;
    int16_t *w = wav ? malloc(cap * 2) : NULL;
    while ((int)msx.frame < frames) {
        apply_events((int)msx.frame);
        msx_run_frame();
        watch_frame();
        int16_t tmp[4096]; int n;
        while ((n = msx_audio_read(tmp, 4096)) > 0) if (w) { if (wn + (size_t)n > cap) n = (int)(cap - wn); memcpy(w + wn, tmp, (size_t)n * 2); wn += (size_t)n; }
        for (int i = 0; i < nfd; i++) if (!fd[i].done && fd[i].n <= (int)msx.frame) { fd[i].done = 1; save_img(fd[i].path); }
        for (int i = 0; i < sd->n; i++) if (!sd->d[i].done && sd->d[i].n <= (int)msx.frame) { sd->d[i].done = 1; if (gui_dump_screen(sd->d[i].path, sd->w, sd->h, sd->s, sd->menu)) fprintf(stderr, "cannot write %s\n", sd->d[i].path); }
        for (int i = 0; i < nrd; i++) if (!rd[i].done && rd[i].n <= (int)msx.frame) { rd[i].done = 1; FILE *o = fopen(rd[i].path, "wb"); if (o) { fwrite(msx.ram, 1, 65536, o); fclose(o); } }
    }
    if (w) {
        double s = 0; for (size_t i = 0; i < wn; i++) s += (double)w[i] * w[i];
        write_wav(wav, w, wn);
        printf("wav: %zu samples, rms %.1f\n", wn, wn ? sqrt(s / (double)wn) : 0.0);
        free(w);
    }
    printf("frames=%d(vblanks) unknown_bios=%u bios_calls=%u vdp R0=%02X R1=%02X\n", (int)msx.frame, msx.unknown_bios, msx.bios_calls, msx.vdp.reg[0], msx.vdp.reg[1]);
    return 0;
}

static void usage(void) {
    puts("usage: penguin [--rom file] [--scale N|integer|fit] [--aspect [square|tv]] [--border on|off] [--filter none|scanlines|smooth]\n"
         "       [--fullscreen] [--volume 0-100] [--mute] [--set key=value]... [--charset N] [--trace]\n"
         "       [--record file.txt | --replay file.txt [--speed N]]   (GUI: record/replay input; --record also works headless with --input)\n"
         "       [--engine interp|recomp] [--headless --coverage-out file --frames N [--diff] [--dump-frame N:path.png|.ppm]... [--dump-ram N:path]... [--watch path:hexaddr,...] [--input script] [--wav path]]\n"
         "       headless frontend picture: --dump-screen N:path.png [--screen-size WxH] [--screen-menu none|main|controls|capture|osd]\n"
         "\n"
         "Settings live in settings.ini in the user's pref directory (read at start, written when changed in the menu);\n"
         "command line flags override it. --scale N is the initial window size factor (not saved); --aspect alone means --scale fit.\n"
         "Keys: F9 menu, F10 pause, F11/Alt+Enter fullscreen, F12 quit, F6 save state, F7 load state, F8 next slot (1-9).\n"
         "      arrows+space+M = joystick/cursor keys, F1/F5/letters etc. follow the MSX matrix (Esc is the MSX key); remap in the menu.");
}

typedef struct { char k[32], v[64]; } Ovr;
static Ovr ovr[64]; static int novr;
static void add_ovr(const char *k, const char *v) { if (novr < 64) { snprintf(ovr[novr].k, sizeof ovr[novr].k, "%s", k); snprintf(ovr[novr].v, sizeof ovr[novr].v, "%s", v); novr++; } }

int main(int argc, char **argv) {
    const char *rom = NULL, *script = NULL, *wav = NULL, *recpath = NULL, *replayp = NULL, *covout = NULL; int speed = 1;
    int hl = 0, dodiff = 0, engine = -1, frames = 600, winscale = 3, charset = 0, trace = 0;
    static Dump fd[1024], rd[1024], sdm[64]; int nfd = 0, nrd = 0, nsd = 0;
    int sw = 1024, sh = 768; const char *smenu = "none";
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
#define ARG (i + 1 < argc ? argv[++i] : (usage(), exit(2), (char *)0))
        if (!strcmp(a, "--rom")) rom = ARG;
        else if (!strcmp(a, "--headless")) hl = 1;
        else if (!strcmp(a, "--frames")) frames = atoi(ARG);
        else if (!strcmp(a, "--input")) script = ARG;
        else if (!strcmp(a, "--wav")) wav = ARG;
        else if (!strcmp(a, "--record")) recpath = ARG;
        else if (!strcmp(a, "--replay")) replayp = ARG;
        else if (!strcmp(a, "--speed")) { speed = atoi(ARG); if (speed < 1) speed = 1; }
        else if (!strcmp(a, "--coverage-out")) covout = ARG;
        else if (!strcmp(a, "--charset")) charset = atoi(ARG);
        else if (!strcmp(a, "--watch")) {
            char *v = (char *)ARG, *c = strrchr(v, ':'); if (!c) { usage(); return 2; }
            *c = 0; watch_f = fopen(v, "w"); if (!watch_f) { fprintf(stderr, "cannot write %s\n", v); return 2; }
            for (char *t = strtok(c + 1, ","); t && watch_n < 64; t = strtok(NULL, ",")) { watch_a[watch_n] = (uint16_t)strtoul(t, NULL, 16); watch_prev[watch_n++] = msx.ram[0]; }
        }
        else if (!strcmp(a, "--scale")) { const char *v = ARG; if (v[0] >= '0' && v[0] <= '9') { winscale = atoi(v); if (winscale < 1) winscale = 1; } else add_ovr("scale", v); }
        else if (!strcmp(a, "--aspect")) {
            if (i + 1 < argc && (!strcmp(argv[i + 1], "square") || !strcmp(argv[i + 1], "tv"))) add_ovr("aspect", argv[++i]);
            else add_ovr("scale", "fit");   /* legacy: --aspect = letterbox */
        }
        else if (!strcmp(a, "--border")) add_ovr("border", ARG);
        else if (!strcmp(a, "--filter")) add_ovr("filter", ARG);
        else if (!strcmp(a, "--volume")) add_ovr("volume", ARG);
        else if (!strcmp(a, "--mute")) add_ovr("mute", "on");
        else if (!strcmp(a, "--fullscreen")) add_ovr("fullscreen", "on");
        else if (!strcmp(a, "--set")) {
            char *v = (char *)ARG, *eq = strchr(v, '='); if (!eq) { usage(); return 2; }
            *eq = 0; add_ovr(v, eq + 1);
        }
        else if (!strcmp(a, "--trace")) trace = 1;
        else if (!strcmp(a, "--diff")) dodiff = 1;
        else if (!strcmp(a, "--screen-size")) { if (sscanf(ARG, "%dx%d", &sw, &sh) != 2 || sw < 64 || sh < 64) { usage(); return 2; } }
        else if (!strcmp(a, "--screen-menu")) smenu = ARG;
        else if (!strcmp(a, "--engine")) { const char *e = ARG; engine = !strcmp(e, "interp") ? RT_INTERP : !strcmp(e, "recomp") ? RT_RECOMP : -2; if (engine == -2) { usage(); return 2; } }
        else if ((!strcmp(a, "--dump-frame") || !strcmp(a, "--dump-ram") || !strcmp(a, "--dump-screen")) && i + 1 < argc) {
            const char *v = argv[++i];
            Dump *d = !strcmp(a, "--dump-frame") ? &fd[nfd < 1024 ? nfd++ : 1023] : !strcmp(a, "--dump-ram") ? &rd[nrd < 1024 ? nrd++ : 1023] : &sdm[nsd < 64 ? nsd++ : 63];
            const char *c = strchr(v, ':'); if (!c) { usage(); return 2; }
            d->n = atoi(v); snprintf(d->path, sizeof d->path, "%s", c + 1);
        } else { usage(); return 2; }
    }
    /* settings: defaults, then settings.ini (GUI only, so headless runs are reproducible), then the command line */
    Settings S; settings_defaults(&S);
    if (!hl) settings_load(&S, settings_path());
    for (int i = 0; i < novr; i++) if (settings_set(&S, ovr[i].k, ovr[i].v)) { fprintf(stderr, "bad setting %s=%s\n", ovr[i].k, ovr[i].v); return 2; }
    static char found[512];
    if (!rom) {   /* first *.rom in the current directory, else next to the executable */
        const char *dirs[2] = {".", SDL_GetBasePath()};
        for (int d = 0; d < 2 && !rom; d++) {
            if (!dirs[d]) continue;
            int cnt = 0; char **l = SDL_GlobDirectory(dirs[d], "*.rom", SDL_GLOB_CASEINSENSITIVE, &cnt);
            if (l && cnt > 0) { snprintf(found, sizeof found, "%s%s", d ? dirs[d] : "", l[0]); rom = found; }
            SDL_free(l);
        }
    }
    if (!rom) { fprintf(stderr, "no ROM given and no .rom in the current or executable directory (use --rom file)\n"); return 2; }
    if (msx_load_rom(rom)) { fprintf(stderr, "cannot read ROM %s\n", rom); return 2; }
    msx.charset = charset; msx.trace = trace; msx.log = stderr;
#ifdef PENGUIN_RECOMP
    if (rt_generated_init()) fprintf(stderr, "recompiled engine unavailable for this ROM; using the interpreter\n");
#endif
    if (engine < 0) engine = rt_available() ? RT_RECOMP : RT_INTERP;
    if (rt_set_engine(engine)) { fprintf(stderr, "engine 'recomp' is not available (no ROM at configure time?)\n"); return 2; }
    msx_reset();
    if (replayp && recpath) { fprintf(stderr, "--record and --replay cannot be combined\n"); return 2; }
    if (script && load_script(script)) return 2;
    if (replayp && load_script(replayp)) return 2;
    if (dodiff) return diff_run(frames, apply_events, reset_events);
    rec_crc = msx_rom_crc32();
    if (recpath) rec_open(recpath);
    if (covout) { if (rt_engine != RT_RECOMP) { fprintf(stderr, "--coverage-out needs the recompiled engine\n"); return 2; } rt_cov_enable(); }
    int r;
    if (hl) {
        ScreenDumps sd = {&S, sdm, nsd, sw, sh, smenu};
        r = headless(frames, fd, nfd, rd, nrd, wav, &sd);
        if (rt_engine == RT_RECOMP && (msx.trace || rt_nmiss > 0)) rt_report(stdout);
    } else {
        GuiOpts go = {winscale, replayp != NULL, speed, settings_path()};
        r = gui_run(&S, &go);
    }
    rec_close();
    if (covout) rt_cov_write(covout);
    return r;
}
