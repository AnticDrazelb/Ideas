# ORBIT

*A modern operating system for the iPod nano (2nd gen): 4 GB, a 1.5″ screen of
176×132 pixels, a 192 MHz ARM9, and the click wheel. Named after what your thumb does.*

The working simulator and the code are in `orbit/`.

---

## The honest answer first

Yes. But "OS" covers two very different jobs, and only one of them is worth redoing.

**The bottom half** is everything between the battery and a pixel. It boots past
Apple's firmware, reads the NAND flash through Apple's translation layer, drives
the LCD controller, reads the capacitive wheel, feeds the WM8975 audio codec, and
handles USB, charging and the clock. On this player that work already exists, built
by reverse engineering over years: the freemyipod project's emCORE bootloader and
Rockbox's nano 2G port. Rockbox's target config for this model lists drivers for
every one of those parts. Writing it again from scratch would be years of work, and
it's invisible when it works. Nobody would see the difference.

**The top half** is everything you see and touch, and that's where both existing
choices show their age. Apple's firmware is a 2006 interface, frozen in place.
Rockbox is remarkable engineering with a themeable screen, but under any theme it's
a 2000s menu system: bitmap fonts, lists that jump a row at a time, no motion.

**ORBIT is a new top half.** It's a freestanding C interface that draws every pixel
itself and sits on Rockbox's drivers, codecs and tag database. That's the split
that gets a modern-feeling player onto this hardware this year, not in five.

---

## What "modern" means at 176×132

Modern isn't a look. It's a handful of behaviours, and each one has to be built
for a 192 MHz CPU with no floating point:

**1. Nothing jumps.** Every moving thing is a damped spring with a target: the
selection pill, list scroll, screen pushes, the Now Playing sheet, toggle knobs,
toasts. Input only moves targets, and the frame loop steps the springs on fixed
4 ms ticks. So motion is identical at 25 fps on the device and 60 in a browser,
every animation can be interrupted mid-flight, and a fast spin produces motion
that catches up instead of a slideshow. It's integer maths throughout: a spring step
is a few long multiplies, which the ARM940T does in hardware.

**2. Real type.** Inter, rasterised to 4-bit anti-aliased masks at 10, 13, 18 and
36 px, with advances kept in 1/16 px so the spacing survives at small sizes. Lists
open on a large title that collapses into the status bar as you scroll. A long
title on the selected row glides sideways with feathered edges instead of being
cut off with "…".

**3. The music sets the colour.** The accent (selection pill, switches, the
now-playing card) is pulled from the cover of whatever's playing, and crossfades
when the song changes. Now Playing sits on a blurred, saturated wash of the cover.
The "blur" is nearly free: average the cover down to a 4×3 grid, then stretch it
back over the screen.

**4. No banding.** RGB565 has 32 levels of red. Every gradient and backdrop is
ordered-dithered from 8 bits per channel, and on this screen that's the biggest
single difference between "old embedded UI" and "modern".

**5. Cheap depth.** Rounded corners with anti-aliased coverage masks, and soft
shadows made of three nearly transparent rounded rects, painted only where the
object above them doesn't cover.

**6. The wheel is the interface.** ORBIT reads the sensor's absolute position (96
steps per turn, the same thing Rockbox's `wheel_status()` returns) and builds its
own feel on top:
- 4 steps per row, which is 24 rows per turn
- velocity-based acceleration on long lists: spin faster and each detent covers more rows
- a big fast-scroll letter
- rubber-band at the ends
- a tick per row

In Now Playing the wheel is volume. Press select and it becomes a scrubber.

---

## Does the hardware keep up?

Measured, not guessed:

| | |
|---|---|
| Code, fonts and icons | 61 KB |
| Static RAM | 229 KB (framebuffer, two backdrops, a cover cache) |
| **Total** | **291 KB of the 512 KB Rockbox gives a plugin on this target** |

Per-frame cost was counted as instructions on the ARMv4T instruction set under
qemu. The full table is in `orbit/README.md`. The first pass found the album
carousel at 3.8 million instructions per moving frame and Now Playing at 2.3
million while idle. Both were mostly waste: shadows painted under covers, and two
software divides per text pixel in the marquee fade. After fixing them:

| | instructions per frame |
|---|---:|
| Home, Songs, push transitions | 0.4 – 0.8 M |
| Now Playing, steady | 0.9 M |
| Album carousel moving, backdrop crossfade | 1.9 – 2.0 M |
| The one frame that rebuilds the backdrop on a track change | 2.7 M |

