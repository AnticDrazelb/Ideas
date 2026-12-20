# ORBIT's tests on real Rockbox

These run ORBIT inside Rockbox's own nano 2G simulator, which is real Rockbox
firmware (database, playlist, codecs, metadata, JPEG decoder) built for the
desktop, once for each Rockbox version ORBIT ships for: 3.15, 4.0 and current
development. The script works the clickwheel and buttons like a person would,
then checks two things:

- the trace log that simulator builds of the plugin write (`TRACE` in
  `orbit_rb.c`: compiled out of the iPod builds);
- the covers ORBIT caches, pixel by pixel against the source pictures.

| file | |
|---|---|
| `make_testlib.py` | 23 fictional albums, 71 songs: one album per way a cover can be stored (folder JPEG/BMP, progressive JPEG, ID3v2.2/2.3/2.4 incl. unsynchronised and UTF-16, PNG before JPEG, FLAC, MP4 incl. Exif JPEG and PNG before JPEG, Ogg Vorbis/Opus, legacy COVERART), genres and composers on some, a `.lrc` file and lyrics in ID3 (UTF-16), MP4 and FLAC tags, plus albums synced "by iTunes" (one with Sound Check, one that remembers its place, one an audiobook), a film in `/Movies` (made by `tools/mkfilm.js`, its sound beside it, and the `database.ignore` that keeps that out of the library): songs in `iPod_Control/Music` with an iTunesDB and the artwork in iTunes' ArtworkDB and `.ithmb` files only (square, PNG-sourced, wide, none, and an album iTunes knows by another name than its tags), with an iTunes playlist, the Play Counts and two On-The-Go playlists the iPod keeps between syncs, and two songs there twice (a loose copy of an iTunes song, and a lower-bitrate copy); and two playlist files in `/Playlists`, an `.m3u8` with a byte-order mark and Windows line ends, and an `.m3u` with every path style a computer writes (`/Volumes/IPOD/…`, relative, `E:\…`, `file://` with `%20`s, and one song that isn't there). ID3 tags are written byte by byte. |
| `mkitdb.c` | writes that iTunesDB and ArtworkDB with libgpod, as iTunes would for a nano 2G (built and run by `make_testlib.py`); `mkitdb dump` prints what libgpod reads on an iPod, and `mkitdb rewrite` has libgpod write an iTunesDB afresh, to check ORBIT's edits against |
| `make_biglib.py` | 2,400 one-second songs, for the memory limit |
| `rbtest.py` | the test: one simulator, one database tool, one library |
| `installer-test.sh` | the installers (`dist/orbit-installer`), on made-up iPods in a temporary folder: which build each Rockbox gets, the shortcut, and the start-up screen swap, its backup and undo, and when it isn't offered. `sh installer-test.sh` for `install-orbit.sh`, `sh installer-test.sh ps` for the PowerShell one (25 checks each) |
| `eqcheck/` | builds Rockbox's own fixed-point EQ filter code (`lib/rbcodec/dsp/dsp_filter.c`) for this computer, works out what each preset really does from 20 Hz to 20 kHz, and compares it with the curve `tools/eqfit.py` designed: `sh eqcheck/run.sh ROCKBOX_SOURCE` |

## What it checks (141 checks per version, 136 on 3.15)

- the library: song, album and artist counts from the database;
- iTunes' artwork database: every synced album with artwork is found and
  linked to its picture, by name, or by its songs' paths where iTunes' names
  differ from the tags;
- the wheel click is made as the selection moves (the simulator has no
  clicker, so this checks the call, not the sound);
- every cover format: drawn, and matching the source picture (mean error
  under 24/255 per channel; typically 3-4), or the placeholder where Rockbox
  can't decode the picture; iTunes albums from iTunes' own artwork (wide
  pictures kept wide), and MP4 covers Rockbox refuses from ORBIT's own reader;
- playing the 3rd song of 8 shows "3 of 8"; next; previous early in a song goes
  back, later restarts; previous on the first song restarts; next on the last
  song does nothing; at the end playback stops and Now Playing closes;
- pause and resume; holding ⏭ fast-forwards and holding ⏮ rewinds, in the
  same song; each wheel step turns the volume one 2 dB notch, up and back;
- shuffle on mid-song: the same song carries on, first of the new order; off
  (switched with ⏭, which opens things outside Now Playing, without skipping
  the song): the same song, back at its place in the album;
- repeat all, one, off;
- ⏮ outside Now Playing goes back, and leaves the music alone;
- the queue running on by itself;
- leaving ORBIT with the music playing, and finding the same place on return;
- Shuffle All;
- switching off (the simulator shuts down as the iPod does) with the music
  paused, then on: home offers Now Playing for that song; selecting it plays
  the same song of the same queue from where it stopped, in Now Playing; ⏯ on
  the home screen does the same after another power cycle;
- ORBIT as the start screen (4.0 and later): Rockbox opens it at power-on,
  it waits for the database to load and shows the whole library, and hold
  MENU still leaves it;
- holding ⏯ brings up the options for the selected song, and leaves the music
  alone; holding it 4.5 s doesn't switch the simulator off (4.0 and later),
  while, as a control at the end, holding it as long outside ORBIT does;
- Up Next, Up Next, Play Next, Up Next into a playing album: the counts, then
  ⏭ through the queue plays Play Next first, the Up Next songs in the order
  added, then the album; and the same into a shuffled album (whose queue
  Rockbox keeps wrapped round the end of its list);
