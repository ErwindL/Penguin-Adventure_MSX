#include "settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *const action_id[A_COUNT] = {"up", "down", "left", "right", "a", "b", "f1", "f5"};
const char *const action_label[A_COUNT] = {"Up", "Down", "Left", "Right", "Trigger", "Button B", "F1 pause", "F5 cont"};

void bind_defaults(Bind *b, int a) {
    memset(b, 0, sizeof *b);
    b->pad_kind = PAD_NONE;
    switch (a) {
    case A_UP: b->key[0] = SDL_SCANCODE_UP; b->pad_kind = PAD_BUTTON; b->pad_id = SDL_GAMEPAD_BUTTON_DPAD_UP; break;
    case A_DOWN: b->key[0] = SDL_SCANCODE_DOWN; b->pad_kind = PAD_BUTTON; b->pad_id = SDL_GAMEPAD_BUTTON_DPAD_DOWN; break;
    case A_LEFT: b->key[0] = SDL_SCANCODE_LEFT; b->pad_kind = PAD_BUTTON; b->pad_id = SDL_GAMEPAD_BUTTON_DPAD_LEFT; break;
    case A_RIGHT: b->key[0] = SDL_SCANCODE_RIGHT; b->pad_kind = PAD_BUTTON; b->pad_id = SDL_GAMEPAD_BUTTON_DPAD_RIGHT; break;
    case A_BTN_A: b->key[0] = SDL_SCANCODE_SPACE; b->pad_kind = PAD_BUTTON; b->pad_id = SDL_GAMEPAD_BUTTON_SOUTH; break;
    case A_BTN_B: b->key[0] = SDL_SCANCODE_M; b->pad_kind = PAD_BUTTON; b->pad_id = SDL_GAMEPAD_BUTTON_EAST; break;
    case A_F1: b->key[0] = SDL_SCANCODE_F1; break;
    case A_F5: b->key[0] = SDL_SCANCODE_F5; break;
    default: break;
    }
}
void settings_defaults(Settings *s) {
    memset(s, 0, sizeof *s);
    s->scale_mode = SC_INTEGER; s->aspect = AS_SQUARE; s->border = 1; s->filter = FI_NONE;
    s->fullscreen = 0; s->volume = 80; s->mute = 0; s->slot = 1;
    for (int a = 0; a < A_COUNT; a++) bind_defaults(&s->bind[a], a);
}

static const char *const SCALE_N[] = {"integer", "fit"}, *const ASPECT_N[] = {"square", "tv"}, *const FILTER_N[] = {"none", "scanlines", "smooth"};
static int pick(const char *v, const char *const *names, int n) { for (int i = 0; i < n; i++) if (!strcasecmp(v, names[i])) return i; return -1; }
static int boolean(const char *v) {
    if (!strcasecmp(v, "on") || !strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcmp(v, "1")) return 1;
    if (!strcasecmp(v, "off") || !strcasecmp(v, "false") || !strcasecmp(v, "no") || !strcmp(v, "0")) return 0;
    return -1;
}
static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

static int parse_key(const char *v, SDL_Scancode *out) {
    if (!*v || !strcmp(v, "-") || !strcasecmp(v, "none")) { *out = SDL_SCANCODE_UNKNOWN; return 0; }
    SDL_Scancode sc = SDL_GetScancodeFromName(v);
    if (sc == SDL_SCANCODE_UNKNOWN) return -1;
    *out = sc; return 0;
}
static int parse_pad(const char *v, Bind *b) {
    if (!*v || !strcmp(v, "-") || !strcasecmp(v, "none")) { b->pad_kind = PAD_NONE; return 0; }
    SDL_GamepadButton gb = SDL_GetGamepadButtonFromString(v);
    if (gb != SDL_GAMEPAD_BUTTON_INVALID) { b->pad_kind = PAD_BUTTON; b->pad_id = gb; return 0; }
    char t[32]; snprintf(t, sizeof t, "%s", v);
    size_t l = strlen(t); int dir = 0;
    if (l && (t[l - 1] == '+' || t[l - 1] == '-')) { dir = t[l - 1] == '+' ? 1 : -1; t[l - 1] = 0; }
    SDL_GamepadAxis ga = SDL_GetGamepadAxisFromString(t);
    if (dir && ga != SDL_GAMEPAD_AXIS_INVALID) { b->pad_kind = PAD_AXIS; b->pad_id = ga; b->pad_dir = dir; return 0; }
    return -1;
}
void bind_name(const Bind *b, int col, char *out, size_t n) {
    out[0] = 0;
    if (col < 2) { if (b->key[col] != SDL_SCANCODE_UNKNOWN) snprintf(out, n, "%s", SDL_GetScancodeName(b->key[col])); }
    else if (b->pad_kind == PAD_BUTTON) { const char *s = SDL_GetGamepadStringForButton((SDL_GamepadButton)b->pad_id); if (s) snprintf(out, n, "%s", s); }
    else if (b->pad_kind == PAD_AXIS) { const char *s = SDL_GetGamepadStringForAxis((SDL_GamepadAxis)b->pad_id); if (s) snprintf(out, n, "%s%c", s, b->pad_dir > 0 ? '+' : '-'); }
    if (!out[0]) snprintf(out, n, "-");
}

