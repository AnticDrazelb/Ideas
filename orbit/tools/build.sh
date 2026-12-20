#!/bin/sh
# Builds the simulator (one self-contained index.html) and compile-checks the
# core for the iPod's actual CPU.
set -e
cd "$(dirname "$0")/.."
CORE="src/gfx.c src/fx.c src/art.c src/player.c src/ui.c src/smart.c src/movie.c src/assets.c src/rt.c"
WARN="-Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers"

python3 tools/mkassets.py

# 1. WebAssembly for the browser simulator. No libc, no Emscripten: the same
#    freestanding C that would run on the iPod, plus src/sim.c.
mkdir -p build
clang --target=wasm32 -O2 -ffreestanding -nostdlib -fno-builtin-memset $WARN \
  -Wl,--no-entry -Wl,--allow-undefined -Wl,--export=memory -Wl,--strip-all \
  -Wl,-z,stack-size=65536 -Wl,--initial-memory=2097152 \
  -o build/orbit.wasm $CORE src/sim.c
echo "wasm   $(wc -c < build/orbit.wasm) bytes"

# 2. The core again, for the S5L8701's ARM940T (ARMv4T, no FPU, no divider).
#    This doesn't make a bootable image; it proves the code is target-clean and
#    measures how much of Rockbox's 512 KB plugin buffer it would take.
for f in $CORE; do
  clang --target=armv4t-none-eabi -mcpu=arm940t -marm -mfloat-abi=soft -Os -ffreestanding \
    -fno-builtin-memset $WARN -c "$f" -o "build/$(basename "$f" .c).o"
done
llvm-size -t build/*.o | tail -1 | awk '{printf "arm940t text %d  data %d  bss %d  (total %.1f KB)\n", $1, $2, $3, ($1+$2+$3)/1024}'
if llvm-nm build/*.o | grep -q " U .*float\| U __aeabi_[fd]"; then echo "FLOAT CODE IN CORE" >&2; exit 1; fi

node tools/inline.js
