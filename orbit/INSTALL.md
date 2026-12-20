# Putting ORBIT on your iPod nano (2nd gen)

ORBIT runs on top of [Rockbox](https://www.rockbox.org), the open-source firmware.
Rockbox looks after the hardware: storage, decoding, audio, USB and the battery.
ORBIT replaces what you see and touch.

Rockbox installs **alongside** Apple's firmware. Nothing is erased, your music stays
where it is, and you can boot back into Apple's software whenever you like or
remove Rockbox completely.

## Already running Rockbox? Use the installer

Rockbox only runs plugins built for its exact version. Any other build gives
**"Incompatible plugin version"**. [`dist/orbit-installer.zip`](dist/orbit-installer.zip)
has ORBIT built for **Rockbox 4.0**, **3.15** and **the current development
build**, and an installer that reads the version off your iPod's own plugins and
copies the one that matches. You don't need to know which version you have.

1. Plug in the iPod while Rockbox is running, so it shows up as a drive.
2. Unzip `orbit-installer.zip` on your computer and run the installer:
   - **Mac:** double-click `install-orbit-mac.command`. If macOS won't open it
     (it isn't from the App Store or a known developer): on macOS 15 and later,
     open **System Settings → Privacy & Security**, scroll down and click
     **Open Anyway**; on older macOS, right-click it, choose **Open**, then
     **Open** again. Or in Terminal: `sh install-orbit.sh`
   - **Windows:** double-click `install-orbit-windows.bat`
   - **Linux:** `sh install-orbit.sh`

   It shows the Rockbox version it found, copies `orbit.rock` into
   `.rockbox/rocks/apps/`, checks the copy, offers to add ORBIT to Rockbox's
   **Shortcuts** menu, and offers ORBIT's start-up screen (below). It changes
   nothing else.
3. Eject the iPod, unplug it, and open **Shortcuts → ORBIT** (or **Plugins →
   Applications → orbit**).

### Straight from the Apple logo into ORBIT

Two things do it:

- **Settings → Open at power-on**, inside ORBIT, turned on once: Rockbox opens
  ORBIT instead of its own menu (Rockbox 4.0 and later; 3.15 can't open a
  plugin by itself).
- **ORBIT's start-up screen**, in place of the Rockbox logo and version that
  show while Rockbox starts. The installer asks *"Swap in ORBIT's start-up
  screen?"*. Saying yes replaces `.rockbox/rockbox.ipod` (the Rockbox the iPod
  loads) with ORBIT's build of **the same Rockbox version**, whose only change
  is that picture. The iPod's own is kept as `.rockbox/rockbox.ipod.orbit-backup`.
  There are builds for exactly Rockbox 4.0, 3.15 and the development build
  `ea6015e636` (what `orbit-rockbox-ipodnano2g.zip` has, which has the start-up
  screen built in). For any other version the installer leaves it alone.

  `sh install-orbit.sh --boot` swaps it in without asking, `--no-boot` doesn't
  ask, and `--undo-boot` puts the iPod's own back (Windows:
  `install-orbit-windows.bat -Boot`, `-NoBoot`, `-UndoBoot`). Updating Rockbox
  with Rockbox Utility puts Rockbox's logo back; run the installer again.

  These start-up builds were tested in Rockbox's simulator, not on an iPod
  here. If the iPod doesn't start after the swap: slide **Hold** on and
  restart it (see *Restarting* below) to get Apple's software, or restart it
  and hold **SELECT** and **PLAY** for disk mode; connect it and run
  `sh install-orbit.sh --undo-boot`. How they're made, and what exactly
  changes: [`rockbox/boot/README.md`](rockbox/boot/README.md).

**Updating ORBIT:** download the new `orbit-installer.zip` and run it the same
way. It replaces `orbit.rock` and leaves your shortcut, settings and music alone.

If it says no build fits, your Rockbox is some other version. Either install
Rockbox 4.0 with Rockbox Utility (the latest release) and run it again, or follow
the full install below, which puts this repository's Rockbox on the iPod with
ORBIT built in.

