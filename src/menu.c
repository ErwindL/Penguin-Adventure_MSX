#include "menu.h"
#include "font.h"
#include "video.h"
#include "msxrt.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum { I_RESUME, I_SCALE, I_ASPECT, I_BORDER, I_FILTER, I_FULLSCREEN, I_VOLUME, I_MUTE, I_CONTROLS, I_SAVE, I_LOAD, I_SLOT, I_RESET, I_QUIT, I_COUNT };
static const char *const ITEM[I_COUNT] = {"Resume", "Scale", "Aspect", "Border", "Filter", "Fullscreen", "Volume", "Mute", "Controls",
                                          "Save state", "Load state", "State slot", "Reset", "Quit"};
static const char *const SCALE_V[] = {"integer", "fit"}, *const ASPECT_V[] = {"square", "tv 8:7"}, *const FILTER_V[] = {"none", "scanlines", "smooth"};
#define CTRL_DEFAULTS A_COUNT
#define CTRL_BACK (A_COUNT + 1)

static unsigned osd_until; static char osd_text[64];

void menu_init(Menu *m, Settings *s) { memset(m, 0, sizeof *m); m->s = s; m->capture = -1; }
void menu_open(Menu *m, int page) { m->open = 1; m->page = page; m->sel = 0; m->col = 0; m->capture = -1; }
void menu_close(Menu *m) { m->open = 0; m->capture = -1; }

static int wrap(int v, int n) { return (v % n + n) % n; }
static int is_reserved(SDL_Scancode sc) { return sc >= SDL_SCANCODE_F6 && sc <= SDL_SCANCODE_F12; }

/* left/right (dir -1/+1) or Enter (dir 0 = +1) on a main-menu item */
static MenuCmd adjust(Menu *m, int item, int dir, int enter) {
    Settings *s = m->s; int d = dir ? dir : 1;
    switch (item) {
    case I_SCALE: s->scale_mode = wrap(s->scale_mode + d, 2); return MC_CHANGED;
    case I_ASPECT: s->aspect = wrap(s->aspect + d, 2); return MC_CHANGED;
    case I_BORDER: s->border = !s->border; return MC_CHANGED;
    case I_FILTER: s->filter = wrap(s->filter + d, 3); return MC_CHANGED;
    case I_FULLSCREEN: return MC_FULLSCREEN;
    case I_VOLUME: if (enter) return MC_NONE; s->volume += 5 * d; if (s->volume < 0) s->volume = 0; if (s->volume > 100) s->volume = 100; return MC_CHANGED;
    case I_MUTE: s->mute = !s->mute; return MC_CHANGED;
    case I_SLOT: s->slot = wrap(s->slot - 1 + d, 9) + 1; return MC_CHANGED;
    default: break;
    }
    if (!enter) return MC_NONE;
    switch (item) {
    case I_RESUME: return MC_RESUME;
    case I_CONTROLS: m->page = MP_CONTROLS; m->sel = 0; m->col = 0; return MC_NONE;
    case I_SAVE: return MC_SAVE;
    case I_LOAD: return MC_LOAD;
    case I_RESET: return MC_RESET;
    case I_QUIT: return MC_QUIT;
    default: return MC_NONE;
    }
}

static void unbind_key(Settings *s, SDL_Scancode sc) {
    for (int a = 0; a < A_COUNT; a++) for (int k = 0; k < 2; k++) if (s->bind[a].key[k] == sc) s->bind[a].key[k] = SDL_SCANCODE_UNKNOWN;
}
static MenuCmd capture_done(Menu *m) { m->capture = -1; return MC_CHANGED; }

