/* Lockstep verification of the recompiled engine against the interpreter. */
#ifndef DIFF_H
#define DIFF_H
/* Runs `frames` vblanks with the interpreter (accepting IRQs/events only at the same block boundaries as the native
   code) and again with the recompiled engine, with the same input events; compares RAM, VRAM, VDP/PSG registers,
   mapper banks and CPU state (including cycles) at every vblank. Returns 0 when identical and coverage is complete. */
int diff_run(int frames, void (*apply)(int frame), void (*reset_events)(void));
#endif
