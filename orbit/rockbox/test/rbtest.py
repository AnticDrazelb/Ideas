#!/usr/bin/env python3
"""Drive ORBIT inside Rockbox's own simulator and check what it does.

Runs the same script against any Rockbox version's nano2g simulator (3.15,
4.0, current development): it puts the test library from make_testlib.py on
the simulator's disk, indexes it with that version's own database tool,
launches ORBIT, works the clickwheel and buttons through xdotool on a virtual
X display, and checks ORBIT's trace log (written only by simulator builds of
the plugin) and the covers it caches, against what should happen.

    rbtest.py SIMDIR DBTOOL LIBDIR OUTDIR [--big BIGLIB]

SIMDIR   a Rockbox build configured with --type=s for ipodnano2g, with ORBIT
         installed into simdisk (make && make install)
DBTOOL   database.ipodnano2g from a --type=d build of the same version
LIBDIR   output of make_testlib.py
BIGLIB   optional: a folder holding Music/ with thousands of songs, for the
         memory limit test

Needs Xvfb, xdotool and Pillow. Exits non-zero if any check fails.
"""
import json, os, re, shutil, struct, subprocess, sys, time

from PIL import Image

DISPLAY = os.environ.get("ORBIT_TEST_DISPLAY", ":99")    # (one per simulator run at once)
CONFIG = """# written by ORBIT's tests
start in screen: root
root menu order: shortcuts, files, database, wps, settings, playlists, plugins, system_menu
shuffle: off
repeat: off
volume: -20
"""
SHORTCUTS = """[shortcut]
type: file
data: /.rockbox/rocks/apps/orbit.rock
name: ORBIT
"""


# The simulator's iPod buttons. Its keypad keys are the ones every Rockbox
# version maps the same way (Return, Escape and Space differ between them).
SELECT, MENU, PLAY, PREV, NEXT, FWD, BACK = "KP_5", "KP_Decimal", "KP_Add", "KP_4", "KP_6", "KP_2", "KP_8"

# the characters a playlist's name is typed with (ui.c): Done, then these
RING = "\1ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789&-'"
NOW = r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$"


def eq_presets():
    """ORBIT's EQ presets from src/eqpresets.h: names, and each one's
    Rockbox settings ([[cutoff, q, gain] x 10], precut)"""
    h = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "eqpresets.h")).read()
    block = h[h.index("eq_names[EQ_PRESETS]"):]
    names = re.findall(r'^\s+"(.*)",$', block[:block.index("};")], re.M)
    sets = []
    for ln in h[h.index("eq_settings[EQ_PRESETS]"):].splitlines()[1:len(names) + 1]:
        nums = [int(x) for x in re.findall(r"-?\d+", ln.split("/*")[0])]
        sets.append(([nums[i:i + 3] for i in range(0, 30, 3)], nums[30]))
    return names, sets


class Fail(Exception):
    pass


