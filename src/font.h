#ifndef FONT_H
#define FONT_H
#include <stdint.h>
#define FONT_PITCH 6   /* pixels per character */
#define FONT_LINE 10   /* suggested line height */
int  font_width(const char *s);
/* draw s (ASCII 32-127) with its top-left at x,y into an XRGB buffer of bw x bh pixels (row stride in pixels); clipped */
void font_text(uint32_t *buf, int stride, int bw, int bh, int x, int y, const char *s, uint32_t color);
#endif
