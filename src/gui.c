/* GUI frontend: window, audio-paced emulation, input mapping, menu, savestate hotkeys. */
#include "frontend.h"
#include "msxrt.h"
#include "menu.h"
#include "video.h"
#include "savestate.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MSX_FPS (3579545.0 / 59736.0)   /* 59.92 Hz */

/* ---- input queue: live input is queued while polling SDL and applied at the next frame boundary ---- */
typedef struct { char name[16]; int down; } QIn;
static QIn q[256]; static int nq;
static void queue_input(const char *name, int down) { if (nq < 256) { snprintf(q[nq].name, sizeof q[nq].name, "%s", name); q[nq].down = down; nq++; } }
static void flush_queue(void) { for (int i = 0; i < nq; i++) input_set(q[i].name, q[i].down); nq = 0; }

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

/* ---- bindings: each action is held while any of its sources (key 1, key 2, pad) is down; it presses its MSX targets.
   Keys bound to no action fall back to their default place in the MSX matrix. ---- */
static const char *const TARGET[A_COUNT][2] = {
    {"joy_up", "up"}, {"joy_down", "down"}, {"joy_left", "left"}, {"joy_right", "right"}, {"joy_a", "space"}, {"joy_b", "m"}, {"f1", NULL}, {"f5", NULL}};
static uint8_t src_mask[A_COUNT];
static uint8_t fb_down[SDL_SCANCODE_COUNT];
static void act_update(int a, int bit, int down) {
    int was = src_mask[a] != 0;
    if (down) src_mask[a] |= (uint8_t)bit; else src_mask[a] &= (uint8_t)~bit;
    int now = src_mask[a] != 0;
    if (now != was) for (int t = 0; t < 2; t++) if (TARGET[a][t]) queue_input(TARGET[a][t], now);
}
/* key goes through the bindings; returns 1 when it is bound to an action */
static int key_bound(const Settings *S, SDL_Scancode sc, int down) {
    int bound = 0;
    for (int a = 0; a < A_COUNT; a++) for (int k = 0; k < 2; k++) if (S->bind[a].key[k] == sc) { act_update(a, 1 << k, down); bound = 1; }
    return bound;
}
static void handle_key(const Settings *S, SDL_Scancode sc, int down) {
    if (key_bound(S, sc, down)) return;
    const char *n = scan_name(sc);
    if (n) { if (!down && !fb_down[sc]) return; fb_down[sc] = (uint8_t)down; queue_input(n, down); }
}
/* drop everything that is held (menu opens) / re-assert what is held (after a load or reset) */
static void release_all(void) {
    for (int a = 0; a < A_COUNT; a++) if (src_mask[a]) { for (int t = 0; t < 2; t++) if (TARGET[a][t]) queue_input(TARGET[a][t], 0); src_mask[a] = 0; }
    for (int sc = 0; sc < SDL_SCANCODE_COUNT; sc++) if (fb_down[sc]) { const char *n = scan_name((SDL_Scancode)sc); if (n) queue_input(n, 0); fb_down[sc] = 0; }
}
static void resync_inputs(void) {
    nq = 0; memset(msx.keys, 0, sizeof msx.keys); msx.joy[0] = 0;
    for (int a = 0; a < A_COUNT; a++) if (src_mask[a]) for (int t = 0; t < 2; t++) if (TARGET[a][t]) queue_input(TARGET[a][t], 1);
    for (int sc = 0; sc < SDL_SCANCODE_COUNT; sc++) if (fb_down[sc]) { const char *n = scan_name((SDL_Scancode)sc); if (n) queue_input(n, 1); }
}

static Settings *S; static const char *ini_path;
static void save_settings(void) { if (ini_path && settings_save(S, ini_path)) fprintf(stderr, "cannot write %s\n", ini_path); }

static void audio_push(SDL_AudioStream *as, int fast) {
    int16_t buf[2048]; int n;
    float g = S->mute ? 0.0f : (float)(S->volume * S->volume) / 10000.0f;
    while ((n = msx_audio_read(buf, 2048)) > 0) {
        if (!as || fast) continue;
        for (int i = 0; i < n; i++) buf[i] = (int16_t)((float)buf[i] * g);
        SDL_PutAudioStreamData(as, buf, n * 2);
    }
}