MenuCmd menu_key(Menu *m, SDL_Scancode sc) {
    Settings *s = m->s;
    if (m->capture >= 0) {
        if (sc == SDL_SCANCODE_ESCAPE) { m->capture = -1; return MC_NONE; }
        if (m->col > 1) return MC_NONE;                       /* waiting for a gamepad button/axis */
        if (is_reserved(sc)) { osd_set(2000, "%s is reserved", SDL_GetScancodeName(sc)); return MC_NONE; }
        unbind_key(s, sc);
        s->bind[m->capture].key[m->col] = sc;
        return capture_done(m);
    }
    int n = m->page == MP_MAIN ? I_COUNT : A_COUNT + 2;
    switch (sc) {
    case SDL_SCANCODE_UP: m->sel = wrap(m->sel - 1, n); return MC_NONE;
    case SDL_SCANCODE_DOWN: m->sel = wrap(m->sel + 1, n); return MC_NONE;
    case SDL_SCANCODE_ESCAPE:
        if (m->page == MP_CONTROLS) { m->page = MP_MAIN; m->sel = I_CONTROLS; return MC_NONE; }
        return MC_RESUME;
    default: break;
    }
    if (m->page == MP_MAIN) {
        if (sc == SDL_SCANCODE_LEFT) return adjust(m, m->sel, -1, 0);
        if (sc == SDL_SCANCODE_RIGHT) return adjust(m, m->sel, 1, 0);
        if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) return adjust(m, m->sel, 0, 1);
        return MC_NONE;
    }
    if (sc == SDL_SCANCODE_LEFT && m->sel < A_COUNT) { m->col = wrap(m->col - 1, 3); return MC_NONE; }
    if (sc == SDL_SCANCODE_RIGHT && m->sel < A_COUNT) { m->col = wrap(m->col + 1, 3); return MC_NONE; }
    if ((sc == SDL_SCANCODE_DELETE || sc == SDL_SCANCODE_BACKSPACE) && m->sel < A_COUNT) {
        Bind *b = &s->bind[m->sel];
        if (m->col < 2) b->key[m->col] = SDL_SCANCODE_UNKNOWN; else b->pad_kind = PAD_NONE;
        return MC_CHANGED;
    }
    if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER) {
        if (m->sel < A_COUNT) { m->capture = m->sel; return MC_NONE; }
        if (m->sel == CTRL_DEFAULTS) { for (int a = 0; a < A_COUNT; a++) bind_defaults(&s->bind[a], a); return MC_CHANGED; }
        m->page = MP_MAIN; m->sel = I_CONTROLS; return MC_NONE;
    }
    return MC_NONE;
}

MenuCmd menu_pad_button(Menu *m, int b) {
    if (m->capture >= 0) {
        if (m->col != 2) return MC_NONE;
        Bind *bd = &m->s->bind[m->capture]; bd->pad_kind = PAD_BUTTON; bd->pad_id = b; bd->pad_dir = 0;
        return capture_done(m);
    }
    switch (b) {
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return menu_key(m, SDL_SCANCODE_UP);
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return menu_key(m, SDL_SCANCODE_DOWN);
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return menu_key(m, SDL_SCANCODE_LEFT);
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return menu_key(m, SDL_SCANCODE_RIGHT);
    case SDL_GAMEPAD_BUTTON_SOUTH: return menu_key(m, SDL_SCANCODE_RETURN);
    case SDL_GAMEPAD_BUTTON_EAST: return menu_key(m, SDL_SCANCODE_ESCAPE);
    default: return MC_NONE;
    }
}
MenuCmd menu_pad_axis(Menu *m, int axis, int dir) {
    if (m->capture < 0 || m->col != 2) return MC_NONE;
    Bind *bd = &m->s->bind[m->capture]; bd->pad_kind = PAD_AXIS; bd->pad_id = axis; bd->pad_dir = dir;
    return capture_done(m);
}

/* ---- drawing ---- */
#define OX VID_OX
#define OY VID_OY
static const uint32_t COL_TEXT = 0xFFFFFF, COL_TITLE = 0xFFE060, COL_SEL = 0x2E3FB5, COL_DIM = 0xA0A0B0, COL_HINT = 0x80C0FF;

static void fill(uint32_t *buf, int x, int y, int w, int h, uint32_t c) {
    for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) if (i >= 0 && j >= 0 && i < VID_W && j < VID_H) buf[j * VID_W + i] = c;
}
static void text(uint32_t *buf, int x, int y, const char *s, uint32_t c) { font_text(buf, VID_W, VID_W, VID_H, x, y, s, c); }