The rough translation: at 192 MHz, even at a pessimistic 2 cycles per
instruction, steady screens take 4–9 ms. That's under a third of the CPU at 30
fps, with the rest left for decoding audio. The heaviest motion takes about 20 ms,
so 30 fps still holds while it lasts. That's an estimate. SDRAM wait states, the
4 KB caches and the LCD transfer haven't been measured on a real iPod.

---

## Getting it onto the iPod

Done as a Rockbox plugin. The steps are in [`orbit/INSTALL.md`](orbit/INSTALL.md).
`orbit/dist/` has an installer for an iPod that already runs Rockbox (it reads the
version off the iPod and copies the matching build), and a complete Rockbox with
ORBIT built in.

1. **Rockbox on the nano 2G.** Rockbox Utility installs the bootloader. For this
   model it renames Apple's firmware image and boots Rockbox in front of it (dual
   boot, reversible), so emCORE isn't needed. The iPod has to be FAT32.

2. **ORBIT as a plugin.** `src/` is unchanged apart from size switches.
   `orbit/rockbox/orbit_rb.c` maps the platform contract onto Rockbox's plugin API:

   | ORBIT needs | Rockbox gives |
   |---|---|
   | wheel position | `wheel_status()` (0–95, or -1 when untouched); `wheel_send_events(false)` so Rockbox doesn't also scroll |
   | buttons, hold | `button_status()` edges, `button_hold()`; events drained through `default_event_handler()` for USB |
   | show a frame | `lcd_bitmap(fb, 0, 0, 176, 132)` + `lcd_update()`, skipped while the backlight is off |
   | transport | `audio_pause / resume / next / prev / ff_rewind`, `audio_current_track()` for elapsed, length and which song |
   | queue | `playlist_create`, `playlist_insert_track`, `playlist_start`; shuffle and repeat through `find_setting` and the setting's own callback, as Rockbox's Settings screen does (3.15 has no callbacks, so there ORBIT orders the queue itself) |
   | library | `tagcache_search` / `retrieve` / `get_numeric`, read once, ids sorted alphabetically |
   | album art | `search_albumart_files`, `read_jpeg_file` / `read_bmp_file`, `clip_jpeg_fd` for embedded JPEGs; where Rockbox can't read an embedded picture (unsynchronised or UTF-16 ID3, Ogg, PNG listed first), ORBIT extracts the JPEG itself; 64×64, cached in `/.rockbox/orbit/` |
   | clock, battery, volume | `get_time()`, `battery_level()`, `charging_state()`, `sound_set(SOUND_VOLUME)` within the volume limit |
   | speed when animating | `cpu_boost()` while the wheel or buttons are in use |

3. **Make it the shell.** Rockbox 4.0 and later can open a plugin as the start
   screen, so ORBIT can be the first thing you see without forking `apps/`. (3.15
   can't; there, the installer adds ORBIT to the Shortcuts menu.) Hold MENU to reach
   Rockbox's own menus.

Rockbox only loads a plugin built for its exact plugin API, so ORBIT is built three
times, for 3.15, 4.0 and the development build. Each is tested automatically in
Rockbox's nano 2G simulator of that version, built from the same source as the
device build, and the development build also on the 17 December 2026 daily
(`orbit/rockbox/test/`, 46 checks each, 44 on 3.15). It has since started on a
real nano 2G and draws as it does in the simulator. Its first run there gave two
changes: the wheel's click now comes from the iPod's built-in clicker, and ⏭
opens things outside Now Playing for when the centre button has worn.

---

## What could still go wrong

- **LCD bandwidth.** If pushing 46 KB per frame is slow, send dirty rectangles
  instead. The core already knows which regions moved.
- **Sharing the CPU with codecs.** MP3 and AAC decoding use the same CPU. The plugin
  runs at about 30 fps while you're touching it, drops to 12 fps when idle, and
  draws nothing while the backlight is off.
- **Wheel feel.** 4 steps per row and the acceleration curve were tuned with a mouse
  and a keyboard, not a thumb on capacitive plastic.
- **Library scale.** About 1,900 songs fit in the plugin's memory, nearly twice
  what a 4 GB nano holds. Reading them from the database takes a moment each time ORBIT
  opens. Caching the library on disk would remove that wait.
- **Real covers.** Decoding is done between frames, one album at a time, and saved
  so it happens once per album. Progressive JPEGs decode only on Rockbox's
  development build, and Rockbox has no PNG decoder for plugins.

---

## Why bother

A nano 2G is a 4 GB, 40-gram, twenty-year-old player with a battery that lasts
all day and a wheel that's still the best physical scroller anyone has shipped.
The hardware isn't the dated part. The software is, and software is the part you
can change.
