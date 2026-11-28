/* Frontend: SDL3 window/audio/input, or --headless for tests. */
#include "msxrt.h"
#include "engine.h"
#include "diff.h"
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
static void rec_close(void) { if (rec) { fclose(rec); rec = NULL; } }
static int key_state(const char *name) {
    int r, b; if (msx_key_by_name(name, &r, &b)) return -1;
    return ((r < 0 ? msx.joy[0] : msx.keys[r]) >> b) & 1;
}
static void input_set(const char *name, int down) {
    int cur = key_state(name); if (cur < 0 || cur == down) return;   /* unknown key or no change */
    msx_key_set(name, down);
    if (rec) { fprintf(rec, "%d %s %s\n", (int)msx.frame, name, down ? "down" : "up"); fflush(rec); }
}
static void apply_events(int frame) {
    for (int i = 0; i < nev; i++) if (!evs[i].applied && evs[i].frame <= frame) {
        evs[i].applied = 1;
        if (!strcmp(evs[i].key, "poke")) {
            if (evs[i].poke_addr >= 0xC000) { msx.ram[evs[i].poke_addr] = (uint8_t)evs[i].poke_val;
                if (rec) { fprintf(rec, "%d poke %04X %02X\n", (int)msx.frame, evs[i].poke_addr, evs[i].poke_val); fflush(rec); } }
        } else input_set(evs[i].key, evs[i].down);
    }
}
static int events_pending(void) { for (int i = 0; i < nev; i++) if (!evs[i].applied) return 1; return 0; }

/* live GUI input is queued while polling SDL events and applied at the next frame boundary */
typedef struct { const char *name; int down; } QIn;
static QIn q[256]; static int nq;
static void queue_input(const char *name, int down) { if (nq < 256) { q[nq].name = name; q[nq].down = down; nq++; } }
static void flush_queue(void) { for (int i = 0; i < nq; i++) input_set(q[i].name, q[i].down); nq = 0; }
static uint32_t crc32_buf(const uint8_t *p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); }
    return ~c;
}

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

