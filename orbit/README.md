# ORBIT

*A modern interface for the iPod nano (2nd gen), written from scratch in
freestanding C, at the screen's real 176×132.*

The idea and the case for it are in `../orbit.md`. This folder is the thing itself.

**To put it on your iPod, see [`INSTALL.md`](INSTALL.md).** ORBIT runs as a Rockbox
plugin. `dist/` holds an installer for an iPod that already runs Rockbox (it finds
the version and copies the matching build), and a complete Rockbox for the nano 2G
with ORBIT included.

**`index.html` is the simulator.** One file of about 190 KB with no network, no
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
| **Centre button**, <kbd>Enter</kbd> | select; in Now Playing, scrub |
| <kbd>↑</kbd> <kbd>↓</kbd>, scroll wheel, trackpad | turn the wheel |
| <kbd>Esc</kbd> | menu / back |
| <kbd>Space</kbd> | play / pause, or carry on where the music stopped |
| hold <kbd>Space</kbd> (hold ⏯) | the options: Play Next, Add to Up Next, Add to Playlist, Up Next, Go to Album or Artist, Delete, Sleep Timer, Switch Off |
| <kbd>→</kbd> (⏭) | open, like the centre button; in Now Playing, the next song, and held, fast-forward |
| <kbd>←</kbd> (⏮) | back, like MENU; in Now Playing, the previous song, and held, rewind |
| <kbd>H</kbd> | hold switch |

In Now Playing, the wheel sets the volume a notch (a sixteenth of a turn) at a time,
so a brush, a resting thumb or the wobble of a button press changes nothing. Press
select and it scrubs instead; the song only jumps if you turned.

Everything works without the centre button, which wears out on old iPods: ⏭ opens
what's selected, ⏮ goes back, and holding ⏯ brings up the options for the song,
album or artist selected (or the song playing).

Open `index.html?dupes` for a library with duplicate songs in it, to try
Settings > Remove duplicates.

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
  movie.[ch]  films: the file format, and decoding a frame (or seeking) from the platform's reads
  sim.c       the simulator platform: fictional catalogue, painted covers, fake clock, a demo film