**By hand,** if you'd rather: look up **System → Rockbox Info → Version** on the
iPod, then copy `orbit.rock` from the matching folder (`rockbox-4.0`,
`rockbox-3.15`, or `rockbox-dev` for a daily build) into `.rockbox/rocks/apps/`.
That folder is hidden on a Mac: press **Cmd+Shift+.** in Finder to show it.

If you unzipped a new Rockbox over an old one and still get "Incompatible plugin
version", restart the iPod (see *Restarting* below). Until it restarts, it keeps
running the old Rockbox.

**Restarting:** slide **Hold** off, hold **MENU** and **SELECT** (the centre
button) until the screen goes black, then let go of **both at the same time**.
The Rockbox boot loader starts Apple's software instead of Rockbox if Hold is
on or MENU is still down as it starts.

---

## New to Rockbox? The full install

**What you need**
- The iPod nano 2nd gen and its USB cable.
- A Mac, Windows PC or Linux computer.
- [`dist/orbit-rockbox-ipodnano2g.zip`](dist/orbit-rockbox-ipodnano2g.zip): Rockbox
  for the nano 2G with ORBIT built in. Its SHA-256 checksum is in the `.sha256` file
  next to it.
- [Rockbox Utility](https://www.rockbox.org/wiki/RockboxUtility), the official
  installer. It's used only to add the Rockbox bootloader.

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
software instead, restart it as described under *Restarting* above.

## 3. Let Rockbox find your music (once)

Choose **Settings → General Settings → Database → Initialize Now** and let it
finish. This also indexes songs you added with iTunes or Finder. They sit in the
hidden `iPod_Control` folder and Rockbox reads their tags. Songs you add later are
picked up the same way, by running *Update Now*, or automatically if you turn on
*Auto Update* in that menu.

## 4. Open ORBIT

**Plugins → Applications → orbit.**

To make ORBIT the first thing you see whenever the iPod powers on, turn on
**Settings → Open at power-on** inside ORBIT (Rockbox 4.0 and later, including
this repository's build). Turning it off puts back whatever start screen Rockbox
had before. Rockbox 3.15 can't start in a plugin, so the setting isn't there;
the installer's **Shortcuts → ORBIT** is the quickest way in. This zip's Rockbox
shows ORBIT's start-up picture instead of the Rockbox logo while it starts.

---

## Using it

| | |
|---|---|
| **Slide around the wheel** | scroll. Faster turns go further, and a letter shows while you fly through long lists. Spin fast (about three turns a second) in Songs or Artists and each click jumps to the next letter |
| **Centre button** | open, play |
| **MENU** | back. In Now Playing, back to where you were |
| **Hold MENU for a second** | leave ORBIT for Rockbox's own menus. The music keeps playing |
| **⏯** | play/pause. With nothing playing, it carries on from where the music stopped, even after the iPod was off |
| **Hold ⏯** (half a second) | the options for what's selected, or for the song playing: see below. The clicker ticks when they open |
| **⏭** | opens what's selected, like the centre button (handy once that button has worn). In Now Playing: the next song; **hold** to fast-forward |
| **⏮** | back, like MENU. In Now Playing: the previous song, or the start of this one after 3 seconds; **hold** to rewind |
| **Wheel on Now Playing** | volume, in notches of 2 dB: 16 to a full turn, each with a click. A touch, a brush or a resting thumb changes nothing; it takes a deliberate turn |
| **Centre button on Now Playing** | scrub: the wheel moves through the song, 3 seconds a notch (further when you turn fast). It jumps when you stop turning; if you don't turn, nothing changes. MENU cancels |
| **Hold switch** | locks everything, and shows the lock screen: the time, the battery and the song playing |

The wheel clicks through the iPod's built-in clicker, as Apple's software does.
Turn that off in ORBIT's **Settings → Wheel clicks**.

Everything works without the centre button: ⏭ opens, ⏮ goes back, and holding ⏯
brings up the options.

### The options (hold ⏯)

| | |
|---|---|
| **Play Next** | the song (or album, artist or playlist) plays straight after the one playing, ahead of anything else you queued |
| **Add to Up Next** | it plays after everything you've queued, then the music carries on as it was. As on an iPhone |
| **Add to Playlist…** | to one of your playlists, or a new one |
| **Lyrics** | the song's words, when it has some (see *Lyrics* below) |
| **Rate Song…** | one to five stars, or No Rating. It goes back to iTunes or Finder at the next sync (see *Plays and ratings* below) |
| **Up Next** | what's coming: the songs you queued, then the rest of the album or playlist. Pick one to play it; hold ⏯ on one for **Remove from Up Next** or **Clear Up Next** |
| **Go to Album / Go to Artist** | from a song or Now Playing |
| **Delete Song… / Delete Album…** | asks first, on **Cancel**. See below |
| **Sleep Timer** | 15 minutes to 2 hours, or Off. It's Rockbox's own timer: the music fades and the iPod switches off |
| **Switch Off** | saves where the music is, then switches off. Holding ⏯ doesn't switch off while ORBIT is open (on Rockbox 3.15 it still does after about two seconds: 3.15 can't be told otherwise) |

With nothing playing, Play Next and Add to Up Next just play what you picked.

### Playlists

**Playlists**, at the top of the home screen, has:
- the playlists iTunes or Finder synced to the iPod, as they made them (the
  next sync replaces them, so ORBIT doesn't change them);
- your own: the playlist files in the iPod's `Playlists` folder (`.m3u8` or
  `.m3u`, such as the ones Rockbox makes or ones you copy there).

**New Playlist…** asks for a name: turn the wheel to a letter and press the
centre button (or ⏭) to add it. Words start with capitals by themselves;
⏮ takes a letter back; **Done** is at the top of the ring. It's saved as
`Playlists/<name>.m3u8`, and can hold any song, wherever it came from.
**Add to Playlist…** in the options adds a song, an album, an artist or the
song playing.

Holding ⏯ on one of your playlists gives **Shuffle**, **Rename…** and **Delete
Playlist…** (which asks first); on a song in it, **Remove from Playlist**. An
`.m3u` file ORBIT changes becomes an `.m3u8` (Unicode, so any name works),
every line kept.

Deleting a song takes it out of your playlists too. Remove duplicates points
them at the copy it keeps.

Four **smart playlists** come first, kept up to date as you listen:
**Recently Added** (the newest 100 songs, by when iTunes added them),
**Most Played** (the top 25), **Recently Played** (the last 50) and **Top
Rated** (4 and 5 stars). They're worked out from what iTunes knows plus what
you've played and rated on the iPod since.

### Search, Genres and Composers

**Search** on the home screen types on the same wheel as a playlist's name
(it counts what it finds as you type); **Done** lists the artists, albums and
songs with a word starting that way ("ra" finds *Neon Rain*, not *Parallel*).
Pick an artist or album to open it, or a song to play its album from there.

**Genres** and **Composers** list what Rockbox's database has, by name, with
songs that have none at the end (**Unknown Genre**, **Unknown Composer**).
Each opens on its songs, album by album; hold ⏯ on one to shuffle it or queue it.

**Shuffle Albums** plays every album whole, in a random order (shuffle off).
**Shuffle All** shuffles the songs. Albums of any length are listed in full.

### Lyrics

Hold ⏯ on a song, or in Now Playing, for **Lyrics** when the song has words:
- from a `.lrc` file beside it, with the same name (`01 Song.mp3` →
  `01 Song.lrc`). Their lines are timed: the line being sung is lit and kept in
  the middle as the song plays (turn the wheel to read ahead; it follows again
  after a few seconds), and pressing the centre button on a line plays from it;
- or from the song's own tags: MP3 (ID3 unsynchronised lyrics, which iTunes
  writes), AAC/M4A, FLAC and Ogg.

