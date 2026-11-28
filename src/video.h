/* Video path of the frontend: composes the 256x192 image plus the MSX border into one buffer (overlays such as the menu
   are drawn into that buffer too), then presents it with the configured scale/aspect/filter. Works on any SDL_Renderer,
   so the headless --dump-screen path (software renderer on a surface) runs exactly the same code. */
#ifndef VIDEO_H
#define VIDEO_H
#include <SDL3/SDL.h>
#include "settings.h"

#define VID_W 284          /* visible area incl. border */
#define VID_H 212
#define VID_OX 14          /* position of the 256x192 image inside it */
#define VID_OY 10
#define TV_PAR (8.0 / 7.0) /* NTSC pixel aspect for aspect=tv */

typedef struct Video Video;
Video *video_create(SDL_Renderer *ren);
void video_destroy(Video *v);
uint32_t *video_buf(Video *v);                       /* VID_W x VID_H XRGB, stride VID_W; (VID_OX, VID_OY) is the image origin */
void video_compose(Video *v);                        /* msx.fb + border colour -> buffer (call before drawing overlays) */
void video_present(Video *v, const Settings *s);     /* upload, draw, present */
void video_window_size(const Settings *s, int scale, int *w, int *h);   /* window size for an integer scale factor */
#endif
