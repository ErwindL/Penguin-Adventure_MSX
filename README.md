# Penguin Adventure — native port (static recompilation, in progress)

Bring your own ROM: `Penguin Adventure (1986)(Konami)(JP)[RC-743].rom` (ASCII8 dump, SHA-1 fa6c059e14092d023b1f9f2df28e482f966287db). The ROM is not part of this repository.

Status: phase 2a — runtime + Z80 interpreter (game runs emulated). Phase 2b adds the Z80→C recompiler.

```
Build: cmake -S . -B build && cmake --build build -j   (needs SDL3)
Run:   ./build/penguin [--rom file.rom] [--scale N] [--aspect] [--fullscreen] [--charset N] [--trace]
       (default ROM: first *.rom in cwd). F10 pause, F11/Alt+Enter fullscreen, F12 quit (Esc is the MSX key).
       Keys: arrows+space = cursor keys + joystick 1 (M = button B); F1-F5, letters etc. follow the MSX matrix.
Headless: ./build/penguin --headless --frames N --input script.txt
          [--dump-frame N:out.png|.ppm]... [--dump-ram N:file] [--wav out.wav] [--trace]
          Input script lines: "<frame> <key> down|up". Key names: 0-9, a-z, space, return, esc, tab, bs, del, ins,
          home, stop, select, left, up, down, right, shift, ctrl, graph, caps, code, f1-f5, joy_up/down/left/right/a/b.
Tests: ctest --test-dir build   (z80_unit; z80_zexdoc if ~/.cache/penguin-adventure/zexdoc.com exists; boot600 if a .rom is in the repo root)
```

See `docs/analysis.md` for the ROM analysis.