- the sleep timer: 15 minutes (Rockbox's own timer reads 900 s), then off;
- playlists: iTunes' own and the files in `/Playlists`, by name; each one's
  songs in order, whatever path style its file used (a song that isn't there
  is left out); playing one; Up Next from Now Playing lists the songs to come,
  Remove from Up Next takes out just one, choosing one plays it, Clear Up Next
  leaves only the song playing;
- New Playlist… then Done makes Playlist 1, an empty `.m3u8`; Add to Playlist…
  (offering ORBIT's and the folder's playlists, not iTunes') adds a song, then
  an album, and the file lists each with its `#EXTINF` line; Remove from
  Playlist; Rename… typed on the wheel ring renames the file; adding to an
  `.m3u` turns it into an `.m3u8` with every line kept; Delete Playlist… asks
  first; Shuffle plays a playlist shuffled;
- deleting a song iTunes synced: the confirmation starts on Cancel; the file
  goes; libgpod then reads every other song with its play count, the iTunes
  playlist and both On-The-Go playlists without it; the master playlist's 20
  sorted-index records are byte for byte what libgpod writes when it rewrites
  the file afresh (and the original's matched libgpod's too); the old files are
  kept as `.orbit-backup` and no `.orbit-new` file is left;
- deleting the song that's playing: the next one plays, "1 of 2", and the
  playlist files lose it; deleting the album that's playing: the music stops
  and the album goes from the list and from iTunes' list;
- Remove duplicates lists the extra copies, keeps the iTunes copy and the
  better bitrate, deletes the rest, and a playlist that had a deleted copy
  now names the one kept; then it finds none;
- after leaving and coming back, the deleted songs stay out though Rockbox's
  database still lists them, and the playlists show what's left;
- plays and stars: iTunes' counts read along with the iPod's Play Counts; a
  song heard counts a play that libgpod then reads as one more, and Rate
  Song… keeps 4 stars that libgpod reads as 80, as iTunes does; Playlists
  starts with the four smart playlists, Recently Played leads with the song
  heard last, Most Played with the most played, and Top Rated lists the
  song just rated;
- Sound Check: the iPod's volume goes 6 dB down for a song iTunes measured
  so, and back for one without; a song iTunes remembers the place in starts
  there, and where it's paused is what libgpod then reads; Crossfade on and
  off (heard at once on the development build, "Heard from the next start"
  before); Appearance light and back, kept in ORBIT's settings;
- Genres and Composers as the database has them, by name, the untagged last,
  and their songs album by album; lyrics from a `.lrc` file, ID3 USLT in
  UTF-16 (an accented letter checked), MP4 and FLAC, and no Lyrics option
  where there are none; Search ("mo": artists, albums and songs with a word
  starting so) and playing a song found; Shuffle Albums queues every song,
  shuffle off; opening again reads the library back from ORBIT's copy;
- EQ: Off and the 19 presets; picking Like Beats sets Rockbox's own
  equaliser's ten bands and precut exactly as `src/eqpresets.h` says, and
  turns it on (heard at once on 4.0 and later; 3.15 says "Heard from the next
  start");
- Gramophone mode (the simulator has no clicker, and its headphones are
  always in): Auto doesn't play, On does, mixed down to 14.7 kHz,
  with as many samples as that rate makes for the music that played while it
  was on (within 15%; without a sound card the simulator's audio runs slower
  than the clock, so it's measured by the song's position), the wheel's click
  mixed in; Off stops it; it stops when the music's paused;
- 4.0 and later: Open at power-on, Switch Off (the simulator shuts down),
  ORBIT opening by itself at power-on with the song to carry on, the EQ and
  Gramophone mode settings kept, coming back by itself after USB, and Rockbox's menu
  again once it's off; 3.15: no such setting, Switch Off, the settings kept,
  and ORBIT giving way to USB;
- a database Rockbox never gets ready (its header spoiled, which Rockbox
  treats like one it's still writing): MENU leaves while ORBIT waits; left
  alone, ORBIT opens after 20 s, empty, and says why;
- with no music database yet: ORBIT says so straight away, and can be left;
- with `--big`: a library bigger than fits loads what fits, says so, and
  shuffles all of it.

## Running

You need, for each Rockbox version, a simulator build and a database tool,
both for `ipodnano2g`, with ORBIT added (`../add-to-rockbox.sh`):

```
tools/configure --target=ipodnano2g --type=s && make && make install   # simulator
tools/configure --target=ipodnano2g --type=d && make                   # database tool
```

and Xvfb, xdotool, ffmpeg, Pillow, mutagen and libgpod (`libgpod-dev`, for
`mkitdb.c`). Then:

```
python3 make_testlib.py /tmp/lib
python3 make_biglib.py /tmp/big 200 12
python3 rbtest.py SIMDIR DBTOOL /tmp/lib /tmp/out --big /tmp/big
```

It exits non-zero if anything fails, and leaves LCD screenshots, the trace
and `report.json` in the output folder.

To check that a released `orbit.rock` still works on a newer daily Rockbox,
build that Rockbox's simulator unmodified, copy the plugin into its
`simdisk/.rockbox/rocks/apps/`, and run the test against it with the database
tool of the tree the plugin was built from (the database format has to match;
compare `TAGCACHE_MAGIC` in `apps/tagcache.h`). That's how the development
build was checked against the 17 December 2026 daily (`406411b`).

Building the old versions on a current Linux needs two local fixes, neither
of which touches what runs on the iPod: 3.15's simulator wants `-fcommon` and
the `MINSIGSTKSZ` fix from later Rockbox, and 3.15's database-tool makefile
writes `\#if` literally under GNU make 4.3 (use `printf '\043if'`).
