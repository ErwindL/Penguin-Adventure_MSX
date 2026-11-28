#include "msxrt.h"
#include <stdlib.h>

int msx_write_ppm(const char *path, const uint32_t *fb, int w, int h) {
    FILE *f = fopen(path, "wb"); if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) { uint8_t c[3] = {(uint8_t)(fb[i] >> 16), (uint8_t)(fb[i] >> 8), (uint8_t)fb[i]}; fwrite(c, 1, 3, f); }
    fclose(f); return 0;
}
static uint32_t crc_t[256]; static int crc_i;
static uint32_t crc(uint32_t c, const uint8_t *d, size_t n) {
    if (!crc_i) { for (uint32_t i = 0; i < 256; i++) { uint32_t x = i; for (int k = 0; k < 8; k++) x = x & 1 ? 0xEDB88320u ^ (x >> 1) : x >> 1; crc_t[i] = x; } crc_i = 1; }
    c = ~c; while (n--) c = crc_t[(c ^ *d++) & 255] ^ (c >> 8); return ~c;
}
static void be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v; }
static void chunk(FILE *f, const char *t, const uint8_t *d, uint32_t n) {
    uint8_t h[8]; be32(h, n); for (int i = 0; i < 4; i++) h[4 + i] = (uint8_t)t[i];
    fwrite(h, 1, 8, f); if (n) fwrite(d, 1, n, f);
    uint32_t c = crc(0, h + 4, 4); c = crc(c, d, n);
    uint8_t cb[4]; be32(cb, c); fwrite(cb, 1, 4, f);
}
int msx_write_png(const char *path, const uint32_t *fb, int w, int h) {
    size_t raw = (size_t)(w * 3 + 1) * h;
    uint8_t *r = malloc(raw); size_t o = 0;
    for (int y = 0; y < h; y++) { r[o++] = 0; for (int x = 0; x < w; x++) { uint32_t p = fb[y * w + x]; r[o++] = p >> 16; r[o++] = p >> 8; r[o++] = (uint8_t)p; } }
    size_t nblk = (raw + 65534) / 65535;
    uint8_t *z = malloc(raw + nblk * 5 + 6); size_t zo = 0;
    z[zo++] = 0x78; z[zo++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw; i += 65535) {
        size_t n = raw - i < 65535 ? raw - i : 65535;
        z[zo++] = (i + n >= raw); z[zo++] = n & 255; z[zo++] = n >> 8; z[zo++] = ~n & 255; z[zo++] = (~n >> 8) & 255;
        for (size_t k = 0; k < n; k++) { a = (a + r[i + k]) % 65521; b = (b + a) % 65521; z[zo++] = r[i + k]; }
    }
    be32(z + zo, b << 16 | a); zo += 4;
    FILE *f = fopen(path, "wb"); if (!f) { free(r); free(z); return -1; }
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10}; fwrite(sig, 1, 8, f);
    uint8_t ih[13]; be32(ih, w); be32(ih + 4, h); ih[8] = 8; ih[9] = 2; ih[10] = ih[11] = ih[12] = 0;
    chunk(f, "IHDR", ih, 13); chunk(f, "IDAT", z, (uint32_t)zo); chunk(f, "IEND", NULL, 0);
    fclose(f); free(r); free(z); return 0;
}
