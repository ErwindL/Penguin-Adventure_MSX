/* In-app menu (F9) and on-screen messages, drawn into the video buffer with the built-in font. */
#ifndef MENU_H
#define MENU_H
#include "settings.h"

typedef enum { MC_NONE, MC_RESUME, MC_SAVE, MC_LOAD, MC_RESET, MC_QUIT, MC_FULLSCREEN, MC_CHANGED } MenuCmd;
enum { MP_MAIN, MP_CONTROLS };

typedef struct { int open, page, sel, col, capture; Settings *s; } Menu;

void menu_init(Menu *m, Settings *s);
void menu_open(Menu *m, int page);
void menu_close(Menu *m);
MenuCmd menu_key(Menu *m, SDL_Scancode sc);               /* menu open: arrows/Enter/Esc/Delete; also handles key capture */
MenuCmd menu_pad_button(Menu *m, int button);             /* menu open: d-pad/A/B; also capture of a gamepad button */
MenuCmd menu_pad_axis(Menu *m, int axis, int dir);        /* only used while capturing a gamepad binding */
void menu_draw(const Menu *m, uint32_t *buf);             /* buf = video buffer (VID_W stride) */

void osd_set(unsigned ms, const char *fmt, ...);          /* short on-screen message */
void osd_draw(uint32_t *buf);
#endif
