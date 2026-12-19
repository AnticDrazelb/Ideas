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
| `make_testlib.py` | 23 fictional albums, 71 songs: one album per way a cover can be stored (folder JPEG/BMP, progressive JPEG, ID3v2.2/2.3/2.4 incl. unsynchronised and UTF-16, PNG before JPEG, FLAC, MP4 incl. Exif JPEG and PNG before JPEG, Ogg Vorbis/Opus, legacy COVERART), plus albums synced "by iTunes": songs in `iPod_Control/Music` with an iTunesDB and the artwork in iTunes' ArtworkDB and `.ithmb` files only (square, PNG-sourced, wide, none, and an album iTunes knows by another name than its tags), with an iTunes playlist, the Play Counts and two On-The-Go playlists the iPod keeps between syncs, and two songs there twice (a loose copy of an iTunes song, and a lower-bitrate copy). ID3 tags are written byte by byte. |
| `mkitdb.c` | writes that iTunesDB and ArtworkDB with libgpod, as iTunes would for a nano 2G (built and run by `make_testlib.py`); `mkitdb dump` prints what libgpod reads on an iPod, and `mkitdb rewrite` has libgpod write an iTunesDB afresh, to check ORBIT's edits against |
| `make_biglib.py` | 2,400 one-second songs, for the memory limit |
| `rbtest.py` | the test: one simulator, one database tool, one library |

## What it checks (93 per version; 89 on 3.15)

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
- deleting a song iTunes synced: the confirmation starts on Cancel; the file
  goes; libgpod then reads every other song with its play count, the iTunes
  playlist and both On-The-Go playlists without it; the master playlist's 20
  sorted-index records are byte for byte what libgpod writes when it rewrites
  the file afresh (and the original's matched libgpod's too); the old files are
  kept as `.orbit-backup` and no `.orbit-new` file is left;
- deleting the song that's playing: the next one plays, "1 of 2"; deleting the
  album that's playing: the music stops and the album goes from the list;
- Remove duplicates lists the extra copies, keeps the iTunes copy and the
  better bitrate, deletes the rest, then finds none;
- after leaving and coming back, the deleted songs stay out though Rockbox's
  database still lists them;
- 4.0 and later: Open at power-on, Switch Off (the simulator shuts down),
  ORBIT opening by itself at power-on with the song to carry on, coming back by
  itself after USB, and Rockbox's menu again once it's off; 3.15: no such
  setting, Switch Off, and ORBIT giving way to USB;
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
