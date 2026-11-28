/* Frontend settings: settings.ini (key=value, '#' comments) in the SDL pref path, plus input bindings. */
#ifndef SETTINGS_H
#define SETTINGS_H
#include <SDL3/SDL.h>

enum { SC_INTEGER = 0, SC_FIT = 1 };
enum { AS_SQUARE = 0, AS_TV = 1 };
enum { FI_NONE = 0, FI_SCANLINES = 1, FI_SMOOTH = 2 };
/* bindable actions: joystick directions/buttons (also press the equivalent MSX key) and the pause/continue keys */
enum { A_UP, A_DOWN, A_LEFT, A_RIGHT, A_BTN_A, A_BTN_B, A_F1, A_F5, A_COUNT };
enum { PAD_NONE = 0, PAD_BUTTON = 1, PAD_AXIS = 2 };

typedef struct {
    SDL_Scancode key[2];          /* SDL_SCANCODE_UNKNOWN = unbound */
    int pad_kind, pad_id, pad_dir; /* button id (SDL_GamepadButton) or axis id (SDL_GamepadAxis) with dir -1/+1 */
} Bind;

typedef struct {
    int scale_mode, aspect, border, filter, fullscreen, volume, mute, slot;
    Bind bind[A_COUNT];
} Settings;

extern const char *const action_id[A_COUNT];      /* ini names: up down left right a b f1 f5 */
extern const char *const action_label[A_COUNT];   /* menu labels */

void settings_defaults(Settings *s);
void settings_load(Settings *s, const char *path);                 /* missing file/keys keep the current values */
int  settings_save(const Settings *s, const char *path);           /* 0 ok */
int  settings_set(Settings *s, const char *key, const char *val);  /* one key=value (ini or --set); 0 ok, -1 unknown/invalid */
void bind_defaults(Bind *b, int action);
void bind_name(const Bind *b, int col, char *out, size_t n);       /* col 0/1 keys, 2 pad; "-" when unbound */
const char *settings_path(void);                                   /* "<pref path>settings.ini" or NULL */
#endif
