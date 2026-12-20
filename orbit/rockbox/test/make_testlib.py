#!/usr/bin/env python3
"""Build the test music library for ORBIT's Rockbox tests.

Fictional albums, one per way a cover can be stored, so every Rockbox
version is tested against the same files:

    folder images   cover.jpg, folder.jpg, cover.bmp, a progressive JPEG
    ID3v2           2.3 plain, 2.3 unsynchronised, 2.4 unsynchronised frame
                    (with a data length indicator), 2.2 PIC, a UTF-16
                    description, a PNG picture before the JPEG one
    other formats   FLAC PICTURE block, MP4 covr (JFIF, Exif, a PNG then
                    a JPEG with no header block), Ogg Vorbis and Opus
                    METADATA_BLOCK_PICTURE, legacy Ogg COVERART
    synced by iTunes  songs in iPod_Control/Music with the iPod's own copies
                    of their covers in iPod_Control/Artwork (square, wide,
                    for a song holding only a PNG, none at all, and an album
                    iTunes knows by another name than its tags)

ID3 tags are written by hand here, byte by byte, so the exact layout is
known. The iTunes database and artwork are written with libgpod (mkitdb.c).
Needs ffmpeg, Pillow, mutagen and libgpod's development files.

    make_testlib.py OUTDIR      writes OUTDIR/Music, OUTDIR/iPod_Control,
                                OUTDIR/Playlists and OUTDIR/expected.json
"""
import base64, io, json, os, random, struct, subprocess, sys

from PIL import Image, ImageDraw, ImageFilter, ImageFont
from mutagen.flac import FLAC, Picture
from mutagen.mp4 import MP4, MP4Cover
from mutagen.oggopus import OggOpus
from mutagen.oggvorbis import OggVorbis

FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"

