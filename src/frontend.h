/* Shared between main.c (command line, scripts, recording, headless) and gui.c (window, audio, input, menu). */
#ifndef FRONTEND_H
#define FRONTEND_H
#include "settings.h"

void input_set(const char *name, int down);   /* the only way input reaches the machine (frame boundaries; recorded with --record) */
void apply_events(int frame);                 /* scripted input (--input / --replay) */
int  events_pending(void);
int  fe_recording(void);

typedef struct { int winscale, replay, speed; const char *settings_file; } GuiOpts;
int gui_run(Settings *s, const GuiOpts *o);
/* headless: render the frontend composite (border, filter, optional menu/OSD) into an offscreen surface and write a PNG.
   menu_mode: none | main | controls | capture | osd */
int gui_dump_screen(const char *path, int w, int h, const Settings *s, const char *menu_mode);
#endif