MENU goes back to where you were (Now Playing, if you came from there).

### Audiobooks and podcasts

**Audiobooks** on the home screen lists the audiobooks iTunes or Finder synced,
one row per book; a book opens to its chapters. Audiobooks stay out of Shuffle
All, Shuffle Albums and the smart playlists, as on Apple's iPods.

Songs iTunes marks to remember their place (audiobooks, podcasts, or
**Remember playback position** in a song's Options in iTunes) start where you
left them, whether you left on the iPod or in iTunes. ORBIT keeps the place in
the iPod's `Play Counts` file whenever you pause, move on, or leave, and every
half a minute, and iTunes or Finder takes it at the next sync. One you finish
starts from the beginning next time.
On Rockbox 3.15, which can't jump into AAC (`.m4a`) files, those play from the
beginning and the place iTunes has is left as it was; MP3s resume as usual.

### Movies

ORBIT plays films: real films, at the iPod's 176×132, with their sound.

1. Open **film.html** (in the installer's folder, beside `install-orbit.sh`)
   in Safari on your Mac.
2. Drop a film on it: an MP4, M4V or MOV, the kinds Safari plays. Drop its
   subtitles too if you have them (`.srt` or `.vtt`). Pick the picture size
   and frames a second (12, 15, or 24 as at the cinema) and **Convert**. It
   works on your Mac alone (nothing's uploaded or installed) and takes about
   a third of the film's length (half at 24); keep the tab in front while it
   does.
3. You get two files, `Name.orbf` (the picture) and `Name.m4a` (the sound,
   copied from the film exactly). Put both in the iPod's **Movies** folder.
   The installer makes it, with an empty `database.ignore` file in it that
   keeps the films' sound out of your music; if you make the folder yourself,
   add that file too.

**Movies** on the home screen lists them, with where you stopped. In a film:
⏯ pauses; ⏮ goes back 10 s and ⏭ on 30 s, or hold them to rewind and
fast-forward with the picture moving; the wheel is the volume; the centre
button then the wheel moves through the film; MENU stops, keeping your place.
The hold switch locks the buttons but the film plays on. While a film's open
its sound plays in the music's place; when it closes the music is back where
it was, ready to carry on.

A film takes about 130 MB an hour for the picture at Standard and 12 frames a
second (80 at Smaller, 200 at Sharper; about 1.2 times that at 15 and 1.6
times at 24, the page shows it) and 50 to 100 MB an hour for the sound. While
a film plays ORBIT looks every 10 ms, so each frame's shown on time, and draws
the screen only when it's changed. Films bought from
Apple are protected and can't be converted. On Rockbox 3.15 a film plays
from the start and can't skip (3.15 stops an `.m4a` asked to jump).

### Plays and ratings go back to iTunes

A song counts as played once you've heard 90% of it, while ORBIT is open (not
in Rockbox's own menus). ORBIT keeps the plays and
your ratings in the iPod's `iTunes/Play Counts` file, the way Apple's own iPod
software does. At the next sync, iTunes or Finder adds them to your library,
so its play counts, Recently Played and Top Rated playlists include what you
played on the iPod, then deletes the file. ORBIT makes a new one when it next
opens. Only songs synced by iTunes or Finder can be rated (Rate Song… only
shows for those).

### Sound: EQ, Crossfade, Sound Check and Gramophone mode

**Settings → EQ** sets Rockbox's own 10-band equaliser to one of 19 presets,
with its curve drawn above the list:
- **Like Beats, Like AirPods, Like AirPods Pro, Like AirPods Max**: the sound
  of those headphones on yours. Each is the average of published measurements
  of the real thing, from [AutoEq](https://github.com/jaakkopasanen/AutoEq)
  (measured by Rtings, oratory1990, Innerfidelity and HypetheSonics), taken as
  its difference from the Harman target that most good headphones aim near.
  They're approximations, and they assume headphones of your own that are
  fairly neutral.
- Bass Boost and Reducer, Treble Boost and Reducer, Vocal Boost, **Loudness**
  (what the ear loses at low volume, from the ISO 226 equal-loudness
  contours), and Acoustic, Classical, Electronic, Hip-Hop, Jazz, Pop, R&B,
  Rock and Spoken Word.
- Each turns everything down a little first so the boosts can't clip.

It's heard straight away on Rockbox 4.0 and later; Rockbox 3.15 applies it from
its next start, and says so. **Off** turns the EQ off. If you'd set Rockbox's
EQ by hand, ORBIT shows it as **Custom** and leaves it alone until you pick
something.

**Settings → Crossfade** fades each song into the next when it ends by itself
(not when you skip). It's Rockbox's own crossfade: on Rockbox's development
builds it's heard at once; on 4.0 and 3.15 from the next start, and ORBIT says
so. It's set in the same place as Rockbox's own Sound Settings, which can
change its length.

**Settings → Sound Check** plays every song at the same loudness, using what
iTunes measured (iTunes' or Finder's own Sound Check, which works it out for
every song in your library: Rockbox can't read it itself). ORBIT turns the
iPod's volume up or down by that much as each song starts, leaving your volume
as you set it; it only applies to songs synced by iTunes or Finder, and while
ORBIT is open.

**Settings → Appearance** switches the lists between **Dark** and **Light**.
Now Playing and the lock screen stay dark, over the cover.

**Settings → Gramophone mode** plays the music through the iPod's clicker, the
little speaker that makes the wheel's clicks. It sounds like a gramophone, as
you'd expect from something that size, but it's music without headphones. To
make it as loud as the clicker allows, ORBIT takes out the bass it can't play
and keeps the music filling the clicker's whole swing, quiet passages
included; above about 40% volume it's squeezed harder (louder, rougher).
**Auto** plays on the clicker only while nothing's plugged in; **On** plays on
it whatever's plugged in; **Off** never. It follows the volume, stops when the
music stops, and only plays while ORBIT is open. The wheel's clicks still
sound over it.

### Deleting songs

**Delete Song…** and **Delete Album…** remove the songs for good, everywhere on
the iPod:
- the music files;
- for songs synced by iTunes or Finder, their entries in the iPod's iTunes
  database (`iPod_Control/iTunes/iTunesDB`): the song list, its sorted indexes,
  every playlist, the play counts the iPod has been keeping since the last sync,
  and On-The-Go playlists. So the next sync finds the iPod consistent, without
  the songs;
- the song from the queue, if it's in it. If it was playing, the next song
  plays; if nothing's left, the music stops.

Before each change ORBIT keeps the iTunes files as they were, as
`iTunesDB.orbit-backup` and so on next to them. It writes the new files beside
the old ones, reads them back, and only then swaps them in, so switching off or
a flat battery midway leaves the old files or the new ones, never half of each.
To undo the last deletion's change to iTunes' list, rename the `.orbit-backup`
files back (the music files themselves are gone).

If iTunes or Finder syncs your whole library to the iPod automatically, it will
copy a deleted song back at the next sync if it's still on the computer. Delete
it there too, or manage the iPod's music manually.

Rockbox's own database keeps listing deleted songs until it next updates
(**Settings → General Settings → Database → Update Now**, or *Auto Update*).
ORBIT remembers what it deleted and leaves them out meanwhile.

**Settings → Remove duplicates** finds songs that are on the iPod more than once
(same album, track number and title, and the same length to within 2 seconds).
It lists the extra copies, then deletes them all at once, the same way. Of each
set it keeps the copy iTunes knows about, or else the one with the best bitrate.

ORBIT drives Rockbox's own player, so playback carries on outside ORBIT. Opening
ORBIT again picks up whatever is playing. The top of the home screen is always
**Now Playing** when there's something to go back to: the song playing or paused,
or, after the music stopped or the iPod was switched off, the song it stopped on
(select it and it carries on from that place, in the same queue). Starting a song
or **Shuffle All** opens Now Playing straight away.

## Going back to Apple's software

- **Just this once:** slide the hold switch **on** as the iPod starts, or hold
  **MENU** while it boots. It loads Apple's firmware.
- **For good:** Rockbox Utility → *Uninstallation*. Then delete the `.rockbox`
  folder from the iPod.

---

## What's known and what isn't

- **Tested on Rockbox 3.15, 4.0, the development build (`ea6015e`) and the
  daily build of 17 December 2026 (`406411b`),** each in Rockbox's own nano 2G
  simulator (real Rockbox firmware, built for the desktop). The daily build ran
  the development `orbit.rock` unchanged, as your iPod would. An automated run
  of 138 checks passes on each (134 on 3.15, which can't start in a plugin):
  - the library read from Rockbox's database;
  - cover art stored every way there is, each compared pixel by pixel with the
    original picture, including artwork iTunes keeps in its own database;
  - playback: "3 of 8", next, previous (back, or restart after 3 seconds), pause,
    holding ⏭ and ⏮ to fast-forward and rewind, the volume a notch at a time,
    shuffle on and off mid-song, repeat, songs following on, the end of an
    album, Shuffle All;
  - ⏭ opening and ⏮ going back outside Now Playing;
  - leaving ORBIT with music playing and coming back to the same place;
  - switching off and on again: the home screen offers the song that was
    playing, and the card or ⏯ carries on from the same place;
  - ORBIT as the start screen, opening at power-on while Rockbox is still
    loading its database;
  - opening ORBIT before Rockbox has a music database, or while its database
    isn't ready;
  - the options on hold ⏯, and holding it longer not switching off;
  - Play Next and Add to Up Next, checked by playing the queue through, in
    an album and in a shuffled one;
  - the sleep timer on and off;
  - deleting a song iTunes synced, then reading the iPod's iTunes files back
    with libgpod (the library other iPod managers use): every other song with
    its play count, every playlist and On-The-Go playlist without it, the sorted
    indexes exactly as libgpod writes them, and the backups; deleting the song
    that's playing, and the album that's playing;
  - Remove duplicates keeping the right copies;
  - deleted songs staying out until Rockbox's database catches up;
  - playlists: iTunes' and the `Playlists` folder's, read whatever path style
    their files use; playing one; the Up Next list (remove, choose, clear);
    making one and naming it on the wheel, adding songs and albums, removing,
    renaming, shuffling and deleting, each checked in the file itself; an
    `.m3u` becoming an `.m3u8`; deleted and de-duplicated songs leaving them;
  - EQ: picking a preset sets Rockbox's own equaliser exactly, and it's still
    set after switching off and on (Rockbox's EQ code itself is checked
    separately against each preset's curve);
  - Gramophone mode's settings, and the music reaching the clicker at its rate;
  - plays and ratings: a song heard counts a play and a rating is kept, both
    read back by libgpod (what iTunes alternatives sync with) as iTunes would;
    the smart playlists in the right order;
  - Switch Off, then ORBIT opening by itself at power-on with the song to
    carry on, coming back by itself after USB, and Rockbox's menu again once
    the setting is off;
  - a 2,400-song library, under the iPod's real memory budget.

  The wheel itself (finger positions, which the simulator can't produce) is
  tested on ORBIT's core: jitter, brushes, a resting thumb and the wobble of a
  button press leave the volume alone, and a turn moves it a notch per
  sixteenth of a turn. The tests are in [`rockbox/test/`](rockbox/test/) and
  [`tools/coretest.js`](tools/coretest.js). The installer was tested
  against iPod folders made from each version's real plugins, on macOS-style and
  Windows paths.
- **On a real iPod,** ORBIT runs with its owner's library, covers and playback.
  Still to measure there: real frame times, and how long the library takes to
  load on the iPod's flash.
- **Gramophone mode** has played on a real iPod; 0.4.1 makes it louder.
  **Not yet tried on an iPod:** ORBIT's start-up builds of Rockbox. If one
  doesn't start, see *Straight from the Apple logo into ORBIT* above to put
  Rockbox's own back. Plays and ratings reaching iTunes are checked with
  libgpod, which reads the file as iTunes does, but not yet with iTunes
  itself.
- **Long lists:** an album shows its first 128 songs and an artist their first
  128 albums; Play Next and Add to Up Next take up to 512 songs at once.
  Playlists and the Up Next list show every song in them.
- **Library size:** about 1,150 songs (1,050 on Rockbox 3.15). A full 4 GB nano
  holds around 1,000. Past that ORBIT shows the first part and says so.
- **Cover art,** first found wins:
  1. **The artwork iTunes put on the iPod,** for songs synced with iTunes or
     Finder (in `iPod_Control/`). iTunes keeps those pictures in its own
     database rather than in the songs; ORBIT reads them from there, so albums
     look as they did in Apple's software, whatever format the original was.
  2. `cover.jpg`, `folder.jpg` or a `.bmp` in the album's folder.
  3. A picture embedded in the songs: MP3 (ID3 v2.2 to v2.4, including the
     "unsynchronised" kind older Rockbox can't read), FLAC, AAC/M4A (including
     the Exif JPEGs Rockbox refuses), Ogg Vorbis and Opus. ORBIT reads embedded
     pictures itself when Rockbox can't, so all three versions show the same
     covers.
  - Otherwise ORBIT draws its placeholder. PNG covers in song files can't be
    drawn (Rockbox has no PNG decoder for plugins); if the song has a JPEG too,
    ORBIT uses that, and iTunes' own copy (1.) works for any format.
    Progressive JPEGs draw on the development build only.
  - Covers are cached in `/.rockbox/orbit/` after the first look. If you change
    one, delete that folder and ORBIT reads them afresh.
- **Shuffle and repeat are Rockbox's own settings,** so they're the same inside
  and outside ORBIT. On 4.0 and later ORBIT applies them exactly as Rockbox's
  Settings screen does. On 3.15, ORBIT keeps track of its own queue to show where
  you are in it; for music started outside ORBIT it shows the number of songs
  instead.
- **Opening ORBIT** reads the whole library from the database. With a large
  library that takes a few seconds, and a counter shows progress. Straight after
  power-on, when ORBIT is the start screen, it waits for Rockbox to finish
  loading the database (MENU leaves). If there's no database yet, ORBIT says so
  and how to make one; if Rockbox is still writing one after 20 seconds, ORBIT
  opens empty and says to try again in a minute.
- **Newer daily builds** of Rockbox keep working as long as they keep the same
  plugin version. If one changes it, Rockbox says "Incompatible plugin version"
  and the installer says no build fits; install Rockbox 4.0, or build ORBIT
  yourself as below.

If it misbehaves, hold MENU to get back to Rockbox. Everything else on the iPod
still works without ORBIT.

## Building it yourself

The zip is [Rockbox](https://github.com/Rockbox/rockbox) at commit `ea6015e`, plus
ORBIT registered as a plugin by `rockbox/add-to-rockbox.sh`. The 3.15 and 4.0 plugins
come from the `v3.15-final` and `v4.0-final` tags the same way. `orbit_rb.c` builds
against all three. Rockbox is GPL v2. Its
source is at that link, and ORBIT's is this folder.

```
git clone https://github.com/Rockbox/rockbox && cd rockbox
/path/to/orbit/rockbox/add-to-rockbox.sh .
mkdir build && cd build
../tools/configure --target=ipodnano2g --type=n   # needs arm-elf-eabi-gcc on PATH
make -j4 && make zip                              # → rockbox.zip
```

The zip's Rockbox also has ORBIT's start-up picture: run
`python3 /path/to/orbit/rockbox/boot/orbit-boot.py .` in the Rockbox tree before
configuring, and build with `make VERSION=ea6015e636-orbit` (and the same for `make zip`).
[`rockbox/boot/README.md`](rockbox/boot/README.md) has the details, and the 4.0
and 3.15 start-up builds.

To try it without an iPod, configure with `--type=s` for Rockbox's simulator.
[`rockbox/test/`](rockbox/test/) has the automated tests that run there.