static void draw_main(const Menu *m, uint32_t *buf) {
    const Settings *s = m->s; char v[32];
    text(buf, OX + 8, OY + 5, "PENGUIN ADVENTURE  -  MENU", COL_TITLE);
    for (int i = 0; i < I_COUNT; i++) {
        int y = OY + 18 + i * FONT_LINE;
        if (i == m->sel) fill(buf, OX + 4, y - 1, 248, FONT_LINE - 1, COL_SEL);
        text(buf, OX + 10, y, ITEM[i], COL_TEXT);
        v[0] = 0;
        switch (i) {
        case I_SCALE: snprintf(v, sizeof v, "%s", SCALE_V[s->scale_mode]); break;
        case I_ASPECT: snprintf(v, sizeof v, "%s", ASPECT_V[s->aspect]); break;
        case I_BORDER: snprintf(v, sizeof v, "%s", s->border ? "on" : "off"); break;
        case I_FILTER: snprintf(v, sizeof v, "%s", FILTER_V[s->filter]); break;
        case I_FULLSCREEN: snprintf(v, sizeof v, "%s", s->fullscreen ? "on" : "off"); break;
        case I_VOLUME: snprintf(v, sizeof v, "%d%%", s->volume); break;
        case I_MUTE: snprintf(v, sizeof v, "%s", s->mute ? "on" : "off"); break;
        case I_SLOT: snprintf(v, sizeof v, "%d", s->slot); break;
        default: break;
        }
        if (v[0]) text(buf, OX + 120, y, v, i == m->sel ? COL_TEXT : COL_DIM);
    }
    text(buf, OX + 8, OY + 18 + I_COUNT * FONT_LINE + 6, "Arrows+Enter, Esc closes. F6/F7 save/load", COL_HINT);
}

static void draw_controls(const Menu *m, uint32_t *buf) {
    const int X0 = OX + 6, LAB = 9 * FONT_PITCH, CW = 10 * FONT_PITCH;
    text(buf, OX + 8, OY + 5, "CONTROLS", COL_TITLE);
    text(buf, X0 + LAB, OY + 17, "Key 1", COL_DIM); text(buf, X0 + LAB + CW, OY + 17, "Key 2", COL_DIM); text(buf, X0 + LAB + 2 * CW, OY + 17, "Gamepad", COL_DIM);
    for (int a = 0; a < A_COUNT; a++) {
        int y = OY + 29 + a * FONT_LINE;
        text(buf, X0, y, action_label[a], a == m->sel ? COL_TEXT : COL_DIM);
        for (int c = 0; c < 3; c++) {
            char n[40], t[11]; bind_name(&m->s->bind[a], c, n, sizeof n);
            snprintf(t, sizeof t, "%.9s", n);
            int x = X0 + LAB + c * CW;
            int cur = a == m->sel && c == m->col;
            if (cur) fill(buf, x - 2, y - 1, CW - 2, FONT_LINE - 1, COL_SEL);
            if (cur && m->capture == a) text(buf, x, y, (SDL_GetTicks() / 400) & 1 ? "press..." : "", COL_TITLE);
            else text(buf, x, y, t, cur ? COL_TEXT : COL_DIM);
        }
    }
    int y = OY + 29 + A_COUNT * FONT_LINE + 4;
    for (int i = 0; i < 2; i++) {
        int idx = A_COUNT + i;
        if (m->sel == idx) fill(buf, OX + 4, y + i * FONT_LINE - 1, 248, FONT_LINE - 1, COL_SEL);
        text(buf, X0 + 4, y + i * FONT_LINE, i ? "Back" : "Reset to defaults", COL_TEXT);
    }
    if (m->capture >= 0) text(buf, OX + 8, OY + 172, m->col < 2 ? "Press a key. Esc cancels." : "Press a pad button/stick. Esc cancels.", COL_HINT);
    else text(buf, OX + 8, OY + 172, "Enter: change  Del: clear  Esc: back", COL_HINT);
}

void menu_draw(const Menu *m, uint32_t *buf) {
    if (!m->open) return;
    for (int i = 0; i < VID_W * VID_H; i++) buf[i] = (buf[i] >> 3) & 0x1F1F1F;   /* dim to an eighth */
    if (m->page == MP_MAIN) draw_main(m, buf); else draw_controls(m, buf);
}

void osd_set(unsigned ms, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(osd_text, sizeof osd_text, fmt, ap); va_end(ap);
    osd_until = (unsigned)SDL_GetTicks() + ms;
}
void osd_draw(uint32_t *buf) {
    if (!osd_text[0] || (int)(osd_until - (unsigned)SDL_GetTicks()) <= 0) return;
    fill(buf, OX, OY + MSX_SCREEN_H - 11, 256, 11, 0x000000);
    text(buf, OX + 4, OY + MSX_SCREEN_H - 10, osd_text, 0xFFFFFF);
}