int gui_run(Settings *settings, const GuiOpts *o) {
    S = settings; ini_path = o->settings_file;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    int ww, wh; video_window_size(S, o->winscale, &ww, &wh);
    SDL_Window *win = SDL_CreateWindow("Penguin Adventure (MSX runtime)", ww, wh, SDL_WINDOW_RESIZABLE | (S->fullscreen ? SDL_WINDOW_FULLSCREEN : 0));
    SDL_Renderer *ren = win ? SDL_CreateRenderer(win, NULL) : NULL;
    if (!ren) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    int vsync_ok = 0;
    if (SDL_SetRenderVSync(ren, 1)) { int vs = 0; SDL_GetRenderVSync(ren, &vs); vsync_ok = vs == 1; }
    Video *vid = video_create(ren);
    SDL_AudioSpec spec = {SDL_AUDIO_S16, 1, MSX_AUDIO_HZ};
    SDL_AudioStream *as = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (as) {
        /* the machine makes 735 samples per frame at 59.92 Hz, i.e. 44041 samples/s: play them at that rate */
        SDL_SetAudioStreamFrequencyRatio(as, (float)(MSX_FPS * MSX_AUDIO_PER_FRAME / MSX_AUDIO_HZ));
        SDL_ResumeAudioStreamDevice(as);
    } else fprintf(stderr, "audio: %s\n", SDL_GetError());

    Menu menu; menu_init(&menu, S);
    int paused = 0, run = 1, speed = o->speed, replay = o->replay;
    double acc = 0; uint64_t last = SDL_GetTicksNS();
    osd_set(3000, "F9 menu");
    uint64_t t0 = SDL_GetTicksNS(), frame0 = msx.frame;

    while (run) {
        int live_ok = !(replay && events_pending());   /* a replay in progress ignores live input */
        int locked = fe_recording() || (replay && events_pending());
        SDL_Event e; MenuCmd cmd = MC_NONE;
        while (SDL_PollEvent(&e)) {
            cmd = MC_NONE;
            switch (e.type) {
            case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED: run = 0; break;
            case SDL_EVENT_WINDOW_ENTER_FULLSCREEN: case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN: {
                int f = e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN; if (S->fullscreen != f) { S->fullscreen = f; save_settings(); } break; }
            case SDL_EVENT_GAMEPAD_ADDED: SDL_OpenGamepad(e.gdevice.which); break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: {
                int d = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
                if (menu.open) { if (d) cmd = menu_pad_button(&menu, e.gbutton.button); break; }
                if (!live_ok) break;
                for (int a = 0; a < A_COUNT; a++) if (S->bind[a].pad_kind == PAD_BUTTON && S->bind[a].pad_id == e.gbutton.button) act_update(a, 4, d);
                break; }
            case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
                int v = e.gaxis.value;
                if (menu.open) { if (menu.capture >= 0 && (v > 20000 || v < -20000)) cmd = menu_pad_axis(&menu, e.gaxis.axis, v > 0 ? 1 : -1); break; }
                if (!live_ok) break;
                for (int a = 0; a < A_COUNT; a++) if (S->bind[a].pad_kind == PAD_AXIS && S->bind[a].pad_id == e.gaxis.axis) {
                    int mv = v * S->bind[a].pad_dir;
                    if (mv > 16000) act_update(a, 4, 1); else if (mv < 8000) act_update(a, 4, 0);
                }
                break; }
            case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: {
                int d = e.type == SDL_EVENT_KEY_DOWN;
                SDL_Scancode s = e.key.scancode;
                if (d && !e.key.repeat && menu.capture < 0) {
                    if (s == SDL_SCANCODE_F9) {
                        if (menu.open) menu_close(&menu); else { release_all(); menu_open(&menu, MP_MAIN); }
                        break;
                    }
                    if (s == SDL_SCANCODE_F12) { run = 0; break; }
                    if (s == SDL_SCANCODE_F10) { paused = !paused; break; }
                    if (s == SDL_SCANCODE_F11 || (s == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT))) { cmd = MC_FULLSCREEN; break; }
                    if (s == SDL_SCANCODE_F6) { cmd = MC_SAVE; break; }
                    if (s == SDL_SCANCODE_F7) { cmd = MC_LOAD; break; }
                    if (s == SDL_SCANCODE_F8) { S->slot = S->slot % 9 + 1; save_settings(); osd_set(2000, "State slot %d", S->slot); break; }
                }
                if (s >= SDL_SCANCODE_F6 && s <= SDL_SCANCODE_F12 && !(menu.open && menu.capture >= 0)) break;
                if (menu.open) { if (d) cmd = menu_key(&menu, s); break; }
                if (!live_ok) break;
                if (e.key.repeat) break;
                handle_key(S, s, d);
                break; }
            default: break;
            }
            switch (cmd) {
            case MC_NONE: break;
            case MC_CHANGED: save_settings(); break;
            case MC_RESUME: menu_close(&menu); break;
            case MC_QUIT: run = 0; break;
            case MC_FULLSCREEN: {
                int f = !(SDL_GetWindowFlags(win) & SDL_WINDOW_FULLSCREEN);
                SDL_SetWindowFullscreen(win, f); S->fullscreen = f; save_settings(); break; }
            case MC_SAVE: {
                char err[64];
                if (savestate_save(S->slot, err, sizeof err)) osd_set(2500, "%s", err); else osd_set(2000, "Saved slot %d", S->slot);
                break; }
            case MC_LOAD: {
                char err[64];
                if (locked) { osd_set(2500, fe_recording() ? "Load disabled while recording" : "Load disabled during replay"); break; }
                if (savestate_load(S->slot, err, sizeof err)) { osd_set(2500, "%s", err); break; }
                if (as) SDL_ClearAudioStream(as);
                resync_inputs(); menu_close(&menu);
                osd_set(2000, "Loaded slot %d", S->slot);
                break; }
            case MC_RESET:
                if (locked) { osd_set(2500, fe_recording() ? "Reset disabled while recording" : "Reset disabled during replay"); break; }
                msx_reset(); if (as) SDL_ClearAudioStream(as);
                resync_inputs(); menu_close(&menu); osd_set(2000, "Reset");
                break;
            }
        }
        /* emulation: paced by the audio queue (keep ~2-3 frames queued), else by a 59.92 Hz timer */
        uint64_t now = SDL_GetTicksNS(); int ran = 0;
        if (!paused && !menu.open) {
            if (speed > 1) {
                for (int k = 0; k < speed; k++) { if (replay) apply_events((int)msx.frame); flush_queue(); msx_run_frame(); audio_push(as, 1); }
                ran = 1;
            } else if (as) {
                while (ran < 4 && SDL_GetAudioStreamQueued(as) < MSX_AUDIO_PER_FRAME * 2 * 2) {
                    if (replay) apply_events((int)msx.frame);
                    flush_queue(); msx_run_frame(); audio_push(as, 0); ran++;
                }
            } else {
                acc += (double)(now - last) * 1e-9 * MSX_FPS; if (acc > 4) acc = 4;
                while (acc >= 1.0) { if (replay) apply_events((int)msx.frame); flush_queue(); msx_run_frame(); audio_push(NULL, 1); acc -= 1.0; ran++; }
            }
        }
        last = now;
        video_compose(vid);
        menu_draw(&menu, video_buf(vid));
        osd_draw(video_buf(vid));
        video_present(vid, S);   /* the latest frame on every display refresh (vsync) */
        if (!vsync_ok) SDL_DelayNS(2000000);
        else if (!ran && paused) SDL_DelayNS(1000000);
    }
    if (msx.trace) fprintf(stderr, "gui: %llu frames in %.2f s (%.2f fps), vsync %s, audio %s\n", (unsigned long long)(msx.frame - frame0),
                           (double)(SDL_GetTicksNS() - t0) * 1e-9, (double)(msx.frame - frame0) / ((double)(SDL_GetTicksNS() - t0) * 1e-9), vsync_ok ? "on" : "off", as ? "on" : "off");
    release_all();
    if (as) SDL_DestroyAudioStream(as);
    video_destroy(vid);
    SDL_DestroyRenderer(ren); SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}