int settings_set(Settings *s, const char *key, const char *val) {
    int i;
    if (!strcasecmp(key, "scale")) { if ((i = pick(val, SCALE_N, 2)) < 0) return -1; s->scale_mode = i; return 0; }
    if (!strcasecmp(key, "aspect")) { if ((i = pick(val, ASPECT_N, 2)) < 0) return -1; s->aspect = i; return 0; }
    if (!strcasecmp(key, "filter")) { if ((i = pick(val, FILTER_N, 3)) < 0) return -1; s->filter = i; return 0; }
    if (!strcasecmp(key, "border")) { if ((i = boolean(val)) < 0) return -1; s->border = i; return 0; }
    if (!strcasecmp(key, "fullscreen")) { if ((i = boolean(val)) < 0) return -1; s->fullscreen = i; return 0; }
    if (!strcasecmp(key, "mute")) { if ((i = boolean(val)) < 0) return -1; s->mute = i; return 0; }
    if (!strcasecmp(key, "volume")) { char *e; long v = strtol(val, &e, 10); if (e == val) return -1; s->volume = (int)(v < 0 ? 0 : v > 100 ? 100 : v); return 0; }
    if (!strcasecmp(key, "slot")) { char *e; long v = strtol(val, &e, 10); if (e == val || v < 1 || v > 9) return -1; s->slot = (int)v; return 0; }
    if (!strncasecmp(key, "bind.", 5)) {
        for (int a = 0; a < A_COUNT; a++) if (!strcasecmp(key + 5, action_id[a])) {
            char buf[160]; snprintf(buf, sizeof buf, "%s", val);   /* "key1, key2, pad" */
            char *f[3] = {buf, "", ""}; char *c1 = strchr(buf, ',');
            if (c1) { *c1++ = 0; f[1] = c1; char *c2 = strchr(c1, ','); if (c2) { *c2++ = 0; f[2] = c2; } }
            Bind nb = s->bind[a];
            if (parse_key(trim(f[0]), &nb.key[0]) || parse_key(trim(f[1]), &nb.key[1]) || parse_pad(trim(f[2]), &nb)) return -1;
            s->bind[a] = nb; return 0;
        }
    }
    return -1;
}

const char *settings_path(void) {
    static char p[1024]; static int init;
    if (!init) {
        init = 1; char *pref = SDL_GetPrefPath("", "penguin-adventure");
        if (pref) { snprintf(p, sizeof p, "%ssettings.ini", pref); SDL_free(pref); }
    }
    return p[0] ? p : NULL;
}

void settings_load(Settings *s, const char *path) {
    FILE *f = path ? fopen(path, "r") : NULL; if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char *l = trim(line); if (!*l || *l == '#' || *l == ';') continue;
        char *eq = strchr(l, '='); if (!eq) continue;
        char *hash = strchr(eq + 1, '#'); if (hash) *hash = 0;   /* trailing comment */
        *eq = 0; settings_set(s, trim(l), trim(eq + 1));   /* unknown/invalid entries are ignored */
    }
    fclose(f);
}

int settings_save(const Settings *s, const char *path) {
    FILE *f = path ? fopen(path, "w") : NULL; if (!f) return -1;
    fprintf(f, "# penguin-adventure settings (key = value). Unknown keys are ignored, missing keys use the defaults.\n"
               "scale = %s          # integer | fit\naspect = %s         # square | tv (8:7 pixels)\nborder = %s\nfilter = %s        # none | scanlines | smooth\n"
               "fullscreen = %s\nvolume = %d             # 0-100\nmute = %s\nslot = %d               # savestate slot 1-9\n"
               "# bind.<action> = key1, key2, gamepad   (SDL scancode names; gamepad button like dpup/a/b/start or axis like leftx-/lefty+; - = none)\n",
            SCALE_N[s->scale_mode], ASPECT_N[s->aspect], s->border ? "on" : "off", FILTER_N[s->filter],
            s->fullscreen ? "on" : "off", s->volume, s->mute ? "on" : "off", s->slot);
    for (int a = 0; a < A_COUNT; a++) {
        char k0[40], k1[40], p[40];
        bind_name(&s->bind[a], 0, k0, sizeof k0); bind_name(&s->bind[a], 1, k1, sizeof k1); bind_name(&s->bind[a], 2, p, sizeof p);
        fprintf(f, "bind.%s = %s, %s, %s\n", action_id[a], k0, k1, p);
    }
    fclose(f); return 0;
}
