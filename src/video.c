#include "video.h"
#include "msxrt.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

struct Video {
    SDL_Renderer *ren; SDL_Texture *tex; int tex_border, tex_filter;
    uint32_t buf[VID_H * VID_W];
};

Video *video_create(SDL_Renderer *ren) {
    Video *v = calloc(1, sizeof *v); if (!v) return NULL;
    v->ren = ren; v->tex_border = -1; v->tex_filter = -1;
    return v;
}
void video_destroy(Video *v) { if (!v) return; if (v->tex) SDL_DestroyTexture(v->tex); free(v); }
uint32_t *video_buf(Video *v) { return v->buf; }

void video_compose(Video *v) {
    uint32_t bd = vdp_backdrop();
    for (int i = 0; i < VID_W * VID_H; i++) v->buf[i] = bd;
    for (int y = 0; y < MSX_SCREEN_H; y++) memcpy(&v->buf[(VID_OY + y) * VID_W + VID_OX], msx.fb[y], MSX_SCREEN_W * 4);
}

static void image_size(const Settings *s, int *w, int *h) { *w = s->border ? VID_W : MSX_SCREEN_W; *h = s->border ? VID_H : MSX_SCREEN_H; }
static double par(const Settings *s) { return s->aspect == AS_TV ? TV_PAR : 1.0; }

void video_window_size(const Settings *s, int scale, int *w, int *h) {
    int iw, ih; image_size(s, &iw, &ih);
    *w = (int)lround(iw * par(s) * scale); *h = ih * scale;
}

/* destination rectangle (output pixels) and scale (output pixels per source row) */
static SDL_FRect dest_rect(const Settings *s, int ow, int oh, float *yscale) {
    int iw, ih; image_size(s, &iw, &ih);
    double lw = iw * par(s), lh = ih;
    double k = fmin(ow / lw, oh / lh);
    if (s->scale_mode == SC_INTEGER) { k = floor(k); if (k < 1) k = 1; }
    SDL_FRect r = {0, 0, (float)(lw * k), (float)(lh * k)};
    r.x = floorf(((float)ow - r.w) / 2); r.y = floorf(((float)oh - r.h) / 2);
    *yscale = (float)k;
    return r;
}

void video_present(Video *v, const Settings *s) {
    SDL_Renderer *ren = v->ren;
    int ow = 0, oh = 0; SDL_GetCurrentRenderOutputSize(ren, &ow, &oh);
    int iw, ih; image_size(s, &iw, &ih);
    int border = s->border ? 1 : 0;
    if (!v->tex || v->tex_border != border) {
        if (v->tex) SDL_DestroyTexture(v->tex);
        v->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, iw, ih);
        v->tex_border = border; v->tex_filter = -1;
    }
    if (!v->tex) return;
    if (v->tex_filter != s->filter) {
        SDL_SetTextureScaleMode(v->tex, s->filter == FI_SMOOTH ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
        v->tex_filter = s->filter;
    }
    const uint32_t *src = border ? v->buf : &v->buf[VID_OY * VID_W + VID_OX];
    SDL_UpdateTexture(v->tex, NULL, src, VID_W * 4);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    float k; SDL_FRect dst = dest_rect(s, ow, oh, &k);
    SDL_RenderTexture(ren, v->tex, NULL, &dst);
    if (s->filter == FI_SCANLINES && k >= 2.0f) {
        /* darken the lower part of every source row; strength grows with the scale */
        int a = (int)(k * 24.0f); if (a < 50) a = 50; if (a > 170) a = 170;
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, (Uint8)a);
        for (int r = 0; r < ih; r++) {
            float y0 = dst.y + roundf((float)r * k + k * 0.5f), y1 = dst.y + roundf((float)(r + 1) * k);
            SDL_FRect line = {dst.x, y0, dst.w, y1 - y0};
            SDL_RenderFillRect(ren, &line);
        }
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
    }
    SDL_RenderPresent(ren);
}