int gui_dump_screen(const char *path, int w, int h, const Settings *s, const char *mode) {
    SDL_Surface *surf = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_XRGB8888);
    SDL_Renderer *ren = surf ? SDL_CreateSoftwareRenderer(surf) : NULL;
    if (!ren) { fprintf(stderr, "dump-screen: %s\n", SDL_GetError()); return -1; }
    Video *vid = video_create(ren);
    Settings cp = *s; Menu m; menu_init(&m, &cp);
    if (!strcmp(mode, "main")) menu_open(&m, MP_MAIN);
    else if (!strcmp(mode, "controls")) { menu_open(&m, MP_CONTROLS); m.sel = 2; m.col = 1; }
    else if (!strcmp(mode, "capture")) { menu_open(&m, MP_CONTROLS); m.sel = A_BTN_A; m.col = 1; m.capture = A_BTN_A; }
    else if (!strcmp(mode, "osd")) osd_set(60000, "F9 menu");
    video_compose(vid);
    menu_draw(&m, video_buf(vid)); osd_draw(video_buf(vid));
    video_present(vid, &cp);
    SDL_FlushRenderer(ren);
    int r = -1;
    if (surf->pitch == w * 4) r = msx_write_png(path, (const uint32_t *)surf->pixels, w, h);
    video_destroy(vid); SDL_DestroyRenderer(ren); SDL_DestroySurface(surf);
    return r;
}
