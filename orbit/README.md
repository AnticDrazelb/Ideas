# ORBIT

*A modern interface for the iPod nano (2nd gen), written from scratch in
freestanding C, at the screen's real 176×132.*

The idea and the case for it are in `../orbit.md`. This folder is the thing itself.

**`index.html` is the simulator.** One file of about 120 KB with no network, no
dependencies and no build step at runtime. Open it in a browser. The core is the
same C that would run on the iPod, compiled to WebAssembly without Emscripten or a
libc. The page only copies the framebuffer to a canvas and turns pointer, key and
scroll events into wheel positions and button presses.

---

## Driving it

| | |
|---|---|
| **Drag around the wheel** | scroll. It's a real circular gesture, reported as absolute positions 0–95 per turn, the same as the iPod's wheel sensor |
| **Tap MENU / ⏮ / ⏭ / ⏯ on the wheel** | buttons (a tap that doesn't turn) |
| **Centre button**, <kbd>Enter</kbd> | select |
| <kbd>↑</kbd> <kbd>↓</kbd>, scroll wheel, trackpad | turn the wheel |
| <kbd>Esc</kbd> | menu / back |
| <kbd>Space</kbd> | play / pause |
| <kbd>←</kbd> <kbd>→</kbd> | previous / next |
| <kbd>H</kbd> | hold switch |

In Now Playing, the wheel sets the volume. Press select and it scrubs instead.

The library (10 artists, 13 albums, 96 songs) is fictional, and its covers are painted
procedurally by `src/sim.c`. Playback is a clock: no audio is decoded.

---

## Layout

```
src/
  orbit.h     the whole contract with a platform: input in, orbit_frame(), fb out
  plat.h      what the core asks of the platform (audio transport, the detent click)
  lib.h       the music library, as integer ids
  fx.[ch]     fixed point: Q8 positions, a 1024-step sine, damped springs at 4 ms ticks
  gfx.[ch]    RGB565 canvas: clip/translate stack, 3-channels-in-one-multiply blending,
              anti-aliased rounded rects, dithered gradients, bilinear scaled images,
              4-bit anti-aliased text with 1/16 px advances, ellipsis and fade edges
  art.[ch]    album art at any size (with a 24-entry LRU of half-size copies),
              the blurred Now Playing backdrop, accent-colour extraction
  player.[ch] queue, shuffle (Fisher–Yates that keeps the current song), repeat
  ui.c        views, springs, the wheel, every screen
  assets.[ch] generated: Inter at 10/13/18/36 px + 18 icons, as 4-bit masks
  rt.c        memset/memcpy/memmove. That's the entire libc.
  sim.c       the simulator platform: fictional catalogue, painted covers, fake clock
tools/
  mkassets.py rasterises the fonts and icons (Pillow + the Inter OTFs)
  build.sh    assets → wasm → ARM940T compile check → index.html
  shell.html  the simulator page (the wasm is inlined into it)
  shots.js    Playwright: drives every screen, saves the LCD at 3×
  bench.c/.sh counts ARM instructions per frame under qemu-arm
```

```
./tools/build.sh                 # needs clang (wasm32 + arm targets), lld, python3 + Pillow, node
node tools/shots.js build/shots  # needs Playwright
./tools/bench.sh                 # needs qemu-user; takes a few minutes
```

---

## Rules the code keeps

- **No floats anywhere in the core.** The ARM940T has no FPU. `build.sh` fails if
  any soft-float call shows up in the ARM objects.
- **No 64-bit division and few 32-bit ones.** The CPU has no divide instruction, so
  every `/` is a function call. Per-pixel loops use shifts.
- **No allocation.** Everything is static, sized up front.
- **Input only moves targets.** Springs move everything else. That's why every
  animation can be interrupted, and why a fast spin produces motion that catches up
  instead of a slideshow.
- **Colour is 8-bit until the last moment.** Animated colours mix at 8 bits per
  channel, and gradients and backdrops are ordered-dithered down to 565. That's why
  there's no banding.

---

## Numbers

Measured from the ARM940T build (`armv4t`, `-Os`; KB = 1024 bytes), which is a
compile check, not a bootable image:

| | |
|---|---|
| code + fonts + icons | 61 KB |
| static RAM | 229 KB: framebuffer 45 KB, two backdrops 91 KB, cover cache 75 KB, the rest small |
| **total** | **291 KB of the 512 KB Rockbox gives a plugin on this target** |

Instructions per frame, counted on the ARMv4T instruction set under qemu
(`tools/bench.sh`):

| scenario | first pass | now |
|---|---:|---:|
| home, idle | 427,550 | **397,825** |
| Songs, spinning fast | 670,289 | **567,755** |
| album carousel, moving | 3,807,178 | **1,929,717** |
| Now Playing, steady | 2,294,729 | **883,491** |
| Now Playing, track change (worst frame) | 5,937,904 | **2,746,624** |
| Now Playing, crossfade (avg of 12) | 3,640,491 | **1,958,670** |
| push transition (avg of 8) | 923,408 | **812,137** |

The first pass found two screens far heavier than the rest, and both were mostly
waste:
- The marquee's feathered edge did two software divisions per text pixel. It now
  does one per call.
- Shadows were painted in full under the covers that hide them.
- The carousel dimmed every cover with a second pass.
- Scaled images recomputed per-column sample positions on every row.
- Opaque full-screen blits went through the per-pixel blending path.
- Dither was computed per pixel instead of once per 4-pixel pattern.
- The backdrop did a full bilinear lookup per pixel instead of stepping across.

As a rough guide, at 192 MHz and a pessimistic 2 cycles per instruction, steady
screens take 4–9 ms. The heaviest motion (the carousel moving, the backdrop
crossfade) takes about 20 ms, so 30 fps holds, though not with much room to spare
during those few hundred milliseconds.

These are instruction counts, not timings. The real cost also includes SDRAM wait
states, the ARM940T's 4 KB caches and the LCD transfer, and none of those have been
measured on hardware.

---

## Status

**Done:** the interface, end to end, in the simulator. That's home with a live
now-playing card, artists, an album carousel, album track lists, all songs with
accelerated scrolling and a fast-scroll letter, Now Playing (blurred backdrop,
volume, scrubbing), settings (shuffle, repeat, accent colour, wheel clicks, reduce
motion), hold, and toasts. The core compiles cleanly for the target CPU and fits
its memory budget.

**Not done:** running on an iPod. The next step is `plat_rockbox.c`, a Rockbox
plugin that hosts this core. `../orbit.md` covers what it maps to, and what's
unknown until it runs on a real one.

Inter is © The Inter Project Authors, SIL Open Font License 1.1.