static int headless(int frames, Dump *fd, int nfd, Dump *rd, int nrd, const char *wav) {
    size_t cap = (size_t)frames * MSX_AUDIO_PER_FRAME + 4096, wn = 0;
    int16_t *w = wav ? malloc(cap * 2) : NULL;
    while ((int)msx.frame < frames) {
        apply_events((int)msx.frame);
        msx_run_frame();
        watch_frame();
        int16_t tmp[4096]; int n;
        while ((n = msx_audio_read(tmp, 4096)) > 0) if (w) { if (wn + (size_t)n > cap) n = (int)(cap - wn); memcpy(w + wn, tmp, (size_t)n * 2); wn += (size_t)n; }
        for (int i = 0; i < nfd; i++) if (!fd[i].done && fd[i].n <= (int)msx.frame) { fd[i].done = 1; save_img(fd[i].path); }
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

static const char *scan_name(SDL_Scancode s) {
    static char b[2];
    if (s >= SDL_SCANCODE_A && s <= SDL_SCANCODE_Z) { b[0] = (char)('a' + s - SDL_SCANCODE_A); b[1] = 0; return b; }
    if (s >= SDL_SCANCODE_1 && s <= SDL_SCANCODE_9) { b[0] = (char)('1' + s - SDL_SCANCODE_1); b[1] = 0; return b; }
    switch (s) {
    case SDL_SCANCODE_0: return "0"; case SDL_SCANCODE_MINUS: return "-"; case SDL_SCANCODE_EQUALS: return "=";
    case SDL_SCANCODE_BACKSLASH: return "\\"; case SDL_SCANCODE_LEFTBRACKET: return "["; case SDL_SCANCODE_RIGHTBRACKET: return "]";
    case SDL_SCANCODE_SEMICOLON: return ";"; case SDL_SCANCODE_APOSTROPHE: return "'"; case SDL_SCANCODE_GRAVE: return "`";
    case SDL_SCANCODE_COMMA: return ","; case SDL_SCANCODE_PERIOD: return "."; case SDL_SCANCODE_SLASH: return "/";
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT: return "shift";
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return "ctrl";
    case SDL_SCANCODE_LALT: return "graph"; case SDL_SCANCODE_RALT: return "code"; case SDL_SCANCODE_CAPSLOCK: return "caps";
    case SDL_SCANCODE_F1: return "f1"; case SDL_SCANCODE_F2: return "f2"; case SDL_SCANCODE_F3: return "f3";
    case SDL_SCANCODE_F4: return "f4"; case SDL_SCANCODE_F5: return "f5";
    case SDL_SCANCODE_ESCAPE: return "esc"; case SDL_SCANCODE_TAB: return "tab"; case SDL_SCANCODE_PAUSE: return "stop";
    case SDL_SCANCODE_BACKSPACE: return "bs"; case SDL_SCANCODE_END: return "select"; case SDL_SCANCODE_RETURN: return "return";
    case SDL_SCANCODE_SPACE: return "space"; case SDL_SCANCODE_HOME: return "home"; case SDL_SCANCODE_INSERT: return "ins";
    case SDL_SCANCODE_DELETE: return "del"; case SDL_SCANCODE_LEFT: return "left"; case SDL_SCANCODE_UP: return "up";
    case SDL_SCANCODE_DOWN: return "down"; case SDL_SCANCODE_RIGHT: return "right";
    default: return NULL;
    }
}
static const char *joy_for_scan(SDL_Scancode s) {
    switch (s) {
    case SDL_SCANCODE_UP: return "joy_up"; case SDL_SCANCODE_DOWN: return "joy_down";
    case SDL_SCANCODE_LEFT: return "joy_left"; case SDL_SCANCODE_RIGHT: return "joy_right";
    case SDL_SCANCODE_SPACE: return "joy_a"; case SDL_SCANCODE_M: return "joy_b"; default: return NULL;
    }
}
static const char *joy_for_btn(int b) {
    switch (b) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return "joy_up"; case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "joy_down";
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "joy_left"; case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "joy_right";
    case SDL_GAMEPAD_BUTTON_SOUTH: return "joy_a"; case SDL_GAMEPAD_BUTTON_EAST: return "joy_b"; default: return NULL;
    }
}

static int gui(int scale, int aspect, int fullscreen, int replay, int speed) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    SDL_Window *win = SDL_CreateWindow("Penguin Adventure (MSX runtime)", 256 * scale, 192 * scale, SDL_WINDOW_RESIZABLE);
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, NULL) : NULL;
    if (!ren) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    SDL_SetRenderLogicalPresentation(ren, 256, 192, aspect ? SDL_LOGICAL_PRESENTATION_LETTERBOX : SDL_LOGICAL_PRESENTATION_INTEGER_SCALE);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, 256, 192);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    SDL_AudioSpec spec = {SDL_AUDIO_S16, 1, MSX_AUDIO_HZ};
    SDL_AudioStream *as = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (as) SDL_ResumeAudioStreamDevice(as); else fprintf(stderr, "audio: %s\n", SDL_GetError());
    if (fullscreen) SDL_SetWindowFullscreen(win, true);
    int paused = 0, run = 1;
    uint64_t next = SDL_GetTicksNS();
    while (run) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED: run = 0; break;
            case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(e.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: {
                const char *j = joy_for_btn(e.gbutton.button); if (j && !(replay && events_pending())) queue_input(j, e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN); break; }
            case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {
                int d = e.type == SDL_EVENT_KEY_DOWN;
                SDL_Scancode s = e.key.scancode;
                if (d && !e.key.repeat) {
                    if (s == SDL_SCANCODE_F12) { run = 0; break; }
                    if (s == SDL_SCANCODE_F10) { paused = !paused; break; }
                    if (s == SDL_SCANCODE_F11 || (s == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT))) {
                        SDL_SetWindowFullscreen(win, !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN)); break; }
                }
                if (s == SDL_SCANCODE_F10 || s == SDL_SCANCODE_F11 || s == SDL_SCANCODE_F12) break;
                if (replay && events_pending()) break;   /* a replay in progress ignores live input */
                const char *n = scan_name(s); if (n) queue_input(n, d);
                const char *j = joy_for_scan(s); if (j) queue_input(j, d);
                break; }
            default: break;
            }
        }
        if (!paused) {
            for (int k = 0; k < speed; k++) {
                if (replay) apply_events((int)msx.frame);
                flush_queue();
                msx_run_frame();
                int16_t buf[2048]; int n;
                while ((n = msx_audio_read(buf, 2048)) > 0) if (as && speed == 1) { if (SDL_GetAudioStreamQueued(as) < MSX_AUDIO_PER_FRAME * 2 * 6) SDL_PutAudioStreamData(as, buf, n * 2); }
            }
            SDL_UpdateTexture(tex, NULL, msx.fb, 256 * 4);
        }
        SDL_RenderClear(ren); SDL_RenderTexture(ren, tex, NULL, NULL); SDL_RenderPresent(ren);
        next += 1000000000ull / 60;
        uint64_t now = SDL_GetTicksNS();
        if (speed > 1) next = now;   /* fast-forward: no frame pacing */
        else if (next > now) SDL_DelayNS(next - now); else if (now - next > 200000000ull) next = now;
    }
    SDL_Quit();
    return 0;
}