# artist, album, year, how the cover is stored, cover colours, tracks
ALBUMS = [
    ("Low Tide Choir", "Night Ferry", 2019, "cover.jpg", ((18, 40, 92), (240, 140, 60)),
     ["Harbour Lights", "Slow Crossing", "The Purser", "Deck at 3am", "Foghorn Hymn",
      "Lantern", "Other Shore", "Night Ferry"]),
    ("The Quiet Engines", "Saltwater Radio", 2022, "folder.jpg", ((40, 30, 60), (90, 200, 250)),
     ["AM Drift", "Shipping Forecast", "Buoy"]),
    ("Hollis & Pike", "Field Notes", 2020, "cover.bmp", ((60, 90, 40), (240, 230, 190)),
     ["Hedgerow", "Barn Owl", "Skylark"]),
    ("Ines Arcadia", "Copper Sun", 2015, None, None,
     ["Patina", "Wire", "Verdigris"]),
    ("Mara Vey", "Glasshouse", 2021, "id3v23", ((220, 70, 110), (250, 220, 150)),
     ["Mirrors", "Condensation", "Pane"]),
    ("Mara Vey", "Hothouse", 2023, "id3v23-unsync", ((250, 120, 20), (30, 10, 60)),
     ["Tinder", "Heat Haze", "Bloom"]),
    ("Orrin Vale", "Static Garden", 2018, "id3v24-unsync", ((20, 160, 90), (240, 240, 70)),
     ["Fern", "Signal", "Moss"]),
    ("Orrin Vale", "Tin Lanterns", 2012, "id3v22", ((150, 150, 160), (30, 40, 50)),
     ["Solder", "Wick", "Lantern Walk"]),
    ("Sable Fen", "Marrow", 2016, "id3v23-utf16", ((110, 20, 20), (250, 200, 200)),
     ["Bone China", "Root", "Pith"]),
    ("Sable Fen", "Kiln", 2019, "id3v23-png-first", ((200, 90, 40), (60, 20, 10)),
     ["Clay", "Glaze", "Firing"]),
    ("Wren Halloway", "Thaw", 2020, "flac", ((180, 220, 250), (20, 60, 120)),
     ["Meltwater", "Icicle", "Spring Tide"]),
    ("Wren Halloway", "Ember Season", 2021, "m4a", ((90, 10, 30), (250, 160, 40)),
     ["Kindling", "Ash", "Hearth"]),
    ("Cassia Moor", "Tidewater", 2017, "ogg", ((10, 70, 90), (160, 250, 230)),
     ["Estuary", "Brine", "Slack Water"]),
    ("Cassia Moor", "Lowland", 2022, "opus", ((70, 110, 30), (230, 210, 120)),
     ["Polder", "Dyke", "Reed Bed"]),
    ("Cassia Moor", "Old Radio", 2010, "ogg-coverart", ((120, 80, 50), (240, 220, 180)),
     ["Valve", "Crackle", "Long Wave"]),
    ("Juno Pell", "Afterglow", 2014, "progressive.jpg", ((250, 90, 150), (40, 20, 90)),
     ["Dusk", "Neon", "Last Light"]),
    # MP4 covers Rockbox itself passes over: a JPEG that opens with Exif, as
    # phone pictures do, and a PNG ahead of a JPEG with no header block
    ("Pell & Rowan", "Bright Static", 2016, "m4a-exif", ((240, 200, 40), (40, 40, 40)),
     ["Flash", "Grain"]),
    ("Pell & Rowan", "Long Exposure", 2018, "m4a-png-jpeg", ((20, 20, 60), (200, 120, 250)),
     ["Shutter", "Star Trails"]),
    # songs synced by iTunes: in iPod_Control/Music under made-up names, with
    # the iPod's own copies of their covers in iPod_Control/Artwork
    ("Tamsin Oake", "Harbourmaster", 2011, "itunes", ((30, 90, 140), (250, 250, 240)),
     ["Mooring", "Tide Table", "Pilot Boat"]),
    ("Tamsin Oake", "Weatherglass", 2013, "itunes-png", ((120, 40, 120), (250, 170, 90)),
     ["Barometer", "Front"]),
    ("Ferris Lowe", "Wide Country", 2009, "itunes-wide", ((200, 160, 90), (60, 110, 40)),
     ["Prairie", "Fence Line"]),
    ("Ferris Lowe", "Unmarked", 2008, "itunes-none", None,
     ["Blank Road", "No Sign"]),
    # iTunes knows this one by another name than its tags give (edited in
    # iTunes after the files were tagged): found by the songs' paths
    ("Tamsin Oake", "Low Light", 2015, "itunes-renamed", ((60, 60, 70), (250, 230, 120)),
     ["Lamp", "Shade", "Wick Low"]),
]

# covers Rockbox can't draw: ORBIT should show its placeholder
NO_COVER = {"Copper Sun", "Afterglow", "Unmarked"}

# a playlist made in iTunes, of synced songs
ROAD_TRIP = ["Mooring", "Tide Table", "Barometer", "Prairie", "Blank Road"]

# second copies of songs, for "Remove duplicates": (album, title, where, bitrate).
# The copy iTunes knows is kept over a loose one; else the better bitrate.
DUPES = [("Harbourmaster", "Tide Table", "Music", "64k"),        # loose copy: goes
         ("Saltwater Radio", "Buoy", "Music", "128k")]           # better copy: stays, the 64k goes

# genres and composers, by artist (the rest have none: Unknown)
GENRES = {"Orrin Vale": "Folk", "Cassia Moor": "Folk", "Sable Fen": "Post-Rock", "Wren Halloway": "Ambient",
          "Juno Pell": "Synthpop", "Pell & Rowan": "Synthpop"}
COMPOSERS = {"Sable Fen": "Ilse Brandt", "Wren Halloway": "Wren Halloway"}
# songs' words: a .lrc beside one, and in the tags of others (ID3 USLT in
# UTF-16, MP4, FLAC)
LRC = {"Fern": "[ar:Orrin Vale]\n[00:00.50]Fern unfurls\n[00:04.00]light comes down\n[00:07.00]moss keeps time\n"}
LYRICS = {"Bone China": "Thin as china\ncaf\u00e9 at dawn\n", "Kindling": "Strike the match\nwatch it catch\n",
          "Meltwater": "Meltwater running\ndown to the sea\n"}

# On-The-Go playlists made on the iPod (iTunes reads them at the next sync)
OTG = [["Barometer", "Mooring", "Prairie"], ["Front", "Barometer"]]

