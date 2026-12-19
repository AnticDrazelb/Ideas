#!/bin/sh
# Instructions per frame on the iPod's instruction set (ARMv4T / ARM940T).
# Needs clang, ld.lld and qemu-arm (apt install qemu-user). Takes a few minutes:
# qemu logs every single instruction so they can be counted.
set -e
cd "$(dirname "$0")/.."
mkdir -p build/bench
SRC="src/gfx.c src/fx.c src/art.c src/player.c src/ui.c src/smart.c src/assets.c src/rt.c src/sim.c tools/bench.c"
count() {   # every instruction becomes its own translation block; count executions
  qemu-arm -one-insn-per-tb -d nochain,exec -D /dev/stderr "$1" 2>&1 >/dev/null | grep -c '^Trace'
}
build() {
  clang --target=armv4t-none-eabi -mcpu=arm940t -marm -mfloat-abi=soft -O2 -ffreestanding \
    -fno-builtin -nostdlib -static -fuse-ld=lld -Wl,-e,_start -Wl,--Ttext=0x10000 \
    -DBENCH -DSCEN=$1 -DN=$2 -o "build/bench/s$1_$2" $SRC
}
run() {     # scenario frames label
  build $1 0; build $1 $2
  a=$(count build/bench/s$1_0); b=$(count build/bench/s$1_$2)
  printf "%-40s %10d\n" "$3" $(( (b - a) / $2 )) > "build/bench/r$1_$2"
}
run 0 16 "home, idle" &
run 1 16 "Songs, spinning fast" &
run 2 16 "album carousel, moving" &
run 3 16 "Now Playing, steady" &
run 4 1 "Now Playing, track change (worst frame)" &
run 4 12 "Now Playing, crossfade (avg of 12)" &
run 5 8 "push transition (avg of 8)" &
wait
printf "%-40s %10s\n" "scenario" "instr/frame"
cat build/bench/r0_16 build/bench/r1_16 build/bench/r2_16 build/bench/r3_16 build/bench/r4_1 build/bench/r4_12 build/bench/r5_8