static void usage(void) {
    puts("usage: penguin [--rom file] [--charset N] [--scale N] [--aspect] [--fullscreen] [--trace]\n"
         "       [--record file.txt | --replay file.txt [--speed N]]   (GUI: record/replay input; --record also works headless with --input)\n"
         "       [--engine interp|recomp] [--headless --coverage-out file --frames N [--diff] [--dump-frame N:path.png|.ppm]... [--dump-ram N:path]... [--watch path:hexaddr,...] [--input script] [--wav path]]");
}

int main(int argc, char **argv) {
    const char *rom = NULL, *script = NULL, *wav = NULL, *recpath = NULL, *replayp = NULL, *covout = NULL; int speed = 1;
    int hl = 0, dodiff = 0, engine = -1, frames = 600, scale = 3, aspect = 0, fs = 0, charset = 0, trace = 0;
    static Dump fd[1024], rd[1024]; int nfd = 0, nrd = 0;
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
        else if (!strcmp(a, "--scale")) scale = atoi(ARG);
        else if (!strcmp(a, "--aspect")) aspect = 1;
        else if (!strcmp(a, "--fullscreen")) fs = 1;
        else if (!strcmp(a, "--trace")) trace = 1;
        else if (!strcmp(a, "--diff")) dodiff = 1;
        else if (!strcmp(a, "--engine")) { const char *e = ARG; engine = !strcmp(e, "interp") ? RT_INTERP : !strcmp(e, "recomp") ? RT_RECOMP : -2; if (engine == -2) { usage(); return 2; } }
        else if ((!strcmp(a, "--dump-frame") || !strcmp(a, "--dump-ram")) && i + 1 < argc) {
            const char *v = argv[++i]; Dump *d = !strcmp(a, "--dump-frame") ? &fd[nfd < 1024 ? nfd++ : 1023] : &rd[nrd < 1024 ? nrd++ : 1023];
            const char *c = strchr(v, ':'); if (!c) { usage(); return 2; }
            d->n = atoi(v); snprintf(d->path, sizeof d->path, "%s", c + 1);
        } else { usage(); return 2; }
    }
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
    rec_crc = crc32_buf(msx.rom, msx.rom_size);
    if (recpath) rec_open(recpath);
    if (covout) { if (rt_engine != RT_RECOMP) { fprintf(stderr, "--coverage-out needs the recompiled engine\n"); return 2; } rt_cov_enable(); }
    int r;
    if (hl) {
        r = headless(frames, fd, nfd, rd, nrd, wav);
        if (rt_engine == RT_RECOMP && (msx.trace || rt_nmiss > 0)) rt_report(stdout);
    } else r = gui(scale, aspect, fs, replayp != NULL, speed);
    rec_close();
    if (covout) rt_cov_write(covout);
    return r;
}
