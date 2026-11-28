#!/bin/sh
# Cross-compile the Windows x64 build and zip it as dist/penguin-windows-x64.zip (exe + SDL3.dll, no ROM).
# Usage: tools/package-windows.sh [path/to/SDL3-x.y.z/x86_64-w64-mingw32]
# SDL3 mingw dev release (https://github.com/libsdl-org/SDL/releases) default: ~/.cache/penguin-adventure/deps/sdl3-mingw/SDL3-*/x86_64-w64-mingw32
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
sdl=${1:-$(ls -d "$HOME"/.cache/penguin-adventure/deps/sdl3-mingw/SDL3-*/x86_64-w64-mingw32 | tail -n1)}
bld="$root/build-win"
cmake -S "$root" -B "$bld" -DCMAKE_TOOLCHAIN_FILE="$root/cmake/toolchain-mingw64.cmake" -DSDL3_DIR="$sdl/lib/cmake/SDL3"
cmake --build "$bld" --target penguin -j"$(nproc)"
stage="$root/dist/penguin-windows-x64"
rm -rf "$stage" "$root/dist/penguin-windows-x64.zip"; mkdir -p "$stage"
cp "$bld/penguin.exe" "$bld/SDL3.dll" "$stage/"
cp "$sdl/../LICENSE.txt" "$stage/SDL3-LICENSE.txt"
cat > "$stage/README.txt" <<'EOT'
Penguin Adventure (MSX) - recompiled runtime, Windows x64.
The game ROM is NOT included. Put your own Penguin Adventure .rom next to penguin.exe
(or start from a folder containing it), or run: penguin.exe --rom path\to\game.rom
Options: --scale N, --fullscreen, --aspect.
Keys: cursor keys + Space/M = joystick, F10 pause, F11/Alt+Enter fullscreen, F12 quit.
SDL3.dll is SDL 3 (zlib license, see SDL3-LICENSE.txt).
EOT
(cd "$root/dist" && rm -f penguin-windows-x64.zip && zip -qr penguin-windows-x64.zip penguin-windows-x64)
echo "$root/dist/penguin-windows-x64.zip"; unzip -l "$root/dist/penguin-windows-x64.zip"
