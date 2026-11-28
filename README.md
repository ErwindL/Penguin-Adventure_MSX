# Penguin Adventure — native port (static recompilation, in progress)

Bring your own ROM: `Penguin Adventure (1986)(Konami)(JP)[RC-743].rom` (ASCII8 dump, SHA-1 fa6c059e14092d023b1f9f2df28e482f966287db). The ROM is not part of this repository.

Status: phase 2b — the game runs on statically recompiled C code (Z80→C), verified per frame against the built-in interpreter.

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

## Recompiler
```
Engines: ./build/penguin --engine interp|recomp   (default recomp when a ROM was found at configure time)
Build:   cmake -S . -B build [-DPENGUIN_ROM=path.rom] && cmake --build build -j
         The ROM is recompiled to C by tools/recomp/recomp.py into build/generated at build time (never committed);
         without a ROM at configure time only the interpreter is built.
Verify:  ./build/penguin --headless --diff --frames 9000 --input tests/input_play.txt   (interpreter vs recompiled, per vblank)
         ctest: diff_recomp, blocks_random (random-state block test), plus z80_unit, boot600, z80_zexdoc
         cmake -DPENGUIN_TRACE=ON gives per-block-boundary tracing in --diff (slow, for debugging)
Input script: "<frame> <key> down|up", also "<frame> poke <hex addr> <hex val>" (RAM write, for tests)
```

## Recording play sessions (regression tests)
```
Record:   ./build/penguin --record tests/recordings/<name>.txt     (play normally; the file is written on exit: window close, F12 or Ctrl+C)
          Each MSX key/joystick change is stored as "<frame> <key> down|up", applied only at frame boundaries, so playback is exact.
Replay:   ./build/penguin --replay tests/recordings/<name>.txt [--speed N]   (watch it; N = fast-forward factor; live input is ignored until the script ends)
Regression tests: every tests/recordings/*.txt is registered as ctest "diff_<name>" (interpreter vs recompiled, last event frame + 300 frames) the next time cmake runs.
Coverage: ./build/penguin --headless --frames N --input rec.txt --coverage-out rec.cov    (recompiled engine; lists executed native block labels)
          python3 -I tools/coverage.py [--missing] a.cov b.cov | dir/     (merged executed/total labels, per ROM bank)
```

## Windows build (cross-compiled from Linux)

Needs mingw-w64 (x86_64-w64-mingw32-gcc), the host python3, and the SDL3 mingw development
release (SDL3-devel-3.x.y-mingw.tar.gz from https://github.com/libsdl-org/SDL/releases),
extracted into its own directory.

    cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw64.cmake \
          -DSDL3_DIR=<SDL3-x.y.z>/x86_64-w64-mingw32/lib/cmake/SDL3
    cmake --build build-win -j

This gives build-win/penguin.exe with SDL3.dll next to it. libgcc and the C runtime are linked
statically, so only SDL3.dll is needed. Headless tests also run under wine:
`wine build-win/penguin.exe --headless --diff --frames 3000 --input tests/input_play.txt`.

Package: `tools/package-windows.sh [<SDL3>/x86_64-w64-mingw32]` builds and writes
dist/penguin-windows-x64.zip (exe, SDL3.dll, SDL3 zlib licence, short readme). The ROM is not
included. Without --rom, penguin looks for *.rom in the current directory and then in the
directory of the exe.

See `docs/analysis.md` for the ROM analysis.