rockbox/
  orbit_rb.c  the iPod platform, as a Rockbox plugin: wheel and buttons in, LCD out,
              the library from Rockbox's database, playback through Rockbox's
              playlist and settings, cover art (iTunes' ArtworkDB, folder
              images, or embedded in MP3/FLAC/MP4/Ogg/Opus, read by ORBIT
              itself where Rockbox can't) with a disk cache. Builds against Rockbox 3.15, 4.0 and current.
  orbit.make, SOURCES   the plugin's build rules inside Rockbox's tree
  add-to-rockbox.sh     copies ORBIT into a Rockbox checkout and registers it
  test/       automated tests that drive ORBIT in Rockbox's own simulator
dist/
  orbit-installer/               orbit.rock for Rockbox 3.15, 4.0 and dev, and
                                 installers (Mac, Windows, Linux) that pick the
                                 one matching the iPod
  orbit-installer.zip            the same, zipped
  orbit-rockbox-ipodnano2g.zip   Rockbox for the nano 2G with orbit.rock (see INSTALL.md)
tools/
  mkassets.py rasterises the fonts and icons (Pillow + the Inter OTFs)
  film.js     the film converter (picture encoder, subtitles, the sound copied out of an MP4)
  film-shell.html  film.html, the converter page (film.js is inlined into it)
  mkfilm.js   the same from the command line, with ffmpeg reading the film (for tests)
  mkdemo.sh   the simulator's demo film, demo.orbf
  build.sh    assets → wasm → ARM940T compile check → index.html
  shell.html  the simulator page (the wasm is inlined into it)
  shots.js    Playwright: drives every screen, saves the LCD at 3×
  coretest.js node: drives the wasm core through the wheel and buttons and
              checks what it does (volume, seeking, Now Playing, navigation)
  bench.c/.sh counts ARM instructions per frame under qemu-arm
```

```
./tools/build.sh                 # needs clang (wasm32 + arm targets), lld, python3 + Pillow, node
node tools/shots.js build/shots  # needs Playwright
node tools/coretest.js           # after build.sh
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

**On the iPod** (the real plugin, built with Rockbox's toolchain; the drawing code
at `-O2`, the screens' logic and the Rockbox side at `-Os`): `orbit.rock` takes
165 KB of code, fonts and EQ curves and 136 KB of static RAM, 302 KB of the 512 KB
plugin buffer in all (295 KB for Rockbox 3.15; the packaging refuses a build over
304 KB, and the simulator tests run with only what's left past that). The device build uses 64 px covers, no second backdrop (Now Playing fades in
from black instead of crossfading), 8 half-size covers in RAM, and draws each frame
straight into Rockbox's own frame buffer rather than keeping a copy of the screen.
The rest of the buffer holds the library (about 1,150 songs, more than a full
4 GB nano holds; 1,050 on 3.15, which also keeps ORBIT's own copy of the queue),
six 64 px covers and the JPEG decoder's workspace, which deleting songs, and a
film's picture, borrow while they work.

The core on its own, measured from the ARM940T compile check (`armv4t`, `-Os`; KB = 1024
bytes) with the simulator's settings:

| | |
|---|---|
| code + fonts + icons | 90 KB |
| static RAM | 235 KB: framebuffer 45 KB, two backdrops 91 KB, cover cache 75 KB, the rest 24 KB |
| **total** | **325 KB of the 512 KB Rockbox gives a plugin on this target** |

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

**Done:**
- The interface, end to end:
  - home with a live now-playing card, artists, an album carousel, album track
    lists, and all songs with accelerated scrolling, a fast-scroll letter, and
    a letter a click when spun fast
  - Now Playing (blurred backdrop, volume in notches, scrubbing, hold ⏮ ⏭ to
    rewind and fast-forward), always one press from home
  - settings (shuffle, repeat, crossfade, Sound Check, EQ, Gramophone mode,
    light or dark lists, accent colour, wheel clicks, reduce motion, open at
    power-on, remove duplicates), toasts, and a lock screen on hold (the time,
    the battery, the song)
  - search on the wheel (artists, albums and songs, by the start of a word),
    Genres, Composers, Audiobooks (by book, kept out of shuffling), Shuffle
    Albums, and albums of any length
  - lyrics: timed (`.lrc`, the line being sung lit and followed) or plain
  - films: ORBIT's own film format (`src/movie.h`: 4×4 blocks of one, two or
    four colours, keyframes every 2 s, subtitles; 12, 15 or 24 frames a
    second, a worst-case frame about 5 ms on the iPod), decoded in step with
    the film's sound, which Rockbox plays, every 10 ms, the screen drawn only
    when it's changed; pause, skip, rewind and fast-forward
    with the picture moving, subtitles, and your place kept. `film.html`
    converts films on a Mac in the browser (`tools/film.js`: the encoder, and
    the film's AAC sound copied out into an `.m4a` untouched)
  - options on hold ⏯: Play Next and Add to Up Next (in iPhone order: Play Next
    goes first, Up Next after everything queued), Add to Playlist, the Up Next
    list itself (pick, remove, clear), Go to Album or Artist, Delete a song, an
    album or a playlist, a sleep timer, and Switch Off
  - playlists: iTunes' own, and the iPod's `Playlists` folder, where new ones
    are made, named on the wheel, added to, renamed, shuffled and deleted;
    and smart playlists (Recently Added, Most Played, Recently Played, Top
    Rated, `src/smart.c`) kept up to date as you play and rate
  - EQ presets drawn as curves, among them "Like Beats" and "Like AirPods"
    fitted from published measurements (`tools/eqfit.py`, data from AutoEq)
  - a start-up picture, the same one Rockbox shows at power-on in ORBIT's build
- The Rockbox plugin (`rockbox/`), which runs it on the iPod with:
  - the real library from Rockbox's database, kept in ORBIT's own copy so it
    opens at once until the database changes
  - genres and composers from the database; lyrics from `.lrc` files and from
    ID3, MP4, FLAC and Ogg tags
  - iTunes' Sound Check (as a volume offset per song), Rockbox's crossfade, and
    places remembered in audiobooks and podcasts, kept in `Play Counts` for
    iTunes
  - real playback through Rockbox: queue, shuffle, repeat, volume, seek, auto-advance
  - cover art from iTunes' own artwork database, folder images, or embedded in
    the files, cached on disk
  - carrying on after a stop or power-off from the same song and place
  - opening at power-on instead of Rockbox's menu (Rockbox 4.0 and later), and
    coming back by itself after USB; with ORBIT's build of Rockbox
    (`rockbox/boot/`), ORBIT's picture instead of the Rockbox logo before it
  - playlists kept as `.m3u8` files in `/Playlists`, read with any path style
    a computer writes (`/Volumes/…`, `E:\…`, `file://`, relative), and kept
    right when songs are deleted or de-duplicated
  - Rockbox's own 10-band EQ, set from the presets
  - music on the clicker: the piezo driven as a 47 kHz PWM DAC by timer D,
    fed 14,700 samples a second by timer C from the mixer's output
  - deleting songs everywhere: the file, and the song in iTunes' list on the
    iPod (`iTunesDB`, its sorted indexes, its playlists, the Play Counts and
    On-The-Go playlists), with the old files kept as `*.orbit-backup`, so the
    next sync with iTunes or Finder finds the iPod consistent
  - plays and star ratings kept in the iPod's `Play Counts` file, as Apple's
    iPod software keeps them, so the next sync adds them to iTunes or Finder
  - Remove duplicates: of each set of copies (same album, number, title and
    length) it keeps the one iTunes knows, else the best bitrate
  - the iPod's absolute wheel position
  - USB, backlight and power handling
  - builds for Rockbox 3.15, 4.0 and the development build, with the same
    behaviour on each, and an installer that reads which one the iPod runs
- Automated tests in Rockbox's own nano 2G simulator, which is real Rockbox
  firmware compiled for a PC (`rockbox/test/`), on 3.15, 4.0, the development
  build and the 17 December 2026 daily build, 141 checks each (136 on 3.15):
  - the library, every way a cover can be stored (checked pixel by pixel),
    iTunes artwork, playback, seeking, shuffle, repeat, volume, the end of an
    album, leaving and re-entering, resuming after power-off, booting straight
    into ORBIT, and opening with no database or one that isn't ready
  - the options, Play Next and Up Next (played through, plain and shuffled),
    the sleep timer, deleting songs and albums with the iPod's iTunes files
    read back by libgpod, Remove duplicates, Switch Off, opening at power-on,
    and coming back after USB
  - plays and star ratings written where iTunes reads them (checked with
    libgpod), and the smart playlists
  - Sound Check, a remembered place (read back with libgpod), crossfade,
    genres, composers, audiobooks, lyrics from each kind of file, search, Shuffle Albums,
    and the library read back from ORBIT's copy
  - a 2,400-song library under the iPod's real memory budget
- Tests of the core itself (`tools/coretest.js`, on the WebAssembly build) for
  what the simulator can't do: finger positions on the wheel, so jitter and
  brushes are shown not to touch the volume

**On a real iPod:** ORBIT runs on a nano 2G (December 2026) with its owner's
library, art and playback. Still to measure there: the real frame times (the
numbers above are instruction counts) and how long the library takes to load from
its flash.

**Coming next:** a library refresh after a sync without reopening; photos;
podcasts listed on their own.

Inter is © The Inter Project Authors, SIL Open Font License 1.1.