class Sim:
    def __init__(self, simdir, out):
        self.dir = simdir
        self.disk = os.path.join(simdir, "simdisk")
        self.rbdir = os.path.join(self.disk, ".rockbox")
        self.trace_path = os.path.join(self.rbdir, "orbit", "trace.log")
        self.out = out
        self.proc = None
        self.pos = 0                      # how far the trace has been read
        self.lines = []
        self.down_key, self.up_key = FWD, BACK

    # ------------------------------------------------------------ the disk
    def prepare(self, music, dbtool):
        for top in ("Music", "iPod_Control", "Playlists", "Movies"):
            shutil.rmtree(os.path.join(self.disk, top), ignore_errors=True)
            if os.path.isdir(os.path.join(music, top)):
                shutil.copytree(os.path.join(music, top), os.path.join(self.disk, top))
        for f in os.listdir(self.rbdir):
            if (f.startswith("database_") or f.startswith(".playlist_control") or f.startswith(".resume")
                    or f.startswith("config.cfg") or f in ("shortcuts.txt", "database.log", "nvram.bin")):
                os.remove(os.path.join(self.rbdir, f))
        shutil.rmtree(os.path.join(self.rbdir, "orbit"), ignore_errors=True)
        self.start_in(None)
        for f in os.listdir(self.disk):
            if f.endswith(".bmp"):
                os.remove(os.path.join(self.disk, f))
        open(os.path.join(self.rbdir, "config.cfg"), "w").write(CONFIG)
        open(os.path.join(self.rbdir, "shortcuts.txt"), "w").write(SHORTCUTS)
        r = subprocess.run([os.path.abspath(dbtool)], cwd=self.disk, capture_output=True, text=True)
        if not os.path.exists(os.path.join(self.rbdir, "database_idx.tcd")):
            raise Fail("database tool failed: " + r.stdout[-500:] + r.stderr[-500:])
        self.pos = 0
        self.lines = []

    def start_in(self, plugin):
        """Make Rockbox open `plugin` at power-on (4.0 and later), as Settings >
        General Settings > Startup/Shutdown > Start Screen does: an entry in
        rocks/plugin.dat keyed to the "Start Screen" string. Its checksum
        includes the build's string count, from the simulator's lang_enum.h.
        None puts the main menu back."""
        dat = os.path.join(self.rbdir, "rocks", "plugin.dat")
        cfg = os.path.join(self.rbdir, "config.cfg")
        # Rockbox saves its settings to config.cfg.new and swaps that in at
        # the next start, so a pending one would replace what's written here
        for f in (dat, cfg + ".new"):
            if os.path.exists(f):
                os.remove(f)
        if not plugin:
            open(cfg, "w").write(CONFIG)
            return
        ids = {}
        for ln in open(os.path.join(self.dir, "lang_enum.h")):
            m = re.match(r"\s*(LANG_\w+),", ln)
            if m:
                if m.group(1) == "LANG_LAST_INDEX_IN_ARRAY":
                    break
                ids[m.group(1)] = len(ids)
        # struct open_plugin_entry_t: hash, lang_id, checksum, name[33],
        # path[261], param[261]; 568 bytes with padding
        csum = (568 << 16) + 0 + 4 + 8 + 12 + 45 + 306 + len(ids)
        entry = struct.pack("<IiI33s261s261s", fnv("Start Screen", 0x811C9DC5), ids["LANG_START_SCREEN"],
                            csum, os.path.basename(plugin).encode(), plugin.encode(), b"")
        open(dat, "wb").write(entry + b"\0")
        open(cfg, "w").write(CONFIG.replace("start in screen: root", "start in screen: plugin"))

    # ------------------------------------------------------------ the simulator
    def start(self):
        if subprocess.run(["pgrep", "-f", "Xvfb " + DISPLAY], capture_output=True).returncode:
            subprocess.Popen(["Xvfb", DISPLAY, "-screen", "0", "800x900x24"],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            time.sleep(1.5)
        env = dict(os.environ, DISPLAY=DISPLAY, SDL_AUDIODRIVER="dummy")
        self.log = open(os.path.join(self.out, "rockboxui.log"), "a")
        self.proc = subprocess.Popen(["./rockboxui"], cwd=self.dir, env=env, stdout=self.log, stderr=self.log)
        for _ in range(180):               # 45 s: slow when the machine is busy
            r = subprocess.run(["xdotool", "search", "--onlyvisible", "--pid", str(self.proc.pid)],
                               capture_output=True, text=True, env=env)
            if r.stdout.strip():
                self.win = r.stdout.split()[0]
                break
            time.sleep(0.25)
        else:
            raise Fail("simulator window never appeared")
        time.sleep(3)                      # boot

    def stop(self):
        if self.proc:
            self.proc.terminate()
            try:
                self.proc.wait(5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
            self.proc = None

    def xdo(self, *args):
        subprocess.run(["xdotool"] + list(args), env=dict(os.environ, DISPLAY=DISPLAY),
                       capture_output=True)

    # Rockbox reads the buttons once a tick (10 ms), so a key has to stay
    # down for a few ticks to be seen. Keys go to the window under the
    # pointer: there's no window manager to give it focus.
    def press(self, name, secs):
        self.xdo("mousemove", "--window", self.win, "20", "20")
        self.xdo("keydown", name)
        time.sleep(secs)
        self.xdo("keyup", name)

    def key(self, name, times=1, gap=0.4):
        for _ in range(times):
            self.press(name, 0.1)
            time.sleep(gap)

    def act(self, name, expect, timeout=1.5, tries=3):
        """press a button ORBIT reacts to in its trace; if the reaction
        never comes the press didn't reach the simulator (it drops the odd
        one while busy), so press again. Returns the trace index before."""
        for _ in range(tries):
            n = self.mark()
            self.key(name, gap=0.1)
            if self.wait(expect, n, timeout):
                return n
        raise Fail("no reaction to %s (waiting for %r)" % (name, expect))

    def hold(self, name, secs):
        self.press(name, secs)
        time.sleep(0.4)

    def lcd(self, name):
        """the simulator's own screendump (F5) of the LCD, enlarged 3x"""
        before = set(f for f in os.listdir(self.disk) if f.endswith(".bmp"))
        self.xdo("mousemove", "--window", self.win, "20", "20")
        self.xdo("key", "F5")
        time.sleep(0.8)
        new = [f for f in os.listdir(self.disk) if f.endswith(".bmp") and f not in before]
        if not new:
            return None
        src = os.path.join(self.disk, new[0])
        dst = os.path.join(self.out, name + ".png")
        Image.open(src).resize((176 * 3, 132 * 3), Image.NEAREST).save(dst)
        os.remove(src)
        return dst

    # ------------------------------------------------------------ the trace
    def read(self):
        if os.path.exists(self.trace_path):
            with open(self.trace_path, "rb") as f:
                f.seek(self.pos)
                data = f.read()
            cut = data.rfind(b"\n") + 1
            self.pos += cut
            for ln in data[:cut].decode("utf-8", "replace").splitlines():
                self.lines.append(ln.split(" ", 1)[1] if " " in ln else ln)
        return self.lines

    def mark(self):
        self.read()
        return len(self.lines)

    def wait(self, pattern, since, timeout=10.0):
        """the first trace line at or after index `since` matching pattern"""
        rx = re.compile(pattern)
        end = time.time() + timeout
        while True:
            for i in range(since, len(self.read())):
                m = rx.search(self.lines[i])
                if m:
                    return m
            if time.time() > end:
                return None
            time.sleep(0.2)

    def last(self, pattern):
        rx = re.compile(pattern)
        for ln in reversed(self.read()):
            m = rx.search(ln)
            if m:
                return m
        return None

    def where(self):
        m = self.last(r"^ui (.*)\|(\d+)\|(.*)\|(\d)$")
        return (m.group(1), int(m.group(2)), m.group(3), int(m.group(4))) if m else None

    # ------------------------------------------------------------ getting about
    def launch(self, ui=True):
        """from Rockbox's main menu: Shortcuts > ORBIT"""
        n = self.mark()
        self.key(SELECT, gap=1.0)
        self.key(SELECT)
        if not self.wait(r"^start api=", n, 10):
            raise Fail("ORBIT didn't start")
        if not ui:
            return
        if not self.wait(r"^ui ", n, 30):
            raise Fail("ORBIT never drew its UI")
        time.sleep(0.5)

    def calibrate(self):
        """check the wheel: scrolling forward moves down a list"""
        before = self.where()
        n = self.mark()
        self.key(FWD)
        self.wait(r"^ui ", n, 2)
        after = self.where()
        if not (after and before and after[1] == before[1] + 1):
            raise Fail("the wheel doesn't move the selection (%r -> %r)" % (before, after))
        self.key(BACK)
        time.sleep(0.4)

    def select_row(self, label, limit=60, up_first=False):
        """move the selection to the row called label (looking down the list
        first, or up with up_first)"""
        for key in ((self.up_key, self.down_key) if up_first else (self.down_key, self.up_key)):
            stuck = 0
            for _ in range(limit):
                w = self.where()
                if w and w[2] == label:
                    return w
                self.key(key, gap=0.45)
                stuck = stuck + 1 if self.where() == w else 0
                if stuck == 2:              # the end of the list (twice: a key can go missing)
                    break
        w = self.where()
        if w and w[2] == label:
            return w
        raise Fail("couldn't find row %r (at %r)" % (label, self.where()))

    def back_home(self):
        for _ in range(8):
            w = self.where()
            if w and w[0] == "Orbit" and not w[3]:
                return
            self.key(MENU, gap=0.6)
        raise Fail("couldn't get back home (at %r)" % (self.where(),))

    def open(self, label):
        self.select_row(label)
        n = self.mark()
        self.key(SELECT, gap=0.8)
        return n

    def options(self, secs=0.8):
        """hold ⏯: ORBIT's options for what's selected"""
        n = self.mark()
        self.hold(PLAY, secs)
        if not self.wait(r"^ui Options\|", n, 2):
            raise Fail("holding ⏯ didn't bring up the options (at %r)" % (self.where(),))
        time.sleep(0.3)
        return n

    def option(self, label):
        """one of the options: returns the trace index before choosing it"""
        self.options()
        n = self.open(label)
        # Every option leaves the list (or switches off). If, after a while,
        # nothing at all has happened and it's still there, the key went
        # missing: press it again.
        if label != "Switch Off" and not self.wait(r"^(ui (?!Options\|)|insert |toast |play |power )", n, 1.5):
            w = self.where()
            if w and w[0] == "Options" and w[2] == label:
                self.key(SELECT, gap=0.8)
        return n

    def labels(self, limit=30):
        """every row of the list on screen, top to bottom"""
        for _ in range(limit):
            w = self.where()
            if w and w[1] == 0:
                break
            self.key(self.up_key, gap=0.3)
        out = []
        for _ in range(limit):
            w = self.where()
            out.append(w[2])
            self.key(self.down_key, gap=0.35)
            if self.where() == w:
                self.key(self.down_key, gap=0.5)       # (a key can go missing)
                if self.where() == w:
                    break
        return out

    def ring_to(self, i):
        """typing a name: turn the wheel to the ring's i-th character"""
        for _ in range(len(RING) + 10):
            w = self.where()
            if w and w[1] == i:
                return
            self.key(self.down_key if w and w[1] < i else self.up_key, gap=0.3)
        raise Fail("couldn't turn to %r (at %r)" % (RING[i], self.where()))

    def type_name(self, text):
        """type text on the ring (each character with the centre button),
        then Done. Returns the name as it read after each character, and
        the trace index before Done"""
        typed = []
        for ch in text:
            self.ring_to(RING.index(ch.upper()))
            n = self.mark()
            self.key(SELECT, gap=0.2)
            self.wait(r"^ui ", n, 2)
            time.sleep(0.2)
            typed.append(self.where()[2])
        self.ring_to(0)
        n = self.mark()
        self.key(SELECT, gap=0.8)
        return typed, n

    def exited(self, secs):
        """did the simulator quit by itself (the iPod switching off)?"""
        if not self.proc:
            return True
        try:
            self.proc.wait(secs)
        except subprocess.TimeoutExpired:
            return False
        self.proc = None
        return True


# ------------------------------------------------------------ checks

class Report:
    def __init__(self, name):
        self.name, self.checks = name, []

    def check(self, what, ok, detail=""):
        self.checks.append({"check": what, "ok": bool(ok), "detail": str(detail)})
        print("  %s  %s%s" % ("PASS" if ok else "FAIL", what, "  (" + str(detail) + ")" if detail else ""), flush=True)
        return ok


def fnv(s, h):
    for c in s.encode("utf-8"):
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return h


def cover_error(cache_file, expected_png):
    """mean difference per channel between ORBIT's cached cover (RGB565,
    64x64) and the source picture scaled the same way"""
    raw = open(cache_file, "rb").read()
    px = struct.unpack("<%dH" % (len(raw) // 2), raw)
    exp = Image.open(expected_png).convert("RGB").load()
    err = 0
    for i, p in enumerate(px):
        r, g, b = (p >> 11) << 3, ((p >> 5) & 63) << 2, (p & 31) << 3
        er, eg, eb = exp[i % 64, i // 64]
        err += abs(r - er) + abs(g - eg) + abs(b - eb)
    return err / (len(px) * 3)


def itdb_dump(lib, mount):
    """what libgpod (the library iTunes alternatives sync with) reads in the
    iPod's iTunes folder: songs {path: (title, plays)}, in order, and
    playlists {name: [paths]} (the master playlist's name starts with *)"""
    r = subprocess.run([os.path.join(lib, "itunes-covers", "mkitdb"), "dump", mount],
                       capture_output=True, text=True)
    if r.returncode:
        return None, None
    songs, lists = {}, {}
    for ln in r.stdout.splitlines():
        f = ln.split("\t")
        if f[0] == "T":
            songs[f[1]] = (f[2], int(f[3]))
        elif f[0] == "P":
            lists[f[1]] = f[2:]
    return songs, lists


def itdb_ratings(lib, mount):
    """each song's rating as libgpod reads it (0..100, 20 a star)"""
    r = subprocess.run([os.path.join(lib, "itunes-covers", "mkitdb"), "dump", mount],
                       capture_output=True, text=True)
    return {f[1]: int(f[4]) for f in (l.split("\t") for l in r.stdout.splitlines())
            if f[0] == "T" and len(f) > 4}


def itdb_indexes(path):
    """the master playlist's sort indexes (mhod 52) and their letter tables
    (mhod 53), raw, from each list of playlists in an iTunesDB"""
    d = open(path, "rb").read()
    u32 = lambda o: struct.unpack_from("<I", d, o)[0]
    if d[:4] != b"mhbd":
        return None
    out, p = [], u32(4)
    for _ in range(u32(20)):
        if d[p:p + 4] != b"mhsd":
            return None
        hl, total, typ = u32(p + 4), u32(p + 8), u32(p + 12)
        if typ in (2, 3):
            q = p + hl
            lhl, count = u32(q + 4), u32(q + 8)
            q += lhl
            for _ in range(count):
                yhl, ytotal, nmhod = u32(q + 4), u32(q + 8), u32(q + 12)
                if d[q + 20]:                               # the master playlist
                    m = q + yhl
                    for _ in range(nmhod):
                        mtotal, mtype = u32(m + 8), u32(m + 12)
                        if mtype in (52, 53):
                            out.append((typ, d[m:m + mtotal]))
                        m += mtotal
                q += ytotal
        p += total
    return out


def itdb_rewrite(lib, db, out):
    """libgpod reads an iTunesDB and writes it again, its indexes made afresh"""
    os.makedirs(os.path.join(out, "iPod_Control", "iTunes"), exist_ok=True)
    r = subprocess.run([os.path.join(lib, "itunes-covers", "mkitdb"), "rewrite", db, out], capture_output=True)
    return os.path.join(out, "iPod_Control", "iTunes", "iTunesDB") if not r.returncode else None


def run(simdir, dbtool, lib, out, big=None):
    os.makedirs(out, exist_ok=True)
    exp = json.load(open(os.path.join(lib, "expected.json")))
    sim = Sim(simdir, out)
    rep = Report(os.path.basename(simdir.rstrip("/")))
    try:
        sim.prepare(lib, dbtool)
        sim.start()
        sim.launch()
        api = sim.last(r"^start api=(\d+)")
        rep.check("ORBIT starts", api, "plugin API %s" % (api.group(1) if api else "?"))
        lib_ln = sim.wait(r"^lib tracks=(\d+) albums=(\d+) artists=(\d+) truncated=(\d)", 0, 30)
        rep.check("library read from the database",
                  lib_ln and (int(lib_ln.group(1)), int(lib_ln.group(2)), int(lib_ln.group(3)), lib_ln.group(4))
                  == (exp["tracks"], len(exp["albums"]), exp["artists"], "0"),
                  lib_ln.group(0) if lib_ln else "no library line")
        ia = sim.wait(r"^ipod art albums=(\d+) pictures=(\d+) by_path=(\d+)", 0, 5)
        synced = sum(1 for a in exp["albums"] if a["how"] in ("itunes", "itunes-png", "itunes-wide"))
        renamed = sum(len(a["tracks"]) for a in exp["albums"] if a["how"] == "itunes-renamed")
        rep.check("iTunes' own artwork found for the synced albums (iTunesDB + ArtworkDB); "
                  "songs iTunes names differently kept by path",
                  ia and ia.groups() == (str(synced), str(synced), str(renamed)), ia and ia.group(0))
        sim.lcd("01-home")
        n = sim.mark()
        sim.calibrate()
        clicks = sum(1 for l in sim.read()[n:] if l == "click")
        rep.check("the wheel clicks as the selection moves (on the iPod's own clicker; "
                  "the simulator has none, so this checks the call)", clicks >= 1, "%d clicks" % clicks)

        # ---------------------------------------------------- every kind of cover
        n = sim.open("Albums")
        names = sorted([a["album"] for a in exp["albums"]], key=str.lower)
        for name in names:                 # walk the shelf slowly so every cover is asked for
            sim.select_row(name)
            time.sleep(0.9)
        sim.wait(r"^art album=%d " % (len(names) - 1), n, 15)
        time.sleep(2)
        sim.lcd("02-albums")
        arts = {}
        for ln in sim.read()[n:]:
            m = re.match(r"^art album=(\d+) src=(\S+) size=(\d+)x(\d+)", ln)
            if m:
                arts[int(m.group(1))] = (m.group(2), int(m.group(3)), int(m.group(4)))
        api_no = int(api.group(1)) if api else 0
        for i, name in enumerate(names):
            a = next(x for x in exp["albums"] if x["album"] == name)
            src, w, h = arts.get(i, ("never asked for", 0, 0))
            # Rockbox decodes progressive JPEGs from the 2025 development
            # builds on (API 287 here); 4.0 and older can't
            want = a["cover"] or (a["how"] == "progressive.jpg" and api_no >= 287)
            # where it should come from, where that's certain
            src_want = ("ipod" if a["how"].startswith("itunes") else
                        "extracted" if a["how"] in ("m4a-exif", "m4a-png-jpeg") else None)
            if want:
                cache = os.path.join(sim.rbdir, "orbit", "%08x.565" % fnv(a["album"], fnv(a["artist"], 2166136261)))
                err = cover_error(cache, os.path.join(lib, "expected-%02d.png" % a["index"])) if os.path.exists(cache) else 999
                rep.check("cover: %s (%s)" % (name, a["how"]), w > 0 and err < 24 and src_want in (None, src),
                          "%s %dx%d, differs from the source by %.1f/255" % (src, w, h, err))
            else:
                rep.check("cover: %s (%s) shows the placeholder" % (name, a["how"]), w == 0, src)
        sim.back_home()

        # ---------------------------------------------------- playing an album
        night = next(a for a in exp["albums"] if a["album"] == "Night Ferry")["tracks"]
        sim.open("Albums")
        sim.open("Night Ferry")
        n = sim.open("The Purser")
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        rep.check("play the 3rd song of 8", m and m.groups() == ("2", "8", "The Purser"), m and m.group(0))
        time.sleep(1.0)
        w = sim.where()
        rep.check("Now Playing opens", w and w[3] == 1, w)
        sim.lcd("03-now-playing")

        n = sim.act(NEXT, r"^next$")
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        rep.check("next", m and m.groups() == ("3", "8", night[3]), m and m.group(0))

        n = sim.act(PREV, r"^prev elapsed=")
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        rep.check("previous, early in a song, goes back", m and m.groups() == ("2", "8", "The Purser"), m and m.group(0))

        time.sleep(6)                      # (playback can take a moment to get going)
        n = sim.act(PREV, r"^prev elapsed=")
        time.sleep(1.5)
        lines = sim.read()[n:]
        el = sim.wait(r"^prev elapsed=(\d+)", n, 1)
        rep.check("previous, later in a song, restarts it",
                  el and int(el.group(1)) > 3000 and "prev restart" in lines
                  and not any(l.startswith("now ") for l in lines), lines)

        n = sim.act(PLAY, r"^toggle playing=0")
        ok1 = sim.wait(r"^toggle playing=0", n, 3)
        sim.act(PLAY, r"^toggle playing=1")
        ok2 = sim.wait(r"^toggle playing=1", n, 3)
        rep.check("pause and resume", ok1 and ok2)

        # hold ⏭ / ⏮ in Now Playing: fast-forward and rewind through the song
        song = sim.last(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$").group(3)
        n = sim.mark()
        sim.hold(NEXT, 1.4)
        ff = sim.wait(r"^seek ms=(\d+)", n, 2)
        lines = sim.read()[n:]
        rep.check("hold ⏭: fast-forwards in the song (it doesn't skip it)",
                  ff and int(ff.group(1)) > 3000 and "next" not in lines
                  and not any(l.startswith("now ") for l in lines), lines)
        n = sim.mark()
        sim.hold(PREV, 1.0)
        rw = sim.wait(r"^seek ms=(\d+)", n, 2)
        lines = sim.read()[n:]
        rep.check("hold ⏮: rewinds in the same song",
                  ff and rw and int(rw.group(1)) < int(ff.group(1))
                  and not any(l.startswith("prev") or l.startswith("now ") for l in lines), lines)

        # each key (a scroll step: a notch of the wheel) is one notch, 2 dB
        time.sleep(0.5)
        n = sim.mark()
        sim.key(sim.down_key, times=3, gap=0.3)
        time.sleep(0.6)
        up = [int(l.split("db=")[1]) for l in sim.read()[n:] if l.startswith("volume pct=")]
        sim.lcd("04-volume")
        rep.check("the wheel turns the volume a notch (2 dB) at a time in Now Playing",
                  len(up) >= 2 and up == [-20 + 2 * (i + 1) for i in range(len(up))], up)
        n = sim.mark()
        sim.key(sim.up_key, times=len(up), gap=0.3)
        time.sleep(0.6)
        down = [int(l.split("db=")[1]) for l in sim.read()[n:] if l.startswith("volume pct=")]
        rep.check("and back down the same way", down and down[-1] == -20
                  and down == [up[-1] - 2 * (i + 1) for i in range(len(down))], down)

        # ---------------------------------------------------- shuffle mid-song
        sim.key(MENU, gap=0.6)              # close Now Playing
        sim.back_home()
        sim.open("Settings")
        sim.select_row("Shuffle")
        now = sim.last(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$")
        playing = now.group(3)
        n = sim.mark()
        sim.key(SELECT, gap=1.5)
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        rep.check("shuffle on: the song keeps playing, first in the new order",
                  sim.wait(r"^shuffle on=1$", n, 3) and m and m.groups() == ("0", "8", playing), m and m.group(0))
        sim.back_home()
        sim.select_row("Now Playing", up_first=True)
        sim.key(SELECT, gap=0.8)           # Now Playing, where ⏭ is the next song
        # (the test songs are short: compare with whatever is playing now)
        b = sim.last(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$")
        n = sim.act(NEXT, r"^next$")
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        rep.check("shuffled: next plays another song of the album",
                  m and b and int(m.group(1)) == int(b.group(1)) + 1 and m.group(3) in night
                  and m.group(3) != b.group(3), "%s -> %s" % (b and b.group(0), m and m.group(0)))
        sim.lcd("05-shuffled")
        sim.key(MENU, gap=0.6)              # close Now Playing
        sim.back_home()
        sim.open("Settings")
        sim.select_row("Shuffle")
        playing = sim.last(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$").group(3)
        n = sim.mark()
        sim.key(NEXT, gap=1.5)              # outside Now Playing ⏭ opens, like the centre button
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        rep.check("shuffle off, with ⏭ (it selects outside Now Playing): same song, back at its place",
                  sim.wait(r"^shuffle on=0$", n, 3) and not sim.wait(r"^next$", n, 0) and m
                  and m.group(3) == playing and int(m.group(1)) == night.index(playing), m and m.group(0))

        # ---------------------------------------------------- repeat
        sim.select_row("Repeat")
        n = sim.mark()
        sim.key(SELECT, times=3, gap=0.8)
        modes = [l for l in sim.read()[n:] if l.startswith("repeat mode=")]
        rep.check("repeat: all, one, off", modes == ["repeat mode=1", "repeat mode=2", "repeat mode=0"], modes)
        n = sim.mark()
        sim.key(PREV, gap=0.8)
        w = sim.where()
        rep.check("⏮ goes back outside Now Playing (and doesn't touch the music)",
                  w and w[0] == "Orbit" and not any(l.startswith("prev") for l in sim.read()[n:]), w)

        # ---------------------------------------------------- the queue running on
        # (from a known place: shuffling may have left us on the last song)
        sim.back_home()
        sim.open("Albums")
        sim.open("Night Ferry")
        n = sim.open(night[1])
        sim.wait(r"^now track=\d+ pos=1 ", n, 10)
        n = sim.mark()
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 20)
        rep.check("the next song follows on its own",
                  m and m.groups() == ("2", "8", night[2]), m and m.group(0))
        sim.key(MENU, gap=0.6)

        # ---------------------------------------------------- leaving and coming back
        n = sim.mark()
        sim.hold(MENU, 1.6)
        rep.check("hold MENU leaves ORBIT", sim.wait(r"^exit$", n, 3))
        time.sleep(1.5)
        before = sim.last(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$")
        sim.launch()
        n0 = sim.last(r"^start api=") and len(sim.lines) - 1
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n0 - 5 if n0 > 5 else 0, 10)
        m = sim.last(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$")
        q = sim.last(r"^queue restored=(\d) n=(\d+)")
        rep.check("the music played on, and ORBIT knows where it is when it comes back",
                  m and m.group(3) in night and int(m.group(1)) == night.index(m.group(3)) and m.group(2) == "8",
                  "%s%s" % (m and m.group(0), " / " + q.group(0) if q else ""))
        sim.lcd("06-back-home")

        # ---------------------------------------------------- the end of a queue
        sim.back_home()
        sim.open("Albums")
        sim.open("Copper Sun")
        n = sim.open("Verdigris")
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        rep.check("play the last song of an album", m and m.groups() == ("2", "3", "Verdigris"), m and m.group(0))
        time.sleep(1)
        n = sim.act(NEXT, r"^next$")
        time.sleep(1.5)
        lines = sim.read()[n:]
        rep.check("next on the last song does nothing (as in Rockbox)",
                  not any(l.startswith("now ") or l == "stopped" for l in lines), lines)
        n = sim.mark()
        stop = sim.wait(r"^stopped$", n, 20)
        time.sleep(1.5)
        w = sim.where()
        rep.check("at the end the music stops and Now Playing closes", stop and w and w[3] == 0, w)
        sim.lcd("07-stopped")

        sim.back_home()
        sim.open("Albums")
        sim.open("Copper Sun")
        n = sim.open("Patina")
        sim.wait(r"^now track=", n, 10)
        time.sleep(0.8)
        n = sim.act(PREV, r"^prev elapsed=")
        time.sleep(1.2)
        lines = sim.read()[n:]
        rep.check("previous on the first song restarts it", "prev restart" in lines
                  and not any(l.startswith("now ") for l in lines), lines)

        # ---------------------------------------------------- shuffle all
        sim.key(MENU, gap=0.6)
        sim.back_home()
        n = sim.open("Shuffle All")
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 20)
        p = sim.wait(r"^play n=(\d+) .* shuffle=1", n, 5)
        music = exp["tracks"] - sum(len(c) for c in exp["books"].values())     # (audiobooks left out)
        rep.check("shuffle all (not audiobooks)", p and p.group(1) == str(music) and m and m.group(1) == "0"
                  and m.group(2) == str(music), m and m.group(0))
        sim.lcd("08-shuffle-all")
        time.sleep(1.5)
        n = sim.act(PLAY, r"^toggle playing=0")
        paused = sim.last(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$")
        sim.hold(MENU, 1.6)
        sim.stop()                         # the simulator powers off as the iPod does

        # ---------------------------------------------------- after power-off: resume
        sim.start()
        n = sim.mark()
        sim.launch()
        r = sim.wait(r"^resumable index=(-?\d+) elapsed=(\d+) title=(.*)$", n, 10)
        time.sleep(0.5)
        w = sim.where()
        rep.check("after power-off, home offers Now Playing for the song that was playing",
                  r and paused and int(r.group(2)) > 1000 and r.group(3) == paused.group(3)
                  and w and w[0] == "Orbit" and w[2] == "Now Playing",
                  "%s / %s" % (r and r.group(0), w))
        sim.lcd("09-resume")
        n = sim.act(SELECT, r"^resume index=")
        rs = sim.wait(r"^resume index=(-?\d+) elapsed=(\d+)", n, 1)
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        time.sleep(0.8)
        w = sim.where()
        rep.check("the card plays it again, from the same place in the same queue, in Now Playing",
                  rs and r and rs.groups() == r.groups()[:2] and m and m.group(3) == r.group(3)
                  and m.group(1) == paused.group(1) and m.group(2) == str(music) and w and w[3] == 1,
                  "%s / %s / %s" % (rs and rs.group(0), m and m.group(0), w))
        n = sim.act(PREV, r"^prev elapsed=")
        el = sim.wait(r"^prev elapsed=(\d+)", n, 1)
        rep.check("it went on from where it stopped, not the start of the song",
                  el and r and int(el.group(1)) >= int(r.group(2)) - 300, el and el.group(0))

        # the same with ⏯, after pausing and powering off again
        time.sleep(1.5)
        sim.act(PLAY, r"^toggle playing=0")
        paused = sim.last(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$")
        sim.hold(MENU, 1.6)
        sim.stop()
        sim.start()
        n = sim.mark()
        sim.launch()
        r = sim.wait(r"^resumable index=(-?\d+) elapsed=(\d+) title=(.*)$", n, 10)
        time.sleep(0.5)
        n = sim.act(PLAY, r"^resume index=")
        rs = sim.wait(r"^resume index=(-?\d+) elapsed=(\d+)", n, 1)
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        time.sleep(0.8)
        w = sim.where()
        rep.check("⏯ on the home screen does the same",
                  r and paused and r.group(3) == paused.group(3) and rs and rs.groups() == r.groups()[:2]
                  and m and m.group(3) == r.group(3) and m.group(1) == paused.group(1) and w and w[3] == 1, "%s / %s / %s" % (r and r.group(0), m and m.group(0), w))
        sim.hold(MENU, 1.6)
        sim.stop()

        # ---------------------------------------------------- ORBIT as the start screen
        if api_no >= 273:                  # 3.15 can't start in a plugin
            sim.start_in("/.rockbox/rocks/apps/orbit.rock")
            n = sim.mark()
            sim.start()
            m = sim.wait(r"^db ready=(\d) waited=(\d+)", n, 30)
            lib_ln = sim.wait(r"^lib tracks=(\d+)", n, 30)
            ui = sim.wait(r"^ui ", n, 30)
            rep.check("ORBIT as the start screen: it opens at power-on, with the library",
                      m and m.group(1) == "1" and lib_ln and int(lib_ln.group(1)) == exp["tracks"] and ui,
                      m and m.group(0))
            sim.lcd("10-start-screen")
            n = sim.mark()
            sim.hold(MENU, 1.6)
            rep.check("and hold MENU still leaves it", sim.wait(r"^exit$", n, 3))
            sim.stop()
            sim.start_in(None)

        # ---------------------------------------------------- the options: hold ⏯
        itunes = os.path.join(sim.disk, "iPod_Control", "iTunes")
        on_disk = lambda p: os.path.join(sim.disk, p.lstrip(":/").replace(":", "/"))
        songs0, lists0 = itdb_dump(lib, sim.disk)
        by_title = {t: p for p, (t, _) in (songs0 or {}).items()}
        sim.start_in(None)                              # Rockbox's settings as at the start: shuffle off
        sim.start()
        sim.launch()
        sim.open("Albums")
        sim.open("Night Ferry")
        sim.select_row(night[0])
        n = sim.options()
        w = sim.where()
        lines = sim.read()[n:]
        rep.check("hold ⏯ brings up the options for the selected song (and leaves the music alone)",
                  w and w[0] == "Options" and w[2] == "Play Next"
                  and not any(l.startswith(("toggle", "play n=")) for l in lines), w)
        sim.lcd("15-options")
        opts = sim.labels()
        rep.check("a song's options (no Go to Album: it's the album on screen)",
                  opts == ["Play Next", "Add to Up Next", "Add to Playlist…", "Go to Artist", "Delete Song…",
                           "Sleep Timer", "Switch Off"],
                  opts)
        sim.key(MENU, gap=0.6)
        w = sim.where()
        rep.check("MENU puts them away", w and w[0] == "Night Ferry", w)
        if api_no >= 273:
            # Rockbox switches off once ⏯ has been held about 2.9 s (41 button
            # repeats); not while ORBIT uses it (3.15 can't be told, so there it
            # still does). The control, at the end, holds it outside ORBIT.
            n = sim.mark()
            sim.hold(PLAY, 4.5)
            w = sim.where()
            rep.check("holding ⏯ longer doesn't switch the iPod off while ORBIT runs",
                      not sim.exited(2) and w and w[0] == "Options", w)
            sim.key(MENU, gap=0.6)

        # ---------------------------------------------------- Play Next and Up Next
        sim.select_row(night[0])
        n = sim.open(night[0])
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        rep.check("play an album from its first song", m and m.groups() == ("0", "8", night[0]), m and m.group(0))
        sim.act(PLAY, r"^toggle playing=0")             # paused: the test songs are short
        sim.key(MENU, gap=0.6)                          # Now Playing away
        sim.key(MENU, gap=0.8)                          # back to the albums
        ins = []
        for album, title, how in (("Field Notes", "Barn Owl", "Add to Up Next"),
                                  ("Field Notes", "Skylark", "Add to Up Next"),
                                  ("Field Notes", "Hedgerow", "Play Next"),
                                  ("Glasshouse", "Mirrors", "Add to Up Next")):
            w = sim.where()
            if w[0] != album:
                if w[0] != "Albums":
                    sim.key(MENU, gap=0.8)
                sim.open(album)
            sim.select_row(title)
            n = sim.option(how)
            m = sim.wait(r"^insert n=(\d+) next=(\d) .*count=(\d+)", n, 5)
            ins.append(m and m.groups())
            time.sleep(0.5)
        rep.check("Add to Up Next, Up Next, Play Next, Up Next: each goes in",
                  ins == [("1", "0", "9"), ("1", "0", "10"), ("1", "1", "11"), ("1", "0", "12")], ins)
        w = sim.where()
        rep.check("and the list stays where it was", w and w[0] == "Glasshouse" and w[2] == "Mirrors" and not w[3], w)
        sim.back_home()
        sim.select_row("Now Playing", up_first=True)
        sim.key(SELECT, gap=0.8)
        sim.act(PLAY, r"^toggle playing=1")
        order = []
        for _ in range(5):
            n = sim.act(NEXT, r"^next$")
            m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
            order.append(m and (int(m.group(1)), m.group(3)))
        count = sim.last(r"^now track=\d+ pos=(-?\d+) count=(\d+)")
        rep.check("they play in iPhone order: Play Next first, then Up Next in the order added, then the album",
                  order == [(1, "Hedgerow"), (2, "Barn Owl"), (3, "Skylark"), (4, "Mirrors"), (5, night[1])]
                  and count and count.group(2) == "12", order)

        # ---------------------------------------------------- the sleep timer
        n = sim.option("Sleep Timer")
        sim.select_row("15")
        sim.lcd("16-sleep-timer")
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        st = sim.wait(r"^sleep minutes=(\d+) left=(\d+)", n, 3)
        w = sim.where()
        rep.check("Sleep Timer: 15 minutes, Rockbox's own timer (it fades out and switches off)",
                  st and st.group(1) == "15" and 840 <= int(st.group(2)) <= 900 and w and w[3] == 1,
                  "%s / %s" % (st and st.group(0), w))
        sim.option("Sleep Timer")
        sim.select_row("0", up_first=True)
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        st = sim.wait(r"^sleep minutes=(\d+) left=(\d+)", n, 3)
        rep.check("and Off", st and st.groups() == ("0", "0"), st and st.group(0))
        sim.key(MENU, gap=0.6)

        # ---------------------------------------------------- Up Next in a shuffled queue
        # (Rockbox's shuffled queues wrap round the end of its list)
        sim.back_home()
        sim.open("Settings")
        sim.select_row("Shuffle")
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        on = sim.wait(r"^shuffle on=1$", n, 3)
        sim.back_home()
        sim.open("Albums")
        sim.open("Night Ferry")
        n = sim.open(night[0])
        p = sim.wait(r"^play n=(\d+) .*shuffle=(\d)", n, 10)
        sim.wait(r"^now track=", n, 10)
        sim.act(PLAY, r"^toggle playing=0")
        sim.key(MENU, gap=0.6)
        sim.key(MENU, gap=0.8)
        sim.open("Field Notes")
        ins = []
        for title, how in (("Barn Owl", "Add to Up Next"), ("Hedgerow", "Play Next"), ("Skylark", "Add to Up Next")):
            sim.select_row(title)
            n = sim.option(how)
            m = sim.wait(r"^insert n=(\d+) next=(\d) .*count=(\d+)", n, 5)
            ins.append(m and m.groups())
            time.sleep(0.5)
        sim.back_home()
        sim.select_row("Now Playing", up_first=True)
        sim.key(SELECT, gap=0.8)
        sim.act(PLAY, r"^toggle playing=1")
        order = []
        for _ in range(3):
            n = sim.act(NEXT, r"^next$")
            m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
            order.append(m and (int(m.group(1)), m.group(3)))
        count = sim.last(r"^now track=\d+ pos=(-?\d+) count=(\d+)")
        rep.check("in a shuffled album too: Play Next first, then Up Next in the order added",
                  on and p and p.group(2) == "1" and ins == [("1", "0", "9"), ("1", "1", "10"), ("1", "0", "11")]
                  and order == [(1, "Hedgerow"), (2, "Barn Owl"), (3, "Skylark")] and count and count.group(2) == "11",
                  "%s / %s" % (ins, order))
        sim.key(MENU, gap=0.6)
        sim.back_home()
        sim.open("Settings")
        sim.select_row("Shuffle")
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        sim.wait(r"^shuffle on=0$", n, 3)

        # ---------------------------------------------------- playlists
        pldir = os.path.join(sim.disk, "Playlists")
        plf = lambda name: os.path.join(pldir, name)
        ptext = lambda name: (open(plf(name), "rb").read().decode("utf-8", "replace")
                              if os.path.exists(plf(name)) else None)
        smart = ["Recently Added", "Most Played", "Recently Played", "Top Rated"]
        lists = ["New Playlist…"] + smart + ["Late Night", "Mac Mix", "Road Trip"]
        sim.back_home()
        ps = sim.last(r"^playlists itunes=(\d+) own=(\d+)")
        sim.open("Playlists")
        pls = sim.labels()
        rep.check("Playlists: the smart ones, then iTunes' own (Road Trip) and the files in /Playlists, by name",
                  ps and ps.groups() == ("1", "2") and pls == lists, "%s / %s" % (ps and ps.group(0), pls))
        sim.lcd("20-playlists")
        want = dict(exp["playlists"], **{"Road Trip": exp["road_trip"]})
        how = {"Late Night": " (UTF-8 with a BOM and Windows line ends; a file that isn't there left out)",
               "Mac Mix": " (an .m3u: a Mac's /Volumes path, a relative one, a PC's, a file:// URL, "
                          "and a song found by its #EXTINF line)",
               "Road Trip": " (iTunes')"}
        for name in ("Late Night", "Mac Mix", "Road Trip"):
            n = sim.open(name)
            ld = sim.wait(r"^playlist load %s n=(\d+)" % re.escape(name), n, 5)
            got = sim.labels()
            rep.check("%s: its songs, in order%s" % (name, how[name]),
                      ld and int(ld.group(1)) == len(want[name]) and got == want[name], got)
            if name == "Road Trip":
                sim.lcd("21-playlist")
                break
            sim.key(MENU, gap=0.6)

        # play it, then Up Next: what's still to come
        sim.select_row("Mooring", up_first=True)
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        m = sim.wait(NOW, n, 10)
        rep.check("play a playlist from its first song", m and m.groups() == ("0", "5", "Mooring"), m and m.group(0))
        sim.act(PLAY, r"^toggle playing=0")
        sim.option("Up Next")                           # hold ⏯ in Now Playing
        w = sim.where()
        up = sim.labels()
        rep.check("Up Next (in Now Playing's options): the songs still to come",
                  w and w[0] == "Up Next" and up == exp["road_trip"][1:], up)
        sim.lcd("22-up-next")
        sim.select_row("Prairie", up_first=True)
        n = sim.option("Remove from Up Next")
        r = sim.wait(r"^upnext remove i=(\d+) dropped=(-?\d+)", n, 10)
        q = sim.wait(r"^queue without one n=(\d+) at=(-?\d+) playing=(\d)", n, 1)
        time.sleep(0.5)
        w = sim.where()
        up = sim.labels()
        rep.check("Remove from Up Next: just that song goes",
                  r and r.groups() == ("2", "1") and q and q.groups()[:2] == ("4", "0") and w and w[0] == "Up Next"
                  and up == ["Tide Table", "Barometer", "Blank Road"], "%s / %s / %s" % (r and r.group(0), q and q.group(0), up))
        sim.select_row("Barometer", up_first=True)
        n = sim.mark()
        sim.key(SELECT, gap=1.0)
        u = sim.wait(r"^upnext play i=(\d+)", n, 3)
        m = sim.wait(NOW, n, 10)
        time.sleep(0.5)
        w = sim.where()
        rep.check("choosing a song in Up Next plays it, in Now Playing",
                  u and u.group(1) == "1" and m and m.groups() == ("2", "4", "Barometer") and w and w[3] == 1,
                  "%s / %s" % (m and m.group(0), w))
        sim.act(PLAY, r"^toggle playing=0")
        sim.option("Up Next")
        sim.select_row("Blank Road")
        n = sim.option("Clear Up Next")
        c = sim.wait(r"^upnext clear dropped=(-?\d+)", n, 10)
        q = sim.wait(r"^queue without upnext n=(\d+) at=(-?\d+)", n, 1)
        time.sleep(0.5)
        sim.option("Up Next")
        w = sim.where()
        now = sim.last(NOW)
        rep.check("Clear Up Next: nothing more to come, and the song stays",
                  c and c.group(1) == "1" and q and q.groups() == ("3", "2") and w and w[0] == "Up Next"
                  and w[2] == "" and now and now.group(3) == "Barometer",
                  "%s / %s / %s" % (c and c.group(0), q and q.group(0), w))
        sim.key(MENU, gap=0.6)

        # a playlist of your own
        sim.back_home()
        sim.open("Playlists")
        sim.select_row("New Playlist…", up_first=True)
        sim.key(SELECT, gap=0.8)
        w0 = sim.where()
        sim.lcd("23-new-playlist")
        typed, n = sim.type_name("")
        nw = sim.wait(r"^playlist new (.*)$", n, 5)
        t = sim.wait(r"^toast (.*)$", n, 2)
        time.sleep(0.5)
        w = sim.where()
        rep.check("New Playlist…, then Done: it's Playlist 1, an empty file, opened",
                  w0 and w0[:2] == ("New Playlist", 1) and nw and nw.group(1) == "Playlist 1"
                  and ptext("Playlist 1.m3u8") == "#EXTM3U\n" and w and w[0] == "Playlist 1"
                  and t and t.group(1) == "Hold play on a song to add it", "%s / %s / %s" % (w0, nw and nw.group(0), w))
        sim.back_home()
        sim.open("Albums")
        sim.open("Night Ferry")
        sim.select_row("Harbour Lights")
        sim.option("Add to Playlist…")
        to = sim.labels()
        n = sim.open("Playlist 1")
        a1 = sim.wait(r"^playlist add Playlist 1 n=(\d+) ok=(\d)", n, 5)
        t1 = sim.wait(r"^toast (.*)$", n, 2)
        time.sleep(0.4)
        w1 = sim.where()
        sim.key(MENU, gap=0.8)                          # back to the albums
        sim.select_row("Glasshouse")
        sim.option("Add to Playlist…")
        n = sim.open("Playlist 1")
        a2 = sim.wait(r"^playlist add Playlist 1 n=(\d+) ok=(\d)", n, 5)
        t2 = sim.wait(r"^toast (.*)$", n, 2)
        rep.check("Add to Playlist… (a new one, or one made on the iPod; not iTunes'): a song, then an album",
                  to == ["New Playlist…", "Late Night", "Mac Mix", "Playlist 1"]
                  and a1 and a1.groups() == ("1", "1") and t1 and t1.group(1) == "Added to Playlist 1"
                  and w1 and w1[0] == "Night Ferry" and a2 and a2.groups() == ("3", "1")
                  and t2 and t2.group(1) == "3 songs added to Playlist 1",
                  "%s / %s / %s" % (to, t1 and t1.group(1), t2 and t2.group(1)))

        def entries(text):
            """a playlist file's songs: (#EXTINF line or None, path)"""
            out, info = [], None
            for ln in (text or "").splitlines():
                if ln.startswith("#EXTINF:"):
                    info = ln
                elif ln and not ln.startswith("#"):
                    out.append((info, ln))
                    info = None
            return out

        def as_orbit_writes(text, songs):
            """each entry is ORBIT's #EXTINF (length, artist - title) and the song's file"""
            es = entries(text)
            return len(es) == len(songs) and all(
                i and re.match(r"^#EXTINF:\d+,%s - %s$" % (re.escape(a), re.escape(t)), i)
                and os.path.exists(os.path.join(sim.disk, p.lstrip("/"))) and t in p
                for (i, p), (a, t) in zip(es, songs))

        night_artist = next(a for a in exp["albums"] if a["album"] == "Night Ferry")["artist"]
        mine = [(night_artist, "Harbour Lights"), ("Mara Vey", "Mirrors"), ("Mara Vey", "Condensation"),
                ("Mara Vey", "Pane")]
        sim.back_home()
        sim.open("Playlists")
        sim.open("Playlist 1")
        got = sim.labels()
        txt = ptext("Playlist 1.m3u8")
        rep.check("it has them, and its file lists each with its #EXTINF line",
                  got == [x[1] for x in mine] and txt.startswith("#EXTM3U\n") and as_orbit_writes(txt, mine),
                  "%s / %r" % (got, txt))
        sim.select_row("Mirrors", up_first=True)
        n = sim.option("Remove from Playlist")
        rm = sim.wait(r"^playlist remove Playlist 1 i=(\d+) size=(\d+)", n, 5)
        time.sleep(0.4)
        got = sim.labels()
        txt = ptext("Playlist 1.m3u8")
        del mine[1]
        rep.check("Remove from Playlist", rm and rm.groups() == ("1", "3") and got == [x[1] for x in mine]
                  and as_orbit_writes(txt, mine) and "Mirrors" not in txt, "%s / %r" % (got, txt))
        sim.key(MENU, gap=0.6)                          # to the playlists
        sim.select_row("Playlist 1")
        sim.option("Rename…")
        w0 = sim.where()
        typed, n = sim.type_name("Gym")
        rn = sim.wait(r"^playlist rename (.*)$", n, 5)
        time.sleep(0.5)
        w = sim.where()
        pls = sim.labels()
        rep.check("Rename…: typed on the wheel (words start with capitals), and the file follows",
                  w0 and w0[:2] == ("Rename", 1) and typed == ["G", "Gy", "Gym"] and rn and rn.group(1) == "Gym"
                  and w and w[:3] == ("Playlists", 5, "Gym") and pls == lists[:5] + ["Gym"] + lists[5:]
                  and ptext("Gym.m3u8") == txt and not os.path.exists(plf("Playlist 1.m3u8")),
                  "%s / %s / %s / %s" % (w0, typed, w, pls))

        # adding to an .m3u makes it UTF-8, .m3u8, with every line kept
        mac0 = open(os.path.join(lib, "Playlists", "Mac Mix.m3u"), encoding="latin-1").read().splitlines()
        sim.back_home()
        sim.open("Albums")
        sim.open("Glasshouse")
        sim.select_row("Pane")
        sim.option("Add to Playlist…")
        n = sim.open("Mac Mix")
        a = sim.wait(r"^playlist add Mac Mix n=(\d+) ok=(\d)", n, 5)
        mac = ptext("Mac Mix.m3u8")
        rep.check("adding to an .m3u: it becomes an .m3u8, every line kept",
                  a and a.groups() == ("1", "1") and not os.path.exists(plf("Mac Mix.m3u")) and mac
                  and mac.splitlines()[:len(mac0)] == mac0 and mac.endswith("\n")
                  and as_orbit_writes("\n".join(mac.splitlines()[len(mac0):]), [("Mara Vey", "Pane")]), repr(mac))

        sim.back_home()
        sim.open("Playlists")
        sim.select_row("Gym")
        sim.option("Delete Playlist…")
        w0 = sim.where()
        sim.key(FWD)
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        d = sim.wait(r"^playlist delete (.*)$", n, 5)
        time.sleep(0.4)
        pls = sim.labels()
        rep.check("Delete Playlist… asks first, then the file goes",
                  w0 and w0[0] == "Delete" and w0[2] == "Cancel" and d and d.group(1) == "Gym"
                  and not os.path.exists(plf("Gym.m3u8")) and pls == lists, "%s / %s" % (w0, pls))

        sim.select_row("Late Night", up_first=True)
        n = sim.option("Shuffle")
        p = sim.wait(r"^play n=(\d+) .*shuffle=1", n, 5)
        m = sim.wait(NOW, n, 10)
        rep.check("Shuffle (in a playlist's options) plays it shuffled",
                  p and p.group(1) == "3" and m and m.group(1) == "0" and m.group(2) == "3"
                  and m.group(3) in exp["playlists"]["Late Night"], m and m.group(0))
        sim.act(PLAY, r"^toggle playing=0")
        sim.key(MENU, gap=0.6)
        sim.back_home()
        sim.open("Settings")
        sim.select_row("Shuffle")
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        sim.wait(r"^shuffle on=0$", n, 3)

        # ---------------------------------------------------- plays and stars: smart playlists, and iTunes
        st = sim.last(r"^stats songs=(\d+) matched=(\d+) play_counts=(\d) entry=(\d+) made=(\d) remembered=(\d+) "
                      r"books=(\d+)$")
        rep.check("iTunes' plays and stars read, with the iPod's Play Counts",
                  st and int(st.group(1)) == len(songs0) and int(st.group(2)) > len(songs0) // 2
                  and st.group(3) == "1" and st.group(5) == "0", st and st.group(0))
        front = by_title.get("Front", "?")
        before, _ = itdb_dump(lib, sim.disk)
        sim.back_home()
        sim.open("Albums")
        sim.open("Weatherglass")
        n = sim.open("Front")
        m = sim.wait(r"^stats played track=\d+ plays=(\d+) saved=(\d) title=Front$", n, 40)
        sim.act(PLAY, r"^toggle playing=0")             # (every song heard counts)
        time.sleep(0.6)
        after, _ = itdb_dump(lib, sim.disk)
        rep.check("a song heard counts a play, kept where iTunes reads it (libgpod: one more)",
                  m and m.group(2) == "1" and before and after and after[front][1] == before[front][1] + 1,
                  "%s / %s -> %s / %s" % (m and m.group(0), before and before.get(front), after and after.get(front),
                  [l for l in sim.read()[n:] if l.startswith(("stats", "now ", "play ", "stopped", "toggle"))][:10]))
        lastp = sim.last(r"^stats played track=\d+ plays=\d+ saved=\d title=(.*)$")
        sim.back_home()
        sim.open("Playlists")
        labs = sim.labels()
        rep.check("Playlists: New Playlist…, then the smart playlists",
                  labs[:5] == ["New Playlist…", "Recently Added", "Most Played", "Recently Played", "Top Rated"], labs[:6])
        sim.open("Recently Played")
        w = sim.where()
        rep.check("Recently Played: the song heard last, first", w and w[0] == "Recently Played" and lastp
                  and w[1] == 0 and w[2] == lastp.group(1), "%s / %s" % (w, lastp and lastp.group(1)))
        sim.key(MENU, gap=0.8)
        sim.open("Most Played")
        top = max(after.values(), key=lambda v: v[1]) if after else None
        w = sim.where()
        rep.check("Most Played: the most played first", w and w[0] == "Most Played" and top and w[2] == top[0],
                  "%s / %s" % (w, top))
        sim.back_home()
        sim.open("Albums")
        sim.open("Weatherglass")
        sim.select_row("Front")
        sim.option("Rate Song…")
        w0 = sim.where()
        sim.select_row("4", up_first=True)
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        r = sim.wait(r"^stats rated track=\d+ stars=4$", n, 3)
        rt = itdb_ratings(lib, sim.disk)
        rep.check("Rate Song… (hold ⏯): 4 stars, kept where iTunes reads it (libgpod: 80)",
                  w0 and w0[0] == "Rate Song" and w0[2] == "0" and r and rt.get(front) == 80,
                  "%s / %s / %s" % (w0, r and r.group(0), rt.get(front)))
        sim.back_home()
        sim.open("Playlists")
        sim.open("Top Rated")
        labs = sim.labels()
        rep.check("Top Rated lists it", "Front" in labs, labs)
        sim.lcd("16b-top-rated")
        # ---------------------------------------------------- Sound Check, and a place remembered
        sim.back_home()
        sim.open("Settings")
        sim.select_row("Sound Check", up_first=True)
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        on = sim.wait(r"^soundcheck on=1$", n, 3)
        sim.back_home()
        sim.open("Albums")
        sim.open("Harbourmaster")
        n = sim.open("Mooring")
        d1 = sim.wait(r"^soundcheck track=\d+ db=(-?\d+)$", n, 10)
        sim.key(MENU, gap=0.6)
        n = sim.open("Pilot Boat")
        bk = sim.wait(r"^bookmark track=\d+ saved=(\d+)$", n, 10)          # 4 s from iTunes, unless played since
        want = int(bk.group(1)) if bk else -1
        d2 = sim.wait(r"^soundcheck track=\d+ db=(-?\d+)$", n, 10)
        rep.check("Sound Check: each song as loud as iTunes measured (Mooring -6 dB, then Pilot Boat as it is)",
                  on and d1 and d1.group(1) == "-6" and d2 and d2.group(1) == "0",
                  "%s / %s / %s" % (on and on.group(0), d1 and d1.group(0), d2 and d2.group(0)))
        res = sim.wait(r"^bookmark resume track=\d+ at=(\d+)$", n, 15)
        time.sleep(3)
        n2 = sim.act(PLAY, r"^toggle playing=0")
        sv = sim.wait(r"^bookmark save track=\d+ at=(\d+) saved=1$", n2, 3)
        r = subprocess.run([os.path.join(lib, "itunes-covers", "mkitdb"), "dump", sim.disk], capture_output=True, text=True)
        bmk = [int(f[5]) for f in (l.split("\t") for l in r.stdout.splitlines()) if f[0] == "T" and len(f) > 5 and f[2] == "Pilot Boat"]
        if api_no < 273:        # 3.15 can't seek in an .m4a (it stops it): played from the top, iTunes' place kept
            ok = bk and sim.wait(r"^bookmark kept track=\d+$", n, 0) and not res and not sv and bmk == [want]
        else:
            ok = (bk and ((res and int(res.group(1)) == want) if want > 3000 else not res)
                  and sv and int(sv.group(1)) >= max(want, 1) and bmk and abs(bmk[0] - int(sv.group(1))) < 100)
        rep.check("a song iTunes remembers your place in starts there (4 s), and keeps where it's paused, "
                  "where iTunes reads it (libgpod)" + (" (3.15: an .m4a it can't seek in left as iTunes has it)"
                                                       if api_no < 273 else ""),
                  st and st.group(6) == "2" and ok,
                  "%s / %s / %s / %s" % (st and st.group(6), want, [l for l in sim.read()[n:] if l.startswith("bookmark")], bmk))
        sim.key(MENU, gap=0.6)
        sim.back_home()
        sim.open("Settings")
        sim.select_row("Sound Check", up_first=True)
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        off = sim.wait(r"^soundcheck on=0$", n, 3)
        # crossfade: Rockbox's own setting; heard at once where Rockbox lets a plugin apply it
        sim.select_row("Crossfade", up_first=True)
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        cf = sim.wait(r"^crossfade on=1 live=(\d)$", n, 3)
        t = sim.wait(r"^toast (.*)$", n, 1)
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        cf0 = sim.wait(r"^crossfade on=0", n, 3)
        live = api_no >= 287
        rep.check("Crossfade: on and off" + (" (heard at once)" if live else " (heard from the next start, and says so)"),
                  off and cf and cf.group(1) == ("1" if live else "0") and cf0
                  and (t and t.group(1)) == ("Songs fade into each other" if live else "Heard from the next start"),
                  "%s / %s / %s / %s" % (off and off.group(0), cf and cf.group(0), t and t.group(0), cf0 and cf0.group(0)))
        # Appearance: light
        sim.select_row("Appearance", up_first=True)
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        pf = sim.wait(r"^prefs ([0-9a-f]+)$", n, 3)
        sim.lcd("40-light-settings")
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        pf2 = sim.wait(r"^prefs ([0-9a-f]+)$", n, 3)
        rep.check("Appearance: Light, kept, then Dark", pf and int(pf.group(1), 16) & 0x40 and pf2
                  and not int(pf2.group(1), 16) & 0x40, "%s / %s" % (pf and pf.group(0), pf2 and pf2.group(0)))

        # ---------------------------------------------------- genres and composers
        sim.back_home()
        sim.open("Genres")
        g = sim.labels()
        rep.check("Genres: from Rockbox's database, by name, the untagged last", g == exp["genres"], g)
        sim.open("Post-Rock")
        w = sim.where()
        g = sim.labels()
        rep.check("a genre's songs, by album", w and w[0] == "Post-Rock"
                  and g == ["Clay", "Glaze", "Firing", "Bone China", "Root", "Pith"], "%s %s" % (w, g))
        sim.lcd("41-genre")
        sim.back_home()
        sim.open("Composers")
        c = sim.labels()
        sim.open("Ilse Brandt")
        c2 = sim.labels()
        rep.check("Composers, and a composer's songs", c == exp["composers"] and c2 == ["Clay", "Glaze", "Firing", "Bone China", "Root", "Pith"],
                  "%s %s" % (c, c2))

        # ---------------------------------------------------- lyrics
        got = {}
        for album, song, down in (("Static Garden", "Fern", 0), ("Marrow", "Bone China", 1), ("Ember Season", "Kindling", 0),
                                  ("Thaw", "Meltwater", 0)):
            sim.back_home()
            sim.open("Albums")
            sim.open(album)
            sim.select_row(song)
            n = sim.mark()
            try:
                sim.option("Lyrics")
            except Fail as e:
                got[song] = str(e)
                continue
            src = sim.wait(r"^lyrics track=\d+ from=(\w+)", n, 3)
            for _ in range(down):
                sim.key(sim.down_key, gap=0.5)
            w = sim.where()
            got[song] = (w and w[0], w and w[2], src and src.group(1))
            if song == "Fern":
                sim.lcd("42-lyrics")
        sim.back_home()
        sim.open("Albums")
        sim.open("Marrow")
        sim.select_row("Root")
        sim.options()
        opts = sim.labels()
        sim.key(MENU, gap=0.6)
        rep.check("Lyrics: from a .lrc beside the song, ID3 (UTF-16), MP4 and FLAC tags; none offered where there are none",
                  got == {"Fern": ("Lyrics", "Fern unfurls", "lrc"), "Bone China": ("Lyrics", "caf\u00e9 at dawn", "tags"),
                          "Kindling": ("Lyrics", "Strike the match", "tags"), "Meltwater": ("Lyrics", "Meltwater running", "tags")}
                  and "Lyrics" not in opts, "%s %s" % (got, opts))

        # ---------------------------------------------------- search, and Shuffle Albums
        sim.back_home()
        sim.open("Search")
        typed, n = sim.type_name("MO")
        time.sleep(0.5)
        w = sim.where()
        found = sim.labels()
        rep.check("Search: artists, albums and songs with a word starting so",
                  w and w[0] == "Search" and {"Cassia Moor", "Moss", "Mooring"} <= set(found)
                  and all(any(x.lower().startswith("mo") for x in f.replace("&", " ").split()) for f in found),
                  "%s %s" % (w, found))
        sim.lcd("43-search")
        sim.select_row("Moss")
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        now = sim.wait(r"^now track=\d+ .*title=Moss", n, 10) or sim.wait(r"^now .*Moss", n, 1)
        rep.check("a song found plays", now, now and now.group(0))
        sim.key(MENU, gap=0.6)
        sim.back_home()
        sim.open("Audiobooks")
        bw, bl = sim.where(), sim.labels()
        sim.open("Wide Country")
        cl = sim.labels()
        sim.lcd("44-audiobook")
        rep.check("Audiobooks: the songs iTunes marks so, by book (album), each with its chapters",
                  bw and bw[0] == "Audiobooks" and bl == list(exp["books"]) and cl == exp["books"]["Wide Country"]
                  and st and st.group(7) == "1", "%s / %s / %s" % (bl, cl, st and st.group(0)))
        sim.back_home()
        n = sim.open("Shuffle Albums")
        p = sim.wait(r"^play n=(\d+) first=0 start=\d+ shuffle=0", n, 5)
        music = exp["tracks"] - sum(len(c) for c in exp["books"].values())
        rep.check("Shuffle Albums: every album, in turn, shuffle off (not audiobooks)", p and int(p.group(1)) == music,
                  p and p.group(0))
        time.sleep(1)
        sim.act(PLAY, r"^toggle playing=0")             # (no more plays counted from here)
        sim.key(MENU, gap=0.6)
        sim.back_home()
        # a film, with the music paused: its picture follows its sound, which
        # plays in the music's place
        sim.open("Movies")
        fl = sim.labels()
        n = sim.open(exp["films"][0])
        kept = sim.wait(r"^film music kept=(\d) at=(\d+)", n, 10)
        sim.wait(r"^ui Film\|", n, 10)
        time.sleep(4)
        fw = sim.where()
        sim.lcd("45-film")
        rep.check("Movies: a film plays, its picture in step with its sound, the music kept",
                  fl == exp["films"] and kept and kept.group(1) == "1" and fw and fw[0] == "Film" and 2 <= fw[1] <= 8,
                  "%s %s %s" % (fl, kept and kept.group(0), fw))
        if api_no >= 273:                   # (3.15 stops an .m4a it's asked to seek in)
            sim.key(NEXT, gap=2.5)
            fj = sim.where()
            rep.check("⏭ in a film: 30 s on, picture and sound", fj and fj[0] == "Film" and fw and fj[1] >= fw[1] + 28,
                      "%s -> %s" % (fw, fj))
        n = sim.mark()
        sim.key(MENU, gap=1.0)
        back = sim.wait(r"^film music back n=(\d+) at=(\d+)", n, 10)
        time.sleep(0.5)
        wb = sim.where()
        saved = open(os.path.join(sim.rbdir, "orbit", "films.txt")).read() if os.path.exists(os.path.join(sim.rbdir, "orbit", "films.txt")) else ""
        rep.check("MENU leaves the film, its place kept, and the music back where it was",
                  back and kept and back.group(2) == kept.group(2) and int(back.group(1)) >= 1 and wb and wb[0] == "Movies"
                  and (api_no < 273 or exp["films"][0] in saved),
                  "%s %s %r" % (back and back.group(0), wb, saved))
        sim.back_home()

        songs0, lists0 = itdb_dump(lib, sim.disk)        # as they are now: plays have been counted
        pc_now = open(os.path.join(itunes, "Play Counts"), "rb").read()

        # ---------------------------------------------------- deleting a song iTunes synced
        sim.back_home()
        sim.open("Albums")
        sim.open("Weatherglass")
        sim.select_row("Barometer")
        sim.option("Delete Song…")
        w = sim.where()
        rep.check("Delete asks first, on Cancel", w and w[0] == "Delete" and w[2] == "Cancel", w)
        sim.lcd("17-delete")
        sim.key(FWD)
        n = sim.mark()
        sim.key(SELECT, gap=1.0)
        d = sim.wait(r"^deleted n=(\d+) failed=(\d+) unreadable=(\d)", n, 30)
        it = sim.wait(r"^itdb deleted=(\d+) tracks=(\d+) files=(\w+)", n, 1)
        lb = sim.wait(r"^lib tracks=(\d+) albums=(\d+) artists=(\d+)$", n, 5)
        baro = by_title.get("Barometer", "?")
        rep.check("deleted: the file, and the song in iTunes' list along with its play counts and "
                  "On-The-Go lists", d and d.groups() == ("1", "0", "0") and it
                  and it.groups() == ("1", str(len(songs0) - 1), "f") and not os.path.exists(on_disk(baro))
                  and lb and int(lb.group(1)) == exp["tracks"] - 1,
                  "%s / %s / %s" % (d and d.group(0), it and it.group(0), lb and lb.group(0)))
        w = sim.where()
        rep.check("the album's list shows what's left", w and w[0] == "Weatherglass" and w[2] == "Front", w)
        songs1, lists1 = itdb_dump(lib, sim.disk)
        want = {p: v for p, v in songs0.items() if p != baro}
        rep.check("libgpod reads the new list: every other song, each with its play count",
                  songs1 == want and list(songs1) == list(want),
                  songs1 and "%d songs; differ: %s" % (len(songs1), [(p, want.get(p), songs1.get(p)) for p in
                  list(want) + list(songs1) if want.get(p) != songs1.get(p)][:6]))
        gone = lambda l: [p for p in l if p != baro]
        rep.check("and the playlists without it: iTunes' own, and those made on the iPod",
                  lists1 and lists1.get("Road Trip") == gone(lists0["Road Trip"])
                  and lists1.get("OTG Playlist 1") == gone(lists0["OTG Playlist 1"])
                  and lists1.get("OTG Playlist 2") == gone(lists0["OTG Playlist 2"])
                  and lists1.get("*ORBIT test") == gone(lists0["*ORBIT test"]),
                  lists1 and {k: len(v) for k, v in lists1.items()})
        orig = os.path.join(lib, "iPod_Control", "iTunes", "iTunesDB")
        mine = os.path.join(itunes, "iTunesDB")
        fresh0 = itdb_rewrite(lib, orig, os.path.join(out, "rewrite-0"))
        fresh1 = itdb_rewrite(lib, mine, os.path.join(out, "rewrite-1"))
        i0, i1 = itdb_indexes(orig), itdb_indexes(mine)
        rep.check("its sorted indexes are just what libgpod makes afresh (and the original's matched too)",
                  fresh0 and fresh1 and i0 and len(i0) == 20 and itdb_indexes(fresh0) == i0
                  and itdb_indexes(fresh1) == i1 and i1 != i0, i1 and len(i1))
        bak = lambda f: os.path.join(itunes, f + ".orbit-backup")
        lf = lambda *p: open(os.path.join(*p), "rb").read()
        rep.check("the files as they were are kept, as backups",
                  os.path.exists(bak("iTunesDB")) and lf(bak("iTunesDB")) == lf(orig)
                  and lf(bak("Play Counts")) == pc_now
                  and lf(bak("OTGPlaylistInfo_1")) == lf(lib, "iPod_Control", "iTunes", "OTGPlaylistInfo_1")
                  and not any(f.endswith(".orbit-new") for f in os.listdir(itunes)), sorted(os.listdir(itunes)))

        # ---------------------------------------------------- deleting the song that's playing
        sim.back_home()
        sim.open("Albums")
        sim.open("Field Notes")
        n = sim.open("Hedgerow")
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        time.sleep(1)
        sim.option("Delete Song…")
        sim.key(FWD)
        n = sim.mark()
        sim.key(SELECT, gap=1.0)
        q = sim.wait(r"^queue without deleted n=(\d+) at=(-?\d+) playing=(\d)", n, 30)
        m2 = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        rep.check("deleting the song that's playing: the next one plays",
                  m and m.groups() == ("0", "3", "Hedgerow") and q and q.groups() == ("2", "0", "1")
                  and m2 and m2.groups() == ("0", "2", "Barn Owl")
                  and not os.path.exists(os.path.join(sim.disk, "Music", "Hollis & Pike", "Field Notes", "01 Hedgerow.mp3")),
                  "%s / %s" % (q and q.group(0), m2 and m2.group(0)))
        late = [ln for ln in open(os.path.join(lib, "Playlists", "Late Night.m3u8"), encoding="utf-8-sig").read()
                .splitlines() if "Hedgerow" not in ln]
        txt = ptext("Late Night.m3u8")
        rep.check("and your playlists without it (the file that was never there stays listed)",
                  txt and txt.splitlines() == late and len(late) == 3, repr(txt))

        # ---------------------------------------------------- deleting an album
        sim.back_home()
        sim.open("Albums")
        sim.open("Unmarked")
        n = sim.open("Blank Road")
        m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 10)
        sim.key(MENU, gap=0.6)
        sim.key(MENU, gap=0.8)
        w = sim.where()
        n = sim.option("Delete Album…")
        sim.key(FWD)
        n = sim.mark()
        sim.key(SELECT, gap=1.0)
        d = sim.wait(r"^deleted n=(\d+) failed=(\d+) unreadable=(\d)", n, 30)
        it = sim.wait(r"^itdb deleted=(\d+) tracks=(\d+)", n, 1)
        q = sim.wait(r"^queue without deleted n=(\d+) at=(-?\d+)", n, 1)
        lb = sim.wait(r"^lib tracks=(\d+) albums=(\d+) artists=(\d+)$", n, 5)
        time.sleep(0.5)
        w2 = sim.where()
        sim.back_home()
        home = sim.labels()
        rep.check("deleting the album that's playing: both songs, the music stops, the album's gone",
                  w and w[2] == "Unmarked" and d and d.groups() == ("2", "0", "0") and it
                  and it.groups() == ("2", str(len(songs0) - 3)) and q and q.groups() == ("0", "-1")
                  and "Now Playing" not in home and lb and int(lb.group(2)) == len(exp["albums"]) - 1
                  and w2 and w2[0] == "Albums" and w2[2] != "Unmarked",
                  "%s / %s / %s / %s" % (d and d.group(0), lb and lb.group(0), w2, home))
        songs2, lists2 = itdb_dump(lib, sim.disk)
        rep.check("iTunes' list without them too",
                  songs2 and len(songs2) == len(songs0) - 3 and by_title["Blank Road"] not in songs2
                  and lists2["Road Trip"] == [p for p in lists1["Road Trip"] if p != by_title["Blank Road"]],
                  songs2 and len(songs2))

        # ---------------------------------------------------- duplicates
        sim.back_home()
        sim.open("Settings")
        n = sim.open("Remove duplicates")
        w = sim.where()
        dup = sim.labels()
        rep.check("Remove duplicates lists the extra copies", w and w[0] == "Duplicates" and dup
                  and dup[0] == "Delete" and sorted(dup[1:]) == sorted(x["title"] for x in exp["dupes"]), dup)
        sim.lcd("18-duplicates")
        sim.select_row("Delete", up_first=True)
        sim.key(SELECT, gap=0.8)
        sim.key(FWD)
        n = sim.mark()
        sim.key(SELECT, gap=1.0)
        d = sim.wait(r"^deleted n=(\d+) failed=(\d+) unreadable=(\d)", n, 30)
        it = sim.wait(r"^itdb deleted=", n, 0)
        kept = [on_disk(by_title["Tide Table"]),
                os.path.join(sim.disk, "Music", "The Quiet Engines", "Saltwater Radio", "03 Buoy (2).mp3")]
        rep.check("it keeps the copy iTunes knows, else the better one, and deletes the rest",
                  d and d.groups() == ("2", "0", "0") and not it
                  and not any(os.path.exists(on_disk(x["goes"])) for x in exp["dupes"])
                  and all(os.path.exists(k) for k in kept), d and d.group(0))
        mac1 = ptext("Mac Mix.m3u8")
        es = entries(mac1)
        buoy = [i for i, (_, p) in enumerate(es) if "Buoy" in p]
        rep.check("a playlist that had a copy that went now has the one that's kept",
                  mac1 and len(es) == 6 and buoy == [3] and es[3][1].endswith("/Saltwater Radio/03 Buoy (2).mp3")
                  and as_orbit_writes("\n".join("%s\n%s" % e for e in es[3:4]), [("The Quiet Engines", "Buoy")])
                  and [e for k, e in enumerate(es) if k != 3] == [e for k, e in enumerate(entries(mac)) if k != 3],
                  repr(mac1))
        sim.select_row("Remove duplicates")
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        w = sim.where()
        rep.check("and then finds none", w and w[0] == "Settings", w)

        # ---------------------------------------------------- they stay deleted
        n = sim.mark()
        sim.hold(MENU, 1.6)
        sim.wait(r"^exit$", n, 3)
        time.sleep(1)
        n = sim.mark()
        sim.launch()
        dk = sim.wait(r"^deleted known=(\d+) still_listed=(\d+)", n, 20)
        lb = sim.wait(r"^lib tracks=(\d+) albums=(\d+) artists=(\d+) truncated=(\d)", n, 20)
        sim.back_home()                                 # (the second key of the launch can reach ORBIT)
        rep.check("next time, before Rockbox's database catches up, the deleted songs stay out",
                  dk and dk.groups() == ("6", "6") and lb and int(lb.group(1)) == exp["tracks"] - 6
                  and int(lb.group(2)) == len(exp["albums"]) - 1,
                  "%s / %s" % (dk and dk.group(0), lb and lb.group(0)))
        sim.open("Playlists")
        after = {"Late Night": ["Harbour Lights", "Icicle"],
                 "Mac Mix": exp["playlists"]["Mac Mix"] + ["Pane"],
                 "Road Trip": [t for t in exp["road_trip"] if t not in ("Barometer", "Blank Road")]}
        got = {}
        for name in after:
            sim.open(name)
            got[name] = sim.labels()
            sim.key(MENU, gap=0.6)
        rep.check("and the playlists show what's left (Road Trip from iTunes' list, the others from their files)",
                  got == after, got)
        sim.back_home()

        # ---------------------------------------------------- Switch Off, and opening at power-on
        sim.open("Settings")
        rows = sim.labels()
        if api_no >= 273:
            sim.select_row("Open at power-on", up_first=True)
            n = sim.mark()
            sim.key(SELECT, gap=0.8)
            a = sim.wait(r"^autostart on=(\d) screen=(\d+)", n, 5)
            rep.check("Open at power-on", "Open at power-on" in rows and a and a.group(1) == "1", a and a.group(0))
        else:
            rep.check("3.15 can't open a plugin at power-on, so there's no such setting",
                      "Open at power-on" not in rows and "Remove duplicates" in rows, rows)

        # ---------------------------------------------------- the EQ
        eq_names, eq_sets = eq_presets()
        sim.select_row("EQ", up_first=True)
        sim.key(SELECT, gap=0.8)
        eqs = sim.labels()
        rep.check("EQ: Off, then ORBIT's presets", eqs == ["Off"] + eq_names, eqs)
        sim.select_row("Like Beats", up_first=True)
        sim.lcd("24-eq")
        n = sim.mark()
        sim.key(SELECT, gap=0.8)
        e = sim.wait(r"^eq preset=(\d+) enabled=(\d) precut=(\d+) band0=(\d+)/(\d+)/(-?\d+) "
                     r"band9=(\d+)/(\d+)/(-?\d+)$", n, 3)
        t = sim.wait(r"^toast (.*)$", n, 1)
        bands, precut = eq_sets[0]
        rep.check("picking one sets Rockbox's own equaliser, its bands and precut, and switches it on"
                  + (" (3.15: heard from its next start, and says so)" if api_no < 273 else " (heard at once)"),
                  e and [int(x) for x in e.groups()] == [1, 1, precut] + bands[0] + bands[9]
                  and (t and t.group(1) == "Heard from the next start" if api_no < 273 else not t),
                  "%s / %s" % (e and e.group(0), t and t.group(0)))
        sim.key(MENU, gap=0.6)
        # ---------------------------------------------------- the clicker as a speaker
        # (the simulator has no clicker, and its headphones are always in:
        # this checks the music reaches it, at its rate, and when)
        sim.back_home()
        sim.open("Albums")
        sim.open("Night Ferry")
        n = sim.open(night[0])                          # 8 songs: a minute and a half of music
        sim.wait(r"^now track=", n, 10)
        sim.key(MENU, gap=0.6)                          # Now Playing away
        sim.back_home()
        sim.open("Settings")
        sim.select_row("Gramophone mode", up_first=True)
        steps = []
        for _ in range(3):                              # Auto, On, Off
            n = sim.mark()
            sim.key(SELECT, gap=0.2)
            m = sim.wait(r"^speaker mode=(\d)", n, 3)
            t = sim.wait(r"^toast (.*)$", n, 2)
            on = sim.wait(r"^speaker on=1 rate=(\d+)", n, 1.5)
            if on:
                time.sleep(2)
                sim.key(sim.down_key, gap=0.5)          # a wheel click, mixed into the music
                sim.key(sim.up_key, gap=0.5)
                time.sleep(1)
            steps.append((m and m.group(1), t and t.group(1), on and int(on.group(1)), n))
        n = steps[2][3]
        # It says how long it was on (Rockbox's ticks are 1/100 s), and how much
        # music played meanwhile: without a sound card the simulator's audio
        # runs slower than the clock, so the samples are checked against that.
        off = sim.wait(r"^speaker on=0 fed=(\d+) ticks=(\d+) played=(\d+)", n, 3)
        fed, secs, played = (int(off.group(1)), int(off.group(2)) / 100.0, int(off.group(3)) / 1000.0) \
            if off else (0, 1, 1)
        clicked = sim.wait(r"^click speaker$", steps[1][3], 0)   # (while it was on)
        rate = steps[1][2]
        rep.check("Gramophone mode (the clicker as a speaker): Auto (not while headphones are in), On (the music, mixed down to "
                  "14.7 kHz: %.0f%% of the samples for the %.1f s of music played in %.1f s), then Off"
                  % (100.0 * fed / ((rate or 1) * played), played, secs),
                  [x[:3] for x in steps] == [("1", "Gramophone when headphones are out", None),
                                             ("2", "Gramophone mode on", 14700),
                                             ("0", "Gramophone mode off", None)]
                  and fed and played > 1.5 and 0.85 < fed / (rate * played) < 1.15 and clicked,
                  "%s / %s" % ([x[:3] for x in steps], off and off.group(0)))
        sim.key(SELECT, gap=0.8)                        # Auto
        n = sim.mark()
        sim.key(SELECT, gap=0.8)                        # On: on again
        again = sim.wait(r"^speaker on=1", n, 3)
        sim.back_home()
        sim.select_row("Now Playing", up_first=True)
        sim.key(SELECT, gap=0.8)
        n = sim.act(PLAY, r"^toggle playing=0")
        stopped = sim.wait(r"^speaker on=0", n, 3)
        rep.check("and it stops when the music's paused", again and stopped, stopped and stopped.group(0))
        sim.key(MENU, gap=0.6)

        # (afresh: the simulator's battery runs flat in 10 minutes, and 3.15's simulator, switched off
        # flat, waits for a disk it never spins down)
        sim.stop()
        n = sim.mark()
        sim.start()
        if api_no >= 273:                               # (Open at power-on is on)
            if not sim.wait(r"^ui ", n, 30):
                raise Fail("ORBIT didn't open at power-on")
            time.sleep(0.5)
        else:
            sim.launch()
        sim.back_home()
        sim.open("Albums")
        sim.open("Copper Sun")
        n = sim.open("Wire")
        sim.wait(r"^now track=", n, 10)
        time.sleep(2)
        sim.act(PLAY, r"^toggle playing=0")
        n = sim.option("Switch Off")
        off = sim.wait(r"^power off$", n, 3)
        gone = off and sim.exited(20)
        if off and not gone and sim.proc:                   # where it's stuck, for the log
            threads = ("python exec(\"n=int(gdb.parse_and_eval('sizeof(__thread_entries)/sizeof(__thread_entries[0])'))\\n"
                       "for i in range(n):\\n t=gdb.parse_and_eval('__thread_entries[%d]'%i)\\n"
                       " print(i, t['name'].string() if int(t['name']) else '-', int(t['state']), t['blocker'], t['tmo_tick'])\")")
            gdb = ["gdb", "-p", str(sim.proc.pid), "-batch", "-ex", threads]
            for v in ("'tagcache.c'::write_lock", "'tagcache.c'::read_lock", "'tagcache.c'::tc_stat.commit_step",
                      "current_tick", "global_settings.fade_on_stop", "global_settings.crossfade"):
                gdb += ["-ex", "p " + v]
            bt = subprocess.run(gdb + ["-ex", "thread apply all bt 25"], capture_output=True, text=True, timeout=60).stdout
            open(os.path.join(sim.out, "switch-off-hang.txt"), "w").write(bt)
        rep.check("Switch Off switches off (as holding ⏯ does in Rockbox)",
                  gone and not sim.wait(r"^power off refused$", n, 0), off and off.group(0))
        sim.stop()
        n = sim.mark()
        sim.start()
        lib_lines = [l for l in sim.read() if l.startswith("library ")]
        saved, ok_cache = None, None
        for l in lib_lines:
            m = re.match(r"^library (saved|cached) songs=(\d+)", l)
            if not m:
                continue
            if m.group(1) == "saved":
                saved = m.group(2)
            else:
                ok_cache = (ok_cache is not False) and m.group(2) == saved
        rep.check("opening again reads the library back from ORBIT's copy at once (read afresh after a delete, or a "
                  "change to Rockbox's database)", ok_cache, lib_lines[-8:])
        if api_no >= 273:
            st = sim.wait(r"^start api=", n, 30)
            r = sim.wait(r"^resumable index=(-?\d+) elapsed=(\d+) title=(.*)$", n, 15)
            eqn = sim.wait(r"^eq now=(-?\d+) speaker=(\d)", n, 1)
            time.sleep(0.8)
            w = sim.where()
            rep.check("switched on again, ORBIT opens by itself, ready to carry on with the song",
                      st and r and r.group(3) == "Wire" and w and w[0] == "Orbit" and w[2] == "Now Playing",
                      "%s / %s" % (r and r.group(0), w))
            rep.check("and the EQ is still Like Beats (Rockbox saved it), Gramophone mode still On",
                      eqn and eqn.groups() == ("1", "2"), eqn and eqn.group(0))
            sim.lcd("19-opened-at-power-on")
            n = sim.mark()
            sim.key("u", gap=2.5)                       # USB in ...
            sim.key("u", gap=0.5)                       # ... and out
            again = sim.wait(r"^start api=", n, 20)
            ui = sim.wait(r"^ui ", n, 20)
            rep.check("after USB (a sync), ORBIT comes back by itself", again and ui, again and again.group(0))
            time.sleep(1)
            sim.open("Settings")
            sim.select_row("Open at power-on")
            n = sim.mark()
            sim.key(SELECT, gap=0.8)
            a = sim.wait(r"^autostart on=(\d) screen=(\d+)", n, 5)
            sim.option("Switch Off")
            sim.exited(20)
            sim.stop()
            n = sim.mark()
            sim.start()
            time.sleep(4)
            rep.check("Open at power-on off: Rockbox's menu again, as it was",
                      a and a.group(1) == "0" and not sim.wait(r"^start api=", n, 0), a and a.group(0))
        else:
            n = sim.mark()
            sim.launch()
            r = sim.wait(r"^resumable index=(-?\d+) elapsed=(\d+) title=(.*)$", n, 15)
            eqn = sim.wait(r"^eq now=(-?\d+) speaker=(\d)", n, 1)
            rep.check("switched on again, ORBIT is ready to carry on with the song",
                      r and r.group(3) == "Wire", r and r.group(0))
            rep.check("and the EQ is still Like Beats (Rockbox saved it, and now plays it), Gramophone mode On",
                      eqn and eqn.groups() == ("1", "2"), eqn and eqn.group(0))
            n = sim.mark()
            sim.key("u", gap=2.5)
            sim.key("u", gap=0.5)
            rep.check("USB: ORBIT gives way, as any plugin does on 3.15", sim.wait(r"^exit$", n, 10))
        time.sleep(2)
        sim.hold(PLAY, 4.5)
        rep.check("(the control: outside ORBIT, Rockbox does switch off when ⏯ is held that long)",
                  sim.exited(15))
        sim.stop()
        sim.start_in(None)

        # ---------------------------------------------------- a database that never gets ready
        # (its header spoiled: Rockbox keeps it but never opens it, as while
        # it's still writing one)
        with open(os.path.join(sim.rbdir, "database_idx.tcd"), "r+b") as f:
            f.write(b"\0\0\0\0")
        sim.start()
        n = sim.mark()
        sim.launch(ui=False)
        time.sleep(2)
        sim.lcd("11-database-wait")
        sim.key(MENU)
        left = sim.wait(r"^exit$", n, 3)
        rep.check("while ORBIT waits for the database, MENU leaves",
                  left and sim.wait(r"^db wait left$", n, 0) and not sim.wait(r"^lib ", n, 0))
        time.sleep(1.5)
        n = sim.mark()
        sim.launch(ui=False)
        m = sim.wait(r"^db ready=(\d) waited=(\d+)", n, 30)
        time.sleep(0.5)
        sim.lcd("12-database-not-ready")
        lib_ln = sim.wait(r"^lib tracks=(\d+)", n, 10)
        ui = sim.wait(r"^ui ", n, 10)
        rep.check("if it never gets ready, ORBIT opens after 20 s, empty, and says why",
                  m and m.group(1) == "0" and 1950 <= int(m.group(2)) <= 2600 and lib_ln
                  and lib_ln.group(1) == "0" and ui, m and m.group(0))
        n = sim.mark()
        sim.hold(MENU, 1.6)
        sim.wait(r"^exit$", n, 3)
        sim.stop()

        # ---------------------------------------------------- no database yet
        for f in os.listdir(sim.rbdir):
            if (f.startswith("database_") or f.startswith(".playlist_control") or f.startswith(".resume")
                    or f == "nvram.bin"):
                os.remove(os.path.join(sim.rbdir, f))
        sim.start()
        n = sim.mark()
        sim.launch()
        m = sim.wait(r"^db ready=(\d) waited=(\d+)", n, 30)
        lib_ln = sim.wait(r"^lib tracks=(\d+)", n, 10)
        rep.check("with no database, ORBIT says so at once instead of waiting",
                  m and m.group(1) == "0" and int(m.group(2)) < 100 and lib_ln and lib_ln.group(1) == "0",
                  m and m.group(0))
        sim.lcd("13-no-database")
        n = sim.mark()
        sim.hold(MENU, 1.6)
        rep.check("and it can still be left", sim.wait(r"^exit$", n, 3))
        sim.stop()

        # ---------------------------------------------------- a library too big to hold
        if big:
            sim.prepare(big, dbtool)
            sim.start()
            sim.launch()
            m = sim.wait(r"^lib tracks=(\d+) albums=(\d+) artists=(\d+) truncated=(\d)", 0, 60)
            mx = sim.last(r"^start api=\d+ maxtrk=(\d+)")
            rep.check("a huge library loads as much as fits, and says so",
                      m and m.group(4) == "1" and int(m.group(1)) > 1000, "%s, room for %s"
                      % (m and m.group(0), mx and mx.group(1)))
            sim.calibrate()
            n = sim.open("Shuffle All")
            m = sim.wait(r"^now track=\d+ pos=(-?\d+) count=(\d+) title=(.*)$", n, 60)
            rep.check("shuffle all of it", m and m.group(1) == "0" and int(m.group(2)) > 1000, m and m.group(0))
            sim.lcd("14-big-library")
            sim.hold(MENU, 1.6)
    except Fail as e:
        rep.check("test run", False, e)
    finally:
        sim.stop()
        shutil.copy(sim.trace_path, os.path.join(out, "trace.log")) if os.path.exists(sim.trace_path) else None
    json.dump(rep.checks, open(os.path.join(out, "report.json"), "w"), indent=1)
    failed = [c for c in rep.checks if not c["ok"]]
    print("%s: %d checks, %d failed" % (rep.name, len(rep.checks), len(failed)))
    return not failed


if __name__ == "__main__":
    args = sys.argv[1:]
    big = None
    if "--big" in args:
        i = args.index("--big")
        big = args[i + 1]
        del args[i:i + 2]
    if len(args) != 4:
        sys.exit(__doc__)
    sys.exit(0 if run(*args, big=big) else 1)
