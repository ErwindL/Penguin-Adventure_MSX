# Penguin Adventure — native port (static recompilation, in progress)

<p align="center">
  <img src="docs/images/title.png" width="420" alt="Title screen">
  <img src="docs/images/gameplay.png" width="420" alt="Gameplay">
</p>

Bring your own ROM: `Penguin Adventure (1986)(Konami)(JP)[RC-743].rom` (ASCII8 dump, SHA-1 fa6c059e14092d023b1f9f2df28e482f966287db). The ROM is not part of this repository.

Status: playable on Linux and Windows. The game runs on statically recompiled C code (Z80→C), verified per frame against the built-in interpreter (82.8% of the code covered by lockstep tests).

```
Build: cmake -S . -B build && cmake --build build -j   (needs SDL3)
Run:   ./build/penguin [--rom file.rom] [--scale N|integer|fit] [--aspect [square|tv]] [--border on|off]
       [--filter none|scanlines|smooth] [--fullscreen] [--volume 0-100] [--mute] [--set key=value] [--charset N] [--trace]
       --scale N is the initial window size factor (not saved); --aspect alone = --scale fit.
       (default ROM: first *.rom in cwd, then next to the executable)

Hotkeys:  F9 menu (pauses) | F10 pause | F11 or Alt+Enter fullscreen | F12 quit
          F6 save state | F7 load state | F8 next slot (1-9) | Esc is the MSX Esc key
Default controls: arrows = joystick + cursor keys, Space = trigger, M = button B, F1/F5 and letters = MSX keys;
          gamepad d-pad = directions, A = trigger, B = button B. All remappable in the menu (Controls).
Menu: Resume, Scale, Aspect, Border, Filter, Fullscreen, Volume, Mute, Controls, Save state, Load state, State slot,
      Reset, Quit. Arrows/Enter/Esc or gamepad d-pad/A/B. In Controls: Enter = capture, Del = clear, Esc cancels.

Settings: settings.ini in the SDL pref dir (Linux ~/.local/share/penguin-adventure/, Windows %APPDATA%\penguin-adventure\).
  key = value, '#' comments, unknown keys ignored, missing keys use defaults. CLI flags override; changes in the menu are saved.
  scale = integer|fit        aspect = square|tv (8:7)     border = on|off      filter = none|scanlines|smooth
  fullscreen = on|off        volume = 0-100 (default 80)  mute = on|off        slot = 1-9
  bind.<up|down|left|right|a|b|f1|f5> = key1, key2, gamepad   (SDL scancode names; gamepad button e.g. dpup/a/b/start or
                                                               axis like leftx-/lefty+; '-' = none)
Savestates: <pref dir>/state/<ROM CRC32>/state<N>.sav; refused when the ROM, format version or build differ.
  Loading and Reset are disabled while --record or a --replay is running (keeps recordings replay-exact).
Headless frontend picture: --headless --frames N --dump-screen N:out.png [--screen-size WxH] [--set filter=scanlines]
  [--screen-menu none|main|controls|capture|osd]   (same video path as the window, into an offscreen surface)
Headless: ./build/penguin --headless --frames N --input script.txt
          [--dump-frame N:out.png|.ppm]... [--dump-ram N:file] [--wav out.wav] [--trace]
          Input script lines: "<frame> <key> down|up". Key names: 0-9, a-z, space, return, esc, tab, bs, del, ins,
          home, stop, select, left, up, down, right, shift, ctrl, graph, caps, code, f1-f5, joy_up/down/left/right/a/b.
Tests: ctest --test-dir build   (savestate; z80_unit; z80_zexdoc if ~/.cache/penguin-adventure/zexdoc.com exists; boot600 if a .rom is in the repo root)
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
