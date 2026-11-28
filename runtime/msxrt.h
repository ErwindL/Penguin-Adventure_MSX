/* msxrt: MSX1 machine runtime (no SDL). Used by the interpreter and by recompiled code (phase 2b). */
#ifndef MSXRT_H
#define MSXRT_H
#include <stdint.h>
#include <stdio.h>
#include "z80.h"

#define MSX_CPU_HZ 3579545
#define MSX_FRAME_CYCLES 59736   /* NTSC: 3579545 / 60 */
#define MSX_SCREEN_W 256
#define MSX_SCREEN_H 192
#define MSX_AUDIO_HZ 44100
#define MSX_AUDIO_PER_FRAME 735
#define MSX_AUDIO_RING 65536

typedef struct {
    uint8_t vram[16384];
    uint8_t reg[8];
    uint8_t status;      /* bit7 F, bit6 5S, bit5 C, bits0-4 fifth sprite number */
    uint8_t latch, buf, data_latch;
    uint16_t addr;
} Vdp;

typedef struct { uint64_t ts; uint8_t reg, val; } PsgEvent;
typedef struct {
    uint8_t reg[16], sel;
    PsgEvent ev[4096]; int nev;
    /* synth state */
    uint32_t tcnt[3], tper[3]; uint8_t tout[3];
    uint32_t ncnt; uint32_t lfsr; uint8_t nout;
    uint32_t ecnt; int estep; int evol; int ehold, eatt, ealt, econt; int edir;
    double tickfrac;
} Psg;

typedef struct {
    Z80 cpu;
    uint8_t ram[65536];          /* only C000-FFFF visible; backing 64K */
    uint8_t bios[0x4000];        /* fake BIOS image (page 0) */
    uint8_t *rom; uint32_t rom_size, rom_mask;  /* rom_mask = banks-1 */
    uint8_t bank[4];             /* ASCII8: banks for 4000/6000/8000/A000 */
    uint32_t bank_changes;       /* number of mapper writes that changed a bank (diagnostics) */
    Vdp vdp; Psg psg;
    uint8_t keys[11];            /* bit set = pressed */
    uint8_t joy[2];              /* bit0 up 1 down 2 left 3 right 4 A 5 B, set = pressed */
    uint8_t ppi_c, ppi_a;
    uint32_t fb[MSX_SCREEN_H][MSX_SCREEN_W];  /* XRGB8888, rendered at each vblank */
    uint64_t frame;              /* vblanks so far */
    uint64_t next_vblank;
    uint8_t stop;                /* set when a vblank was processed; msx_run_frame returns */
    int16_t audio[MSX_AUDIO_RING]; uint32_t a_wr, a_rd;
    /* options / diagnostics */
    int trace, charset;          /* charset byte at 002Bh (0 = Japanese) */
    uint32_t unknown_bios;       /* count of unknown BIOS addresses hit */
    uint32_t bios_calls;
    uint8_t seen_bios[0x4000 / 8];
    FILE *log;
} MSX;
extern MSX msx;

/* machine */
int  msx_load_rom(const char *path);
void msx_reset(void);                    /* sets up RAM/hooks, calls cart INIT (4002h) by setting PC */
void msx_run_frame(void);                /* run until the next vblank has been processed (engine: rt_engine) */
void msx_sync(void);                     /* process scheduled events (recompiled code calls after adding cycles) */
int  msx_audio_read(int16_t *out, int max);

/* memory / io (through mapper); the interpreter and recompiled code use these */
uint8_t mem_read8(uint16_t a);
void    mem_write8(uint16_t a, uint8_t v);
static inline uint16_t mem_read16(uint16_t a) { return (uint16_t)(mem_read8(a) | mem_read8((uint16_t)(a + 1)) << 8); }
uint8_t io_in(uint16_t port);
void    io_out(uint16_t port, uint8_t v);

/* interpreter */
int  interp_step(void);                          /* one instruction (or IRQ accept / BIOS HLE) */
void interp_run_until(uint64_t cycles);

/* BIOS HLE: if addr is a BIOS entry, run C handler and RET. Returns 1 (always handles page 0). */
int  bios_hle(uint16_t addr);

/* VDP */
void vdp_write_data(uint8_t v);
void vdp_write_ctrl(uint8_t v);
uint8_t vdp_read_data(void);
uint8_t vdp_read_status(void);
void vdp_write_reg(int r, uint8_t v);
void vdp_render(void);
void vdp_set_read_addr(uint16_t a);
void vdp_set_write_addr(uint16_t a);

/* PSG */
void psg_write_reg(int r, uint8_t v);
uint8_t psg_read_reg(int r);
void psg_generate(int16_t *out, int n, uint64_t frame_start);

/* keyboard / joystick */
int  msx_key_by_name(const char *name, int *row, int *bit);  /* 0 ok, -1 unknown; also joy_* names */
void msx_key_set(const char *name, int down);
uint8_t msx_snsmat(int row);

/* savestates (state.c): frame boundaries only; the frontend does the file I/O */
enum { MSX_STATE_TRUNCATED = -1, MSX_STATE_BAD_MAGIC = -2, MSX_STATE_BAD_VERSION = -3, MSX_STATE_BAD_SIZE = -4, MSX_STATE_WRONG_ROM = -5 };
#include <stddef.h>
uint32_t msx_crc32(const uint8_t *p, size_t n);
uint32_t msx_rom_crc32(void);                          /* CRC32 of the loaded (power-of-two padded) ROM image */
size_t msx_state_size(void);                           /* bytes needed by msx_state_save */
size_t msx_state_save(uint8_t *buf, size_t cap);       /* returns bytes written, 0 if cap is too small */
int  msx_state_load(const uint8_t *buf, size_t len);   /* 0 ok, else MSX_STATE_*; the machine is untouched on error */
const char *msx_state_strerror(int err);
uint32_t vdp_backdrop(void);                           /* XRGB of the backdrop colour (R7 low nibble) */

/* images */
int msx_write_ppm(const char *path, const uint32_t *fb, int w, int h);
int msx_write_png(const char *path, const uint32_t *fb, int w, int h);
#endif
