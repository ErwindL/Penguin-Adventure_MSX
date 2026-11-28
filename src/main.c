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
#include <glob.h>
#include <math.h>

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
static void apply_events(int frame) {
    for (int i = 0; i < nev; i++) if (!evs[i].applied && evs[i].frame <= frame) { evs[i].applied = 1; if (!strcmp(evs[i].key, "poke")) { if (evs[i].poke_addr >= 0xC000) msx.ram[evs[i].poke_addr] = (uint8_t)evs[i].poke_val; } else msx_key_set(evs[i].key, evs[i].down); }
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

static int headless(int frames, Dump *fd, int nfd, Dump *rd, int nrd, const char *wav) {
    size_t cap = (size_t)frames * MSX_AUDIO_PER_FRAME + 4096, wn = 0;
    int16_t *w = wav ? malloc(cap * 2) : NULL;
    while ((int)msx.frame < frames) {
        apply_events((int)msx.frame);
        msx_run_frame();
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

static int gui(int scale, int aspect, int fullscreen) {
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
            case SDL_EVENT_QUIT: run = 0; break;
            case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(e.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: {
                const char *j = joy_for_btn(e.gbutton.button); if (j) msx_key_set(j, e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN); break; }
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
                const char *n = scan_name(s); if (n) msx_key_set(n, d);
                const char *j = joy_for_scan(s); if (j) msx_key_set(j, d);
                break; }
            default: break;
            }
        }
        if (!paused) {
            msx_run_frame();
            SDL_UpdateTexture(tex, NULL, msx.fb, 256 * 4);
            int16_t buf[2048]; int n;
            while ((n = msx_audio_read(buf, 2048)) > 0) if (as) { if (SDL_GetAudioStreamQueued(as) < MSX_AUDIO_PER_FRAME * 2 * 6) SDL_PutAudioStreamData(as, buf, n * 2); }
        }
        SDL_RenderClear(ren); SDL_RenderTexture(ren, tex, NULL, NULL); SDL_RenderPresent(ren);
        next += 1000000000ull / 60;
        uint64_t now = SDL_GetTicksNS();
        if (next > now) SDL_DelayNS(next - now); else if (now - next > 200000000ull) next = now;
    }
    SDL_Quit();
    return 0;
}

static void usage(void) {
    puts("usage: penguin [--rom file] [--charset N] [--scale N] [--aspect] [--fullscreen] [--trace]\n"
         "       [--engine interp|recomp] [--headless --frames N [--diff] [--dump-frame N:path.png|.ppm]... [--dump-ram N:path]... [--input script] [--wav path]]");
}

int main(int argc, char **argv) {
    const char *rom = NULL, *script = NULL, *wav = NULL;
    int hl = 0, dodiff = 0, engine = -1, frames = 600, scale = 3, aspect = 0, fs = 0, charset = 0, trace = 0;
    Dump fd[16], rd[16]; int nfd = 0, nrd = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
#define ARG (i + 1 < argc ? argv[++i] : (usage(), exit(2), (char *)0))
        if (!strcmp(a, "--rom")) rom = ARG;
        else if (!strcmp(a, "--headless")) hl = 1;
        else if (!strcmp(a, "--frames")) frames = atoi(ARG);
        else if (!strcmp(a, "--input")) script = ARG;
        else if (!strcmp(a, "--wav")) wav = ARG;
        else if (!strcmp(a, "--charset")) charset = atoi(ARG);
        else if (!strcmp(a, "--scale")) scale = atoi(ARG);
        else if (!strcmp(a, "--aspect")) aspect = 1;
        else if (!strcmp(a, "--fullscreen")) fs = 1;
        else if (!strcmp(a, "--trace")) trace = 1;
        else if (!strcmp(a, "--diff")) dodiff = 1;
        else if (!strcmp(a, "--engine")) { const char *e = ARG; engine = !strcmp(e, "interp") ? RT_INTERP : !strcmp(e, "recomp") ? RT_RECOMP : -2; if (engine == -2) { usage(); return 2; } }
        else if ((!strcmp(a, "--dump-frame") || !strcmp(a, "--dump-ram")) && i + 1 < argc) {
            const char *v = argv[++i]; Dump *d = !strcmp(a, "--dump-frame") ? &fd[nfd < 16 ? nfd++ : 15] : &rd[nrd < 16 ? nrd++ : 15];
            const char *c = strchr(v, ':'); if (!c) { usage(); return 2; }
            d->n = atoi(v); snprintf(d->path, sizeof d->path, "%s", c + 1);
        } else { usage(); return 2; }
    }
    static char found[512];
    if (!rom) {
        glob_t g;
        if (!glob("*.rom", 0, NULL, &g) && g.gl_pathc) { snprintf(found, sizeof found, "%s", g.gl_pathv[0]); rom = found; }
        globfree(&g);
    }
    if (!rom) { fprintf(stderr, "no ROM given and no .rom in cwd\n"); return 2; }
    if (msx_load_rom(rom)) { fprintf(stderr, "cannot read ROM %s\n", rom); return 2; }
    msx.charset = charset; msx.trace = trace; msx.log = stderr;
#ifdef PENGUIN_RECOMP
    if (rt_generated_init()) fprintf(stderr, "recompiled engine unavailable for this ROM; using the interpreter\n");
#endif
    if (engine < 0) engine = rt_available() ? RT_RECOMP : RT_INTERP;
    if (rt_set_engine(engine)) { fprintf(stderr, "engine 'recomp' is not available (no ROM at configure time?)\n"); return 2; }
    msx_reset();
    if (script && load_script(script)) return 2;
    if (dodiff) return diff_run(frames, apply_events, reset_events);
    if (hl) {
        int r = headless(frames, fd, nfd, rd, nrd, wav);
        if (rt_engine == RT_RECOMP && (msx.trace || rt_nmiss > 0)) rt_report(stdout);
        return r;
    }
    return gui(scale, aspect, fs);
}