# Playlists in Rockbox's playlist folder: one as Rockbox writes them (with a
# byte-order mark and, as if from a PC, CRLF line ends; one song that isn't
# there), and one a computer made, as .m3u: the iPod as a Mac mounts it, a
# path relative to the folder, a Windows path, a file:// URL, and a song only
# its #EXTINF line can find (no newline at the very end). (file, lines,
# the songs ORBIT should list)
PLAYLISTS = [
    ("Late Night.m3u8",
     ["/Music/Low Tide Choir/Night Ferry/01 Harbour Lights.mp3",
      "/Music/Hollis & Pike/Field Notes/01 Hedgerow.mp3",
      "/Music/Nobody/Nothing/01 Missing.mp3",
      "/Music/Wren Halloway/Thaw/02 Icicle.flac"],
     ["Harbour Lights", "Hedgerow", "Icicle"]),
    ("Mac Mix.m3u",
     ["#EXTM3U",
      "#EXTINF:10,Mara Vey - Mirrors",
      "/Volumes/IPOD/Music/Mara Vey/Glasshouse/01 Mirrors.mp3",
      "../Music/Juno Pell/Afterglow/02 Neon.mp3",
      "E:\\Music\\Orrin Vale\\Static Garden\\01 Fern.mp3",
      "file:///Volumes/IPOD/Music/The%20Quiet%20Engines/Saltwater%20Radio/03%20Buoy.mp3",
      "#EXTINF:12,Sable Fen - Root",
      "C:\\Users\\someone\\Music\\Sable Fen\\Marrow\\Root.mp3"],
     ["Mirrors", "Neon", "Fern", "Buoy", "Root"]),
]


