/* Savestates: the whole machine (msx struct) as one blob, no SDL, no file I/O (the frontend writes the bytes).
   Only valid at frame boundaries (between msx_run_frame calls): the native code has fully unwound there, so CPU, RAM,
   VRAM, VDP, PSG (including the event timestamps), mapper banks, keys and cycle counters are everything needed to resume.
   Host pointers (ROM image, Z80 callbacks, log file) and the engine selection are not part of the state. */
#include "msxrt.h"
#include "engine.h"
#include <string.h>

#define STATE_VERSION 1
typedef struct { char magic[8]; uint32_t version, rom_crc, struct_size, engine, payload; } StateHdr;

uint32_t msx_crc32(const uint8_t *p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); }
    return ~c;
}
uint32_t msx_rom_crc32(void) { return msx_crc32(msx.rom, msx.rom_size); }

size_t msx_state_size(void) { return sizeof(StateHdr) + sizeof(MSX); }

size_t msx_state_save(uint8_t *buf, size_t cap) {
    if (cap < msx_state_size()) return 0;
    StateHdr h; memset(&h, 0, sizeof h);
    memcpy(h.magic, "PENGMSXS", 8); h.version = STATE_VERSION; h.rom_crc = msx_rom_crc32();
    h.struct_size = (uint32_t)sizeof(MSX); h.engine = (uint32_t)rt_engine; h.payload = (uint32_t)sizeof(MSX);
    memcpy(buf, &h, sizeof h);
    memcpy(buf + sizeof h, &msx, sizeof(MSX));
    return msx_state_size();
}

int msx_state_load(const uint8_t *buf, size_t len) {
    StateHdr h;
    if (len < sizeof h) return MSX_STATE_TRUNCATED;
    memcpy(&h, buf, sizeof h);
    if (memcmp(h.magic, "PENGMSXS", 8)) return MSX_STATE_BAD_MAGIC;
    if (h.version != STATE_VERSION) return MSX_STATE_BAD_VERSION;
    if (h.struct_size != sizeof(MSX) || h.payload != sizeof(MSX)) return MSX_STATE_BAD_SIZE;
    if (len < sizeof h + sizeof(MSX)) return MSX_STATE_TRUNCATED;
    if (h.rom_crc != msx_rom_crc32()) return MSX_STATE_WRONG_ROM;
    uint8_t *rom = msx.rom; uint32_t rs = msx.rom_size, rm = msx.rom_mask; FILE *lg = msx.log; int tr = msx.trace;
    Z80 c = msx.cpu;
    memcpy(&msx, buf + sizeof h, sizeof(MSX));
    msx.rom = rom; msx.rom_size = rs; msx.rom_mask = rm; msx.log = lg; msx.trace = tr;
    msx.cpu.ud = c.ud; msx.cpu.rd = c.rd; msx.cpu.wr = c.wr; msx.cpu.in = c.in; msx.cpu.out = c.out;
    msx.cpu.hook = c.hook; msx.cpu.event = c.event; msx.cpu.blockmode = c.blockmode;
    msx.a_rd = msx.a_wr;       /* drop queued audio */
    msx.stop = 0;
    return 0;
}
const char *msx_state_strerror(int e) {
    switch (e) {
    case 0: return "ok";
    case MSX_STATE_TRUNCATED: return "file is truncated";
    case MSX_STATE_BAD_MAGIC: return "not a savestate";
    case MSX_STATE_BAD_VERSION: return "unsupported state version";
    case MSX_STATE_BAD_SIZE: return "state from another build";
    case MSX_STATE_WRONG_ROM: return "state is for another ROM";
    default: return "unknown error";
    }
}
