# Putting ORBIT on your iPod nano (2nd gen)

ORBIT runs on top of [Rockbox](https://www.rockbox.org), the open-source firmware.
Rockbox looks after the hardware: storage, decoding, audio, USB and the battery.
ORBIT replaces what you see and touch.

Rockbox installs **alongside** Apple's firmware. Nothing is erased, your music stays
where it is, and you can boot back into Apple's software whenever you like or
remove Rockbox completely.

**What you need**
- The iPod nano 2nd gen and its USB cable.
- A Mac, Windows PC or Linux computer.
- [`dist/orbit-rockbox-ipodnano2g.zip`](dist/orbit-rockbox-ipodnano2g.zip): Rockbox
  for the nano 2G with ORBIT built in. Its SHA-256 checksum is in the `.sha256` file
  next to it.
- [Rockbox Utility](https://www.rockbox.org/wiki/RockboxUtility), the official
  installer. It's used only to add the Rockbox bootloader.

> **Already running Rockbox?** Skip steps 0 and 1. In step 2, unzip over your
> existing install and answer *Yes to all* when asked to overwrite. This is
> Rockbox's normal way to update, and your settings, database and music are kept.
> Copying `orbit.rock` on its own won't work unless your Rockbox is this exact build:
> Rockbox refuses a plugin built for a different plugin API version ("Incompatible
> plugin version"). If ORBIT then says there's no database, run *Initialize Now*
> once (step 3).

---

## 0. Check the iPod's format

Rockbox needs the iPod formatted as **FAT32** (the "Windows" format). On a Mac, open
Disk Utility and select the iPod. **MS-DOS (FAT32)** is fine. **Mac OS Extended**
is not: Rockbox can't read that, and the iPod has to be restored once from iTunes on
a Windows PC first, **which erases it**. Back up anything you need before doing that.

## 1. Install the bootloader

1. Plug in the iPod and open Rockbox Utility. It should detect *Apple iPod nano 2nd
   gen*. If it doesn't, choose it in the settings.
2. Under **Installation**, tick **Bootloader**. Untick the rest: ORBIT's zip brings
   its own Rockbox, built from the same source as ORBIT.
3. Click Install. On Linux it needs root.

This renames Apple's firmware image on the iPod and puts the Rockbox bootloader in
front of it, the standard Rockbox method for this model. It's undone by
*Uninstallation* in the same program.

## 2. Copy Rockbox + ORBIT onto it

Unzip `orbit-rockbox-ipodnano2g.zip` into the **top level** of the iPod, so a
`.rockbox` folder appears at its root. The folder name starts with a dot, so Finder
hides it.

- **Mac** (Terminal; replace `IPOD` with the iPod's name in Finder):
  `unzip -o ~/Downloads/orbit-rockbox-ipodnano2g.zip -d /Volumes/IPOD`
- **Windows:** right-click the zip, choose *Extract All…*, and pick the iPod's drive
  (for example `E:\`).
- **Linux:** `unzip -o orbit-rockbox-ipodnano2g.zip -d /media/$USER/IPOD`

Eject the iPod and unplug it. It boots into Rockbox. If it comes up in Apple's
software instead, hold **MENU + SELECT** until it restarts.

## 3. Let Rockbox find your music (once)

Choose **Settings → General Settings → Database → Initialize Now** and let it
finish. This also indexes songs you added with iTunes or Finder. They sit in the
hidden `iPod_Control` folder and Rockbox reads their tags. Songs you add later are
picked up the same way, by running *Update Now*, or automatically if you turn on
*Auto Update* in that menu.

## 4. Open ORBIT

**Plugins → Applications → orbit.**

To make ORBIT the first thing you see whenever it powers on:
**Settings → General Settings → Startup/Shutdown → Start Screen → Open Plugin**,
then pick **apps → orbit.rock**.

---

## Using it

| | |
|---|---|
| **Slide around the wheel** | scroll. Faster turns go further, and a letter shows while you fly through long lists |
| **Centre button** | open, play |
| **MENU** | back |
| **Hold MENU for a second** | leave ORBIT for Rockbox's own menus. The music keeps playing |
| **⏯ / ⏮ / ⏭** | play/pause, previous, next |
| **Wheel on Now Playing** | volume. Press the centre button to scrub through the song instead |
| **Hold switch** | locks everything |

ORBIT drives Rockbox's own player, so playback carries on outside ORBIT. Opening
ORBIT again picks up whatever is playing.

## Going back to Apple's software

- **Just this once:** slide the hold switch **on** as the iPod starts, or hold
  **MENU** while it boots. It loads Apple's firmware.
- **For good:** Rockbox Utility → *Uninstallation*. Then delete the `.rockbox`
  folder from the iPod.

---

## What's known and what isn't

- **Tested in Rockbox's own nano 2G simulator,** built from the same source, with
  tagged MP3s:
  - Database reading, folder and embedded cover art, playback, skip, pause, volume,
    shuffle, repeat and auto-advance.
  - Leaving and re-entering, and booting straight into ORBIT.
  - A 2,400-song library, under the iPod's real memory budget.
- **Not yet run on a physical iPod.** The things only hardware can show:
  - How the wheel feels at the iPod's sampling rate.
  - Real frame times.
  - How long the library takes to load on the iPod's flash.
- **Library size:** up to about 2,100 songs (a full 4 GB nano holds around 1,000).
  Beyond that ORBIT shows the first 2,100 and says so.
- **Cover art:** `cover.jpg` / `folder.jpg` in the album's folder, or a JPEG embedded
  in the files. Progressive JPEGs don't decode in Rockbox. Albums with one show a
  placeholder. Covers are cached in `/.rockbox/orbit/` after the first look.
- **Opening ORBIT** reads the whole library from the database. With a large
  library that takes a few seconds, and a counter shows progress.

If it misbehaves, hold MENU to get back to Rockbox. Everything else on the iPod
still works without ORBIT.

## Building it yourself

The zip is [Rockbox](https://github.com/Rockbox/rockbox) at commit `ea6015e`, plus
ORBIT registered as a plugin by `rockbox/add-to-rockbox.sh`. Rockbox is GPL v2. Its
source is at that link, and ORBIT's is this folder.

```
git clone https://github.com/Rockbox/rockbox && cd rockbox
/path/to/orbit/rockbox/add-to-rockbox.sh .
mkdir build && cd build
../tools/configure --target=ipodnano2g --type=n   # needs arm-elf-eabi-gcc on PATH
make -j4 && make zip                              # → rockbox.zip
```

To try it without an iPod, configure with `--type=s` for Rockbox's simulator.