def cover(title, artist, c0, c1, seed, size=300):
    rnd = random.Random(seed)
    im = Image.new("RGB", (size, size))
    px = im.load()
    for y in range(size):
        for x in range(size):
            t = (x * 0.4 + y * 0.6) / size
            px[x, y] = tuple(int(c0[i] + (c1[i] - c0[i]) * t) for i in range(3))
    d = ImageDraw.Draw(im, "RGBA")
    for _ in range(5):
        r = rnd.randint(size // 10, size * 11 // 30)
        cx, cy = rnd.randint(0, size), rnd.randint(0, size)
        d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=tuple(rnd.randint(0, 255) for _ in range(3)) + (110,))
    im = im.filter(ImageFilter.GaussianBlur(size // 50))
    d = ImageDraw.Draw(im)
    d.text((size // 15, size - size // 4), title, font=ImageFont.truetype(FONT, size // 10), fill=(255, 255, 255))
    d.text((size // 14, size - size // 8), artist.upper(), font=ImageFont.truetype(FONT, size // 19), fill=(255, 255, 255))
    if size > 300:
        # fine grain so the JPEG is big, like a real 1000px scan
        noise = Image.effect_noise((size, size), 40).convert("RGB")
        im = Image.blend(im, noise, 0.12)
    return im


def jpeg(im, progressive=False):
    b = io.BytesIO()
    im.save(b, "JPEG", quality=88, progressive=progressive)
    return b.getvalue()


def png(im):
    b = io.BytesIO()
    im.save(b, "PNG")
    return b.getvalue()


# ---------------------------------------------------------------- ID3, by hand

def syncsafe(n):
    return bytes([(n >> 21) & 0x7f, (n >> 14) & 0x7f, (n >> 7) & 0x7f, n & 0x7f])


def unsync(data):
    """ID3 unsynchronisation: a 0x00 after every 0xFF that's followed by
    0x00 or 0xE0 and up (or that ends the data)."""
    out = bytearray()
    for i, b in enumerate(data):
        out.append(b)
        if b == 0xFF and (i + 1 == len(data) or data[i + 1] == 0 or data[i + 1] >= 0xE0):
            out.append(0)
    return bytes(out)


def text_frame(ver, fid, s):
    body = b"\x00" + s.encode("latin-1")
    if ver == 2:
        return fid.encode() + struct.pack(">I", len(body))[1:] + body
    size = syncsafe(len(body)) if ver == 4 else struct.pack(">I", len(body))
    return fid.encode() + size + b"\x00\x00" + body


def apic_body(img, mime=b"image/jpeg", desc=b"", enc=0):
    term = b"\x00\x00" if enc in (1, 2) else b"\x00"
    return bytes([enc]) + mime + b"\x00" + b"\x03" + desc + term + img


def uslt(ver, text):
    """unsynchronised lyrics: UTF-16 with byte-order marks"""
    body = b"\x01eng" + "\ufeff".encode("utf-16-le") + b"\x00\x00" + ("\ufeff" + text).encode("utf-16-le")
    if ver == 2:
        return b"ULT" + struct.pack(">I", len(body))[1:] + body
    size = syncsafe(len(body)) if ver == 4 else struct.pack(">I", len(body))
    return b"USLT" + size + b"\x00\x00" + body


def id3_tag(kind, meta, img, png_img=None):
    ver = {"id3v22": 2, "id3v24-unsync": 4}.get(kind, 3)
    ids = {2: ["TT2", "TP1", "TP2", "TAL", "TRK", "TYE", "TCO", "TCM"],
           3: ["TIT2", "TPE1", "TPE2", "TALB", "TRCK", "TYER", "TCON", "TCOM"],
           4: ["TIT2", "TPE1", "TPE2", "TALB", "TRCK", "TDRC", "TCON", "TCOM"]}[ver]
    frames = b"".join(text_frame(ver, f, v) for f, v in zip(ids, meta) if v)
    if meta[0] in LYRICS:
        frames += uslt(ver, LYRICS[meta[0]])
    flags = 0
    if kind == "id3v22":
        body = b"\x00JPG\x03Cover\x00" + img
        frames += b"PIC" + struct.pack(">I", len(body))[1:] + body
    elif kind == "id3v24-unsync":
        body = apic_body(img, desc=b"Front")
        data = syncsafe(len(body)) + unsync(body)          # data length indicator first
        frames += b"APIC" + syncsafe(len(data)) + b"\x00\x03" + data
    else:
        pics = []
        if kind == "id3v23-png-first":
            pics.append(apic_body(png_img, mime=b"image/png"))
        if kind == "id3v23-utf16":
            pics.append(apic_body(img, desc="\ufeffCover (front)".encode("utf-16-le"), enc=1))
        else:
            pics.append(apic_body(img))
        for p in pics:
            frames += b"APIC" + struct.pack(">I", len(p)) + b"\x00\x00" + p
    frames += b"\x00" * 256                                 # padding
    if kind == "id3v23-unsync":
        frames = unsync(frames)
        flags |= 0x80
    return b"ID3" + bytes([ver, 0, flags]) + syncsafe(len(frames)) + frames


# ---------------------------------------------------------------- audio

def tone(out, codec_args, seconds, freq):
    src = "sine=f=%.1f:d=%d,volume=0.25" % (freq, seconds)
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "lavfi", "-i", src, "-ac", "1"]
                   + codec_args + [out], check=True)


def picture_block(img, w, h):
    p = Picture()
    p.type = 3
    p.mime = "image/jpeg"
    p.desc = "Front"
    p.width, p.height, p.depth = w, h, 24
    p.data = img
    return p


def exif_jpeg(im):
    """a JPEG that opens with an Exif block and no JFIF one, as phones write"""
    ex = Image.Exif()
    ex[0x010f] = "Phone"
    b = io.BytesIO()
    im.save(b, "JPEG", quality=88, exif=ex.tobytes())
    return strip_app0(b.getvalue())


def strip_app0(data):
    """drop the JFIF header block, if any: FF D8 then straight on"""
    if data[2:4] != b"\xff\xe0":
        return data
    n = struct.unpack(">H", data[4:6])[0]
    return data[:2] + data[4 + n:]


def itunes_name(ai, ti):
    """iTunes names its copies with four random capitals"""
    rnd = random.Random(ai * 100 + ti)
    return "".join(rnd.choice("ABCDEFGHIJKLMNOPQRSTUVWXYZ") for _ in range(4)) + ".m4a"


def make_films(root):
    """/Movies: a film made as film.html makes one (tools/mkfilm.js, with ffmpeg
    drawing it), its sound beside it, and the database.ignore ORBIT's installer
    puts there"""
    d = os.path.join(root, "Movies")
    os.makedirs(d, exist_ok=True)
    tools = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools")
    src = os.path.join(d, "src.mp4")
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=24",
                    "-f", "lavfi", "-i", "sine=frequency=500:sample_rate=44100", "-t", "60",
                    "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "64k", src], check=True)
    subprocess.run(["node", os.path.join(tools, "mkfilm.js"), src, os.path.join(d, "Test Pattern.orbf"),
                    "--sound", os.path.join(d, "Test Pattern.m4a"), "--rate", "24000", "--fps", "24"], check=True)
    os.remove(src)
    open(os.path.join(d, "database.ignore"), "w").close()
    return ["Test Pattern"]


def main():
    root = sys.argv[1]
    expected = {"albums": [], "tracks": 0}
    itdb = []                                                  # songs iTunes "synced"
    made = {}                                                  # (album, title) -> secs, freq, meta
    for ai, (artist, album, year, how, cols, titles) in enumerate(ALBUMS):
        synced = bool(how) and how.startswith("itunes")
        d = os.path.join(root, "Music", artist, album)
        if not synced:
            os.makedirs(d, exist_ok=True)
        big = how in ("id3v24-unsync", "ogg")                 # 1000 px covers, ~100+ KB
        im = cover(album, artist, *cols, ai, 1000 if big else 300) if cols else None
        if how == "itunes-wide":
            im = im.resize((300, 200), Image.LANCZOS)
        img = jpeg(im) if im else None
        art_src = "-"
        if synced and im:
            os.makedirs(os.path.join(root, "itunes-covers"), exist_ok=True)
            art_src = os.path.join(root, "itunes-covers", "%02d.png" % ai)
            im.save(art_src)
        if how in ("cover.jpg", "folder.jpg"):
            open(os.path.join(d, how), "wb").write(img)
        elif how == "cover.bmp":
            im.save(os.path.join(d, "cover.bmp"), "BMP")
        elif how == "progressive.jpg":
            open(os.path.join(d, "cover.jpg"), "wb").write(jpeg(im, progressive=True))
        if im:
            # ORBIT fits a cover into 64x64, keeping its shape, on black
            w, h = im.size
            dw, dh = (64, max(1, 64 * h // w)) if w >= h else (max(1, 64 * w // h), 64)
            exp_im = Image.new("RGB", (64, 64))
            exp_im.paste(im.resize((dw, dh), Image.LANCZOS), ((64 - dw) // 2, (64 - dh) // 2))
            exp_im.save(os.path.join(root, "expected-%02d.png" % ai))
        for ti, title in enumerate(titles):
            secs = 9 + (ti * 3 + ai) % 5                      # short: auto-advance is tested
            freq = 196 * 2 ** (((ai * 5 + ti * 2) % 12) / 12)
            meta = [title, artist, artist, album, "%d/%d" % (ti + 1, len(titles)), str(year),
                    GENRES.get(artist), COMPOSERS.get(artist)]
            extra = {k: v for k, v in (("genre", meta[6]), ("composer", meta[7]), ("lyrics", LYRICS.get(title))) if v}
            made[(album, title)] = (secs, freq, meta)
            base = os.path.join(d, "%02d %s" % (ti + 1, title))
            if how == "flac":
                out = base + ".flac"
                tone(out, ["-c:a", "flac"], secs, freq)
                f = FLAC(out)
                f.update({"title": title, "artist": artist, "albumartist": artist, "album": album,
                          "tracknumber": str(ti + 1), "date": str(year)})
                f.update(extra)
                f.add_picture(picture_block(img, *im.size))
                f.save()
            elif how in ("m4a", "m4a-exif", "m4a-png-jpeg") or synced:
                if synced:
                    rel = "iPod_Control/Music/F%02d/%s" % (ai, itunes_name(ai, ti))
                    out = os.path.join(root, rel)
                    os.makedirs(os.path.dirname(out), exist_ok=True)
                else:
                    out = base + ".m4a"
                tone(out, ["-c:a", "aac", "-b:a", "64k"], secs, freq)
                f = MP4(out)
                f.update({"\xa9nam": [title], "\xa9ART": [artist], "aART": [artist], "\xa9alb": [album],
                          "trkn": [(ti + 1, len(titles))], "\xa9day": [str(year)]})
                for k, v in (("\xa9gen", meta[6]), ("\xa9wrt", meta[7]), ("\xa9lyr", LYRICS.get(title))):
                    if v:
                        f[k] = [v]
                if how == "m4a":
                    f["covr"] = [MP4Cover(img, imageformat=MP4Cover.FORMAT_JPEG)]
                elif how == "m4a-exif":
                    f["covr"] = [MP4Cover(exif_jpeg(im), imageformat=MP4Cover.FORMAT_JPEG)]
                elif how == "m4a-png-jpeg":
                    f["covr"] = [MP4Cover(png(im.resize((200, 200))), imageformat=MP4Cover.FORMAT_PNG),
                                 MP4Cover(strip_app0(img), imageformat=MP4Cover.FORMAT_JPEG)]
                elif how == "itunes-png":                     # only iTunes' copy can be drawn
                    f["covr"] = [MP4Cover(png(im), imageformat=MP4Cover.FORMAT_PNG)]
                f.save()
                if synced:
                    named = album + " (Remastered)" if how == "itunes-renamed" else album
                    itdb.append("\t".join([rel, title, artist, artist, named, str(ti + 1),
                                           str(secs * 1000), art_src,
                                           "Road Trip" if title in ROAD_TRIP else "-"]))
            elif how in ("ogg", "ogg-coverart", "opus"):
                opus = how == "opus"
                out = base + (".opus" if opus else ".ogg")
                tone(out, ["-c:a", "libopus", "-b:a", "48k"] if opus else ["-c:a", "libvorbis", "-q:a", "0"],
                     secs, freq)
                f = (OggOpus if opus else OggVorbis)(out)
                f.update({"title": title, "artist": artist, "albumartist": artist, "album": album,
                          "tracknumber": str(ti + 1), "date": str(year)})
                f.update(extra)
                if how == "ogg-coverart":
                    f["coverart"] = [base64.b64encode(img).decode()]
                    f["coverartmime"] = ["image/jpeg"]
                else:
                    f["metadata_block_picture"] = [base64.b64encode(picture_block(img, *im.size).write()).decode()]
                f.save()
            else:
                out = base + ".mp3"
                raw = base + ".raw.mp3"
                tone(raw, ["-c:a", "libmp3lame", "-b:a", "64k", "-id3v2_version", "0", "-write_id3v1", "0",
                           "-write_xing", "0"], secs, freq)
                audio = open(raw, "rb").read()
                os.remove(raw)
                if how and how.startswith("id3"):
                    tag = id3_tag(how, meta, img, png(im.resize((200, 200))))
                else:
                    tag = plain_tag(meta)
                open(out, "wb").write(tag + audio)
            if title in LRC:
                open(base + ".lrc", "w").write(LRC[title])
            expected["tracks"] += 1
        expected["albums"].append({"artist": artist, "album": album, "how": how or "none",
                                   "tracks": titles, "cover": album not in NO_COVER, "index": ai})
    expected["artists"] = len({a["artist"] for a in expected["albums"]})
    # the second copies: same tags, same length
    expected["dupes"] = []
    for album, title, where, rate in DUPES:
        secs, freq, meta = made[(album, title)]
        d = os.path.join(root, where, meta[1], album)
        os.makedirs(d, exist_ok=True)
        no = int(meta[4].split("/")[0])
        if album == "Harbourmaster":                           # loose copy of an iTunes song
            out = os.path.join(d, "%02d %s.m4a" % (no, title))
            tone(out, ["-c:a", "aac", "-b:a", rate], secs, freq)
            f = MP4(out)
            f.update({"\xa9nam": [title], "\xa9ART": [meta[1]], "aART": [meta[2]], "\xa9alb": [album],
                      "trkn": [(no, int(meta[4].split("/")[1]))], "\xa9day": [meta[5]]})
            f.save()
            goes = "/" + os.path.relpath(out, root)
        else:
            out = os.path.join(d, "%02d %s (2).mp3" % (no, title))
            raw = out + ".raw"
            tone(raw, ["-f", "mp3", "-c:a", "libmp3lame", "-b:a", rate, "-id3v2_version", "0",
                       "-write_id3v1", "0", "-write_xing", "0"], secs, freq)
            audio = open(raw, "rb").read()
            os.remove(raw)
            open(out, "wb").write(plain_tag(meta) + audio)
            goes = "/" + os.path.relpath(os.path.join(d, "%02d %s.mp3" % (no, title)), root)
        expected["tracks"] += 1
        expected["dupes"].append({"album": album, "title": title, "goes": goes})
    # the iTunes database and artwork, as iTunes leaves them on a nano 2G
    lst = os.path.join(root, "itunes-covers", "songs.txt")
    open(lst, "w").write("\n".join(itdb) + "\n")
    tool = os.path.join(root, "itunes-covers", "mkitdb")
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "mkitdb.c")
    flags = subprocess.run(["pkg-config", "--cflags", "--libs", "libgpod-1.0"], capture_output=True,
                           text=True, check=True).stdout.split()
    subprocess.run(["cc", src, "-o", tool] + flags, check=True)
    subprocess.run([tool, root, lst], check=True)
    # what the iPod adds to iTunes' folder between syncs: play counts, and
    # On-The-Go playlists, both by song order in the database
    songs = [l.split("\t") for l in subprocess.run([tool, "dump", root], capture_output=True, text=True,
                                                     check=True).stdout.splitlines() if l.startswith("T\t")]
    itdir = os.path.join(root, "iPod_Control", "iTunes")
    ent = b"".join(struct.pack("<7I", 10 + i, 0, 0, 0, 0, 0, 0) for i in range(len(songs)))
    open(os.path.join(itdir, "Play Counts"), "wb").write(
        b"mhdp" + struct.pack("<3I", 0x60, 0x1c, len(songs)) + b"\0" * (0x60 - 16) + ent)
    order = [t[2] for t in songs]
    expected["play_counts"] = {t[1]: 10 + i for i, t in enumerate(songs)}
    for k, names in enumerate(OTG):
        idx = [order.index(n) for n in names]
        open(os.path.join(itdir, "OTGPlaylistInfo" + ("_%d" % k if k else "")), "wb").write(
            b"mhpo" + struct.pack("<4I", 0x14, 4, len(idx), 0) + struct.pack("<%dI" % len(idx), *idx))
    expected["otg"] = OTG
    expected["genres"] = sorted(set(GENRES.values()), key=str.lower) + ["Unknown Genre"]
    expected["composers"] = sorted(set(COMPOSERS.values()), key=str.lower) + ["Unknown Composer"]
    expected["road_trip"] = ROAD_TRIP
    expected["books"] = {"Wide Country": ["Fence Line"]}             # (iTunes marks it an audiobook: mkitdb.c)
    expected["films"] = make_films(root)
    pd = os.path.join(root, "Playlists")
    os.makedirs(pd, exist_ok=True)
    expected["playlists"] = {}
    for name, lines, songs in PLAYLISTS:
        if name.endswith(".m3u8"):
            data = b"\xef\xbb\xbf" + "\r\n".join(lines).encode() + b"\r\n"
        else:
            data = "\n".join(lines).encode()
        open(os.path.join(pd, name), "wb").write(data)
        expected["playlists"][name.rsplit(".", 1)[0]] = songs
    json.dump(expected, open(os.path.join(root, "expected.json"), "w"), indent=1)
    print("%d albums, %d tracks, %d artists" % (len(ALBUMS), expected["tracks"], expected["artists"]))


def plain_tag(meta):
    """ID3v2.3 with just the text frames"""
    frames = b"".join(text_frame(3, f, v) for f, v in zip(["TIT2", "TPE1", "TPE2", "TALB", "TRCK", "TYER", "TCON", "TCOM"],
                                                          meta) if v)
    frames += b"\x00" * 256
    return b"ID3\x03\x00\x00" + syncsafe(len(frames)) + frames


if __name__ == "__main__":
    main()
