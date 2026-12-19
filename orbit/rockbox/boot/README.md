# Starting straight into ORBIT

With Rockbox on an iPod nano 2G, switching on shows the Apple logo (the
iPod's own boot ROM), then the Rockbox logo with its version while Rockbox
starts, then Rockbox's menu. ORBIT does away with the last two:

* **Settings > Open at power-on**, inside ORBIT, makes Rockbox open ORBIT
  as soon as it's ready, instead of its menu (Rockbox 4.0 and later: 3.15
  can't start a plugin by itself).
* **ORBIT's build of Rockbox** puts ORBIT's start-up picture (the planet
  and "Orbit", the same picture ORBIT shows while it opens) where the
  Rockbox logo was, full screen on black.

With both, it goes from the Apple logo to ORBIT's picture to ORBIT.

## What ORBIT's build of Rockbox is

The Rockbox start-up file, `.rockbox/rockbox.ipod`, is what the iPod's
Rockbox bootloader loads. ORBIT's is built from exactly the same Rockbox
source as the one it stands in for, with one change: `orbit-boot.py`
swaps the logo (`apps/bitmaps/native`) and has the function that draws it
(`show_logo_boot()` in `apps/main.c`, `show_logo()` in `apps/misc.c` on
3.15) draw just the picture. Everything else (settings, plugins, codecs,
themes, the database) is the iPod's Rockbox, unchanged.

| folder in the installer | Rockbox | source ([github.com/Rockbox/rockbox](https://github.com/Rockbox/rockbox)) | stands in for (`Version:` in rockbox-info.txt) |
|---|---|---|---|
| `rockbox-dev/`  | development build of 15 Dec 2026 | `ea6015e63683c669110cc27e284fb32db1ba779f` | `ea6015e636*` |
| `rockbox-4.0/`  | 4.0  | `e094c599fa60236527f9e272e0b8309d7696e399` (tag `v4.0-final`) | `4.0` |
| `rockbox-3.15/` | 3.15 | `45a9b54f240bde084be937a3f6aacb8a351b56db` (tag `v3.15-final`) | `3.15` |

Each says it's ORBIT's in its version (Rockbox > System > Rockbox Info shows
`4.0-orbit`, for instance). The installers only swap it in for the exact
version it was built from (`boot-versions.txt` next to it lists them):
another version's start-up file with these plugins and codecs could refuse
to start them.

## Putting it on

The installer asks, after copying ORBIT:

    sh install-orbit.sh              asks
    sh install-orbit.sh --boot       swaps it in without asking
    sh install-orbit.sh --no-boot    leaves it alone
    sh install-orbit.sh --undo-boot  puts the iPod's own back

(Windows: `install-orbit-windows.bat -Boot`, `-NoBoot`, `-UndoBoot`.)

It copies the new file to the iPod under another name and checks it before
it takes the old one's place, and keeps the iPod's own as
`.rockbox/rockbox.ipod.orbit-backup` (unless that's already kept and the
current one is ORBIT's: installing again or updating never loses it). If
Rockbox is reinstalled or updated later, that replaces ORBIT's start-up file
with Rockbox's own; run the installer again for ORBIT's.

By hand: copy `rockbox-<version>/rockbox.ipod` over `.rockbox/rockbox.ipod`,
having kept the old one.

`orbit-rockbox-ipodnano2g.zip` (a whole Rockbox, the development build, with
ORBIT in it) has ORBIT's start-up built in.

## If the iPod doesn't start

These builds compile and link for the iPod and were run in Rockbox's own
simulator for each version, but not on an iPod here. If one doesn't start:

1. Switch the iPod's **Hold** switch on and reset it (hold MENU and the
   centre button until it restarts): with Hold on, the Rockbox bootloader
   starts Apple's firmware instead. Or, for disk mode, reset it and then
   hold the centre button and PLAY until the disk mode screen shows.
2. Connect it, then on the computer run `sh install-orbit.sh --undo-boot`
   (or rename `.rockbox/rockbox.ipod.orbit-backup` to `rockbox.ipod`).

## Building them

Rockbox is GPL (version 2 or later); these are built from its public source
at the commits above, plus the change `orbit-boot.py` makes, with Rockbox's
ARM toolchain (`arm-elf-eabi-gcc` 13.2.1, from `tools/rockboxdev.sh`).

    git clone https://github.com/Rockbox/rockbox rockbox-4.0
    git -C rockbox-4.0 checkout v4.0-final
    python3 rockbox/boot/orbit-boot.py rockbox-4.0         # the start-up picture
    rockbox/add-to-rockbox.sh rockbox-4.0                  # ORBIT itself
    mkdir build-4.0 && cd build-4.0
    ../rockbox-4.0/tools/configure --target=ipodnano2g --type=n
    # 3.15 and 4.0 predate GCC 10, which stopped allowing the same global in
    # two files; add -fcommon to the end of the GCCOPTS line in the Makefile
    make -j8 VERSION=4.0-orbit
    make zip VERSION=4.0-orbit       # or just take rockbox.ipod

For the development build, check out `ea6015e636` and use
`VERSION=ea6015e636-orbit` (no `-fcommon` needed); for 3.15, tag
`v3.15-final` and `VERSION=3.15-orbit`.

The picture is `rockboxlogo.176x132x16.bmp`, made from ORBIT's own drawing
code by `tools/mkboot.c`:

    cc -O2 -w -o build/mkboot tools/mkboot.c src/gfx.c src/fx.c src/art.c \
        src/player.c src/ui.c src/assets.c src/sim.c
    build/mkboot rockbox/boot/rockboxlogo.176x132x16.bmp
