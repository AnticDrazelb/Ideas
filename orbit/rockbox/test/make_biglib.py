#!/usr/bin/env python3
"""A big fictional library for ORBIT's memory-limit test: N albums of M
one-second MP3s (retagged copies of one file, so it's quick to make).

    make_biglib.py OUTDIR 200 12      writes OUTDIR/Music: 2,400 songs
"""
import os, subprocess, sys, random
root, nalb, per = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
os.makedirs(root, exist_ok=True)
src = os.path.join(root, "src.mp3")
subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "lavfi", "-i",
                "sine=f=330:d=1,volume=0.2", "-ac", "1", "-b:a", "32k", src], check=True)
rnd = random.Random(7)
words = ("Amber Brass Cedar Delta Ember Fable Glacier Harbor Indigo Juniper Kestrel Lumen "
         "Meadow Nimbus Opal Pine Quartz Raven Sable Tundra Umber Velvet Willow Xenon Yarrow Zephyr").split()
procs = []
for a in range(nalb):
    artist = "%s %s" % (rnd.choice(words), rnd.choice(["Band", "Trio", "Collective", "Orchestra", "Club"]))
    album = "%s %s %d" % (rnd.choice(words), rnd.choice(words), a)
    d = os.path.join(root, "Music", "%03d" % a)
    os.makedirs(d, exist_ok=True)
    for t in range(per):
        title = "%s %s" % (rnd.choice(words), rnd.choice(words))
        out = os.path.join(d, "%02d.mp3" % (t + 1))
        procs.append(subprocess.Popen(["ffmpeg", "-loglevel", "error", "-y", "-i", src, "-c", "copy",
            "-id3v2_version", "3", "-metadata", "title=" + title, "-metadata", "artist=" + artist,
            "-metadata", "album=" + album, "-metadata", "track=%d" % (t + 1), out]))
        if len(procs) >= 16:
            for p in procs: p.wait()
            procs = []
for p in procs: p.wait()
os.remove(src)
print("made", nalb * per)
