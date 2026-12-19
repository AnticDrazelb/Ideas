#!/usr/bin/env python3
"""ORBIT's EQ presets, made for Rockbox's own equaliser.

Rockbox's EQ is ten filters: a low shelf, eight peaks and a high shelf, each
with a frequency, a Q and a gain, computed with the usual "Audio EQ Cookbook"
(RBJ) formulas (lib/rbcodec/dsp/dsp_filter.c). This works out the settings
for each preset and checks what the ten filters really do, with the same
formulas, before writing them out as C:

    python3 tools/eqfit.py CACHE_DIR > src/eqpresets.h

* The tone and genre presets are written here directly as shelves and peaks.
* "Loudness" puts back what the ear loses when music is played quieter than
  it was mixed: the difference between the ISO 226:2003 equal-loudness
  contours at 65 and 80 phon.
* "Like Beats", "Like AirPods"... carry those headphones' sound over to yours.
  Each is the average of published measurements of the real thing, as
  deviations from the Harman research target, from AutoEq
  (github.com/jaakkopasanen/AutoEq, measurements by Rtings, oratory1990,
  Innerfidelity and HypetheSonics). On headphones that are themselves close
  to that target, the deviation is the sound. The measurements are fetched
  into CACHE_DIR; only the settings worked out from them end up in ORBIT.

Needs numpy and scipy.
"""
import csv, math, os, sys, urllib.parse, urllib.request
import numpy as np
from scipy.optimize import least_squares

FS = 44100.0
GRID = np.geomspace(20, 20000, 240)          # where curves are compared
CURVE_F = np.geomspace(20, 20000, 40)        # where ORBIT draws them

# ------------------------------------------------------------------ Rockbox's filters

def rbj(kind, fc, q, g, f=GRID):
    """magnitude response in dB of one Rockbox EQ band (gain g in dB)"""
    w0 = 2 * math.pi * fc / FS
    cs, sn = math.cos(w0), math.sin(w0)
    alpha = sn / (2 * q)
    if kind == "PK":
        A = 10 ** (g / 40)
        b = [1 + alpha * A, -2 * cs, 1 - alpha * A]
        a = [1 + alpha / A, -2 * cs, 1 - alpha / A]
    else:
        A = 10 ** (g / 40); sA = math.sqrt(A)
        if kind == "LS":
            b = [A * ((A + 1) - (A - 1) * cs + 2 * sA * alpha), 2 * A * ((A - 1) - (A + 1) * cs),
                 A * ((A + 1) - (A - 1) * cs - 2 * sA * alpha)]
            a = [(A + 1) + (A - 1) * cs + 2 * sA * alpha, -2 * ((A - 1) + (A + 1) * cs),
                 (A + 1) + (A - 1) * cs - 2 * sA * alpha]
        else:
            b = [A * ((A + 1) + (A - 1) * cs + 2 * sA * alpha), -2 * A * ((A - 1) + (A + 1) * cs),
                 A * ((A + 1) + (A - 1) * cs - 2 * sA * alpha)]
            a = [(A + 1) - (A - 1) * cs + 2 * sA * alpha, 2 * ((A - 1) - (A + 1) * cs),
                 (A + 1) - (A - 1) * cs - 2 * sA * alpha]
    z = np.exp(-1j * 2 * np.pi * np.asarray(f) / FS)
    h = (b[0] + b[1] * z + b[2] * z * z) / (a[0] + a[1] * z + a[2] * z * z)
    return 20 * np.log10(np.abs(h))

KINDS = ["LS"] + ["PK"] * 8 + ["HS"]

def response(bands, f=GRID):
    """bands: ten (cutoff Hz, Q, gain dB); a band with no gain is off"""
    out = np.zeros(len(f))
    for kind, (fc, q, g) in zip(KINDS, bands):
        if g:
            out += rbj(kind, fc, q, g, f)
    return out

def place(filters):
    """shelves and peaks written by hand, onto Rockbox's ten bands"""
    bands = [(32, 0.7, 0.0)] + [(f, 1.0, 0.0) for f in (64, 125, 250, 500, 1000, 2000, 4000, 8000)] + [(16000, 0.7, 0.0)]
    peaks = sorted((f for f in filters if f[0] == "PK"), key=lambda f: f[1])
    assert len(peaks) <= 8
    for f in filters:
        if f[0] == "LS": bands[0] = f[1:]
        if f[0] == "HS": bands[9] = f[1:]
    for i, f in enumerate(peaks):
        bands[1 + i] = f[1:]
    return bands

# ------------------------------------------------------------------ the presets written directly
# (kind, Hz, Q, dB). Kept gentle: big boosts mostly sound like distortion.
DESIGNED = {
    "Bass Boost":     [("LS", 110, 0.7, 6.0)],
    "Bass Reducer":   [("LS", 160, 0.7, -6.0)],
    "Treble Boost":   [("HS", 4000, 0.7, 5.0)],
    "Treble Reducer": [("HS", 4000, 0.7, -5.0)],
    "Vocal Boost":    [("LS", 150, 0.7, -2.0), ("PK", 1000, 1.2, 1.5), ("PK", 2800, 0.9, 4.0), ("HS", 9000, 0.7, -1.0)],
    "Acoustic":       [("LS", 150, 0.7, 2.5), ("PK", 400, 1.4, -1.0), ("PK", 3000, 1.0, 2.0), ("HS", 8000, 0.7, 1.5)],
    "Classical":      [("LS", 80, 0.7, 2.5), ("PK", 1000, 0.8, -1.0), ("HS", 8000, 0.7, 2.5)],
    "Electronic":     [("LS", 70, 0.7, 5.0), ("PK", 500, 1.0, -2.0), ("PK", 3000, 1.2, 1.0), ("HS", 8000, 0.7, 4.0)],
    "Hip-Hop":        [("LS", 80, 0.7, 6.0), ("PK", 400, 1.0, -2.0), ("PK", 3000, 1.2, 2.0), ("HS", 10000, 0.7, 1.0)],
    "Jazz":           [("LS", 100, 0.7, 2.0), ("PK", 700, 1.0, 1.0), ("PK", 3500, 1.4, -1.0), ("HS", 9000, 0.7, 2.0)],
    "Pop":            [("LS", 100, 0.7, 2.0), ("PK", 300, 1.2, -1.5), ("PK", 2500, 1.0, 2.5), ("HS", 10000, 0.7, 2.0)],
    "R&B":            [("LS", 90, 0.7, 5.0), ("PK", 400, 1.2, -1.5), ("PK", 2500, 1.0, 2.0), ("HS", 9000, 0.7, 2.0)],
    "Rock":           [("LS", 100, 0.7, 4.0), ("PK", 700, 0.9, -2.0), ("PK", 3000, 1.2, 1.0), ("HS", 5000, 0.7, 3.0)],
    "Spoken Word":    [("LS", 120, 0.7, -8.0), ("PK", 2500, 0.9, 4.0), ("HS", 9000, 0.7, -2.0)],
}

# ------------------------------------------------------------------ the presets worked out from data

ISO226 = dict(
    f=[20, 25, 31.5, 40, 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500, 630, 800, 1000, 1250,
       1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000, 12500],
    af=[0.532, 0.506, 0.480, 0.455, 0.432, 0.409, 0.387, 0.367, 0.349, 0.330, 0.315, 0.301, 0.288, 0.276,
        0.267, 0.259, 0.253, 0.250, 0.246, 0.244, 0.243, 0.243, 0.243, 0.242, 0.242, 0.245, 0.254, 0.271, 0.301],
    Lu=[-31.6, -27.2, -23.0, -19.1, -15.9, -13.0, -10.3, -8.1, -6.2, -4.5, -3.1, -2.0, -1.1, -0.4, 0.0,
        0.3, 0.5, 0.0, -2.7, -4.1, -1.0, 1.7, 2.5, 1.2, -2.1, -7.1, -11.2, -10.7, -3.1],
    Tf=[78.5, 68.7, 59.5, 51.1, 44.0, 37.5, 31.5, 26.5, 22.1, 17.9, 14.4, 11.4, 8.6, 6.2, 4.4, 3.0, 2.2,
        2.4, 3.5, 1.7, -1.3, -4.2, -6.0, -5.4, -1.5, 6.0, 12.6, 13.9, 12.3])

def iso226(phon):
    """sound pressure levels of the ISO 226:2003 equal-loudness contour"""
    out = []
    for af, Lu, Tf in zip(ISO226["af"], ISO226["Lu"], ISO226["Tf"]):
        Af = 4.47e-3 * (10 ** (0.025 * phon) - 1.15) + (0.4 * 10 ** ((Tf + Lu) / 10 - 9)) ** af
        out.append(10 / af * math.log10(Af) - Lu + 94)
    return np.array(out)

def loudness_target():
    """how much more the ear needs at 65 phon (quiet) than at 80 (about the
    level music is mixed at), relative to 1 kHz"""
    d = (iso226(65) - 65) - (iso226(80) - 80)
    lf = np.log10(ISO226["f"])
    t = np.interp(np.log10(np.minimum(GRID, 12500)), lf, d)
    return t - np.interp(3.0, lf, d)

AUTOEQ = "https://raw.githubusercontent.com/jaakkopasanen/AutoEq/master/results/"
LIKE = {
    # the classic Beats over-ears, five measurements on two rigs
    "Like Beats": [("Innerfidelity", "over-ear", "Beats Studio"),
                   ("Innerfidelity", "over-ear", "Beats Solo2 (2014)"),
                   ("Innerfidelity", "over-ear", "Beats Solo3 (2016, wired)"),
                   ("Rtings", "HMS II.3 over-ear", "Beats Solo3 (wireless, 2019)"),
                   ("Rtings", "HMS II.3 over-ear", "Beats Studio Wireless")],
    # the original AirPods shape (1st and 2nd generation)
    "Like AirPods": [("oratory1990", "earbud", "Apple AirPods (1st generation)"),
                     ("Rtings", "HMS II.3 earbud", "Apple AirPods (2nd generation)")],
    "Like AirPods Pro": [("Rtings", "HMS II.3 in-ear", "Apple AirPods Pro"),
                         ("HypetheSonics", "Bruel & Kjaer 5128 in-ear", "Apple AirPods Pro")],
    "Like AirPods Max": [("oratory1990", "over-ear", "Apple AirPods Max"),
                         ("Rtings", "Bruel & Kjaer 5128 over-ear", "Apple AirPods Max")],
}

def fetch(cache, src, rig, name):
    path = os.path.join(cache, src, rig, name + ".csv")
    if not os.path.exists(path):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        url = AUTOEQ + "/".join(urllib.parse.quote(p) for p in (src, rig, name, name + ".csv"))
        with urllib.request.urlopen(url, timeout=60) as r, open(path + ".part", "wb") as o:
            o.write(r.read())
        os.replace(path + ".part", path)
    f, e = [], []
    for row in csv.DictReader(open(path, newline="")):
        f.append(float(row["frequency"])); e.append(float(row["error_smoothed"]))
    return np.interp(np.log(GRID), np.log(f), e)

def smooth(curve, octaves):
    """average over a band `octaves` wide around each point"""
    lg = np.log2(GRID)
    return np.array([curve[np.abs(lg - x) <= octaves / 2].mean() for x in lg])

def like_target(cache, models):
    """the headphones' average deviation from the target, as broad strokes:
    half-octave smoothing, level-matched over the midrange, and limited to
    what's sensible to ask of an EQ. Past 10 kHz the measurements of the
    same headphones on different rigs disagree by up to 30 dB (it's more
    the rig and the fit than the headphones), so from 9 to 12 kHz the curve
    hands over to its 8-10 kHz level and stays there."""
    t = np.mean([smooth(fetch(cache, *m), 0.5) for m in models], axis=0)
    mid = (GRID >= 300) & (GRID <= 3000)
    t -= t[mid].mean()
    top = t[(GRID >= 8000) & (GRID <= 10000)].mean()
    k = np.clip((np.log2(GRID) - np.log2(9000)) / (np.log2(12000) - np.log2(9000)), 0, 1)
    t = t * (1 - k) + top * k
    return np.clip(t, -10.0, 8.0)

def weights():
    w = np.ones(len(GRID))
    w[GRID < 30] = 0.4
    w[GRID > 10000] = 0.3
    return w

def fit(target):
    """ten bands whose response follows target, then rounded to Rockbox's
    steps (whole Hz, Q in tenths, gain in tenths of a dB)"""
    W = weights()
    # (no narrow peaks down where Rockbox's fixed-point filters get touchy)
    lo = [math.log(25), math.log(0.4), -12] + [math.log(35), math.log(0.4), -12] * 8 + [math.log(1500), math.log(0.4), -12]
    hi = [math.log(400), math.log(1.5), 12] + [math.log(16000), math.log(3.0), 12] * 8 + [math.log(16000), math.log(1.5), 12]

    def bands_of(x):
        return [(math.exp(x[3 * i]), math.exp(x[3 * i + 1]), x[3 * i + 2]) for i in range(10)]

    def resid(x, fixed=None):
        b = bands_of(x) if fixed is None else [(fc, q, g) for (fc, q, _), g in zip(fixed, x)]
        r = (response(b) - target) * W
        return np.concatenate([r, 0.1 * np.array([g for _, _, g in b])])

    best = None
    for spread in ((60, 8000), (45, 6000), (80, 10000)):
        cs = np.geomspace(*spread, 8)
        x0 = [math.log(50), math.log(0.7), float(np.interp(40, GRID, target))]
        for c in cs:
            x0 += [math.log(c), math.log(1.0), float(np.interp(c, GRID, target)) * 0.6]
        x0 += [math.log(9000), math.log(0.7), float(np.interp(12000, GRID, target))]
        x0 = np.clip(x0, np.array(lo) + 1e-6, np.array(hi) - 1e-6)
        r = least_squares(resid, x0, bounds=(lo, hi), max_nfev=4000)
        if best is None or r.cost < best.cost:
            best = r
    b = [(round(fc), round(q * 10) / 10, g) for fc, q, g in bands_of(best.x)]
    # the gains again with the frequencies and Qs as rounded, then rounded
    r = least_squares(lambda g: resid(g, b), [g for _, _, g in b], bounds=([-12] * 10, [12] * 10))
    return [(fc, q, round(g * 10) / 10) for (fc, q, _), g in zip(b, r.x)]

# ------------------------------------------------------------------ out

ORDER = ["Like Beats", "Like AirPods", "Like AirPods Pro", "Like AirPods Max",
         "Bass Boost", "Bass Reducer", "Treble Boost", "Treble Reducer", "Vocal Boost", "Loudness",
         "Acoustic", "Classical", "Electronic", "Hip-Hop", "Jazz", "Pop", "R&B", "Rock", "Spoken Word"]

def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    cache = sys.argv[1]
    presets, report = {}, []
    band = (GRID >= 30) & (GRID <= 10000)
    for name in ORDER:
        if name in DESIGNED:
            bands = place(DESIGNED[name]); target = None
        else:
            target = loudness_target() if name == "Loudness" else like_target(cache, LIKE[name])
            bands = fit(target)
        resp = response(bands)
        peak = max(0.0, float(resp.max()))
        precut = math.ceil(peak * 10 - 1e-9)              # tenths of a dB, so nothing clips
        presets[name] = (bands, precut)
        if target is not None:
            err = np.abs(resp - target)[band]
            report.append("%-17s fit within %.1f dB (rms %.2f) from 30 Hz to 10 kHz" %
                          (name, err.max(), math.sqrt((err ** 2).mean())))
        marks = [32, 64, 125, 250, 500, 1000, 2000, 4000, 8000, 16000]
        report.append("%-17s " % name + " ".join("%+5.1f" % np.interp(m, GRID, resp) for m in marks)
                      + "   precut %.1f" % (precut / 10))
    w = sys.stdout.write
    w("/* ORBIT's EQ presets, as settings for Rockbox's ten-band equaliser:\n"
      " * a low shelf, eight peaks and a high shelf, each { Hz, Q x10, dB x10 },\n"
      " * and how far to turn everything down first so nothing clips (dB x10).\n"
      " * Made by tools/eqfit.py, which explains where each comes from; its\n"
      " * check of what the filters really do, at 32 Hz ... 16 kHz:\n *\n")
    for ln in report:
        w(" *   " + ln + "\n")
    w(" */\n#ifndef ORBIT_EQPRESETS_H\n#define ORBIT_EQPRESETS_H\n#include <stdint.h>\n\n")
    w("#define EQ_PRESETS %d\n" % len(ORDER))
    w("#define EQ_CURVE_N %d             /* points of each curve, 20 Hz ... 20 kHz */\n\n" % len(CURVE_F))
    w("#ifdef ORBIT_EQ_UI\n")
    w("static const char *const eq_names[EQ_PRESETS] = {\n")
    for name in ORDER:
        w('    "%s",\n' % name)
    w("};\n\n/* what each does, in half dB (before the precut), for drawing */\n")
    w("static const int8_t eq_curve[EQ_PRESETS][EQ_CURVE_N] = {\n")
    for name in ORDER:
        c = response(presets[name][0], CURVE_F)
        w("    {" + ", ".join("%d" % max(-127, min(127, round(v * 2))) for v in c) + "},\n")
    w("};\n#endif\n\n#ifdef ORBIT_EQ_SETTINGS\n")
    w("static const struct { int16_t band[10][3]; int16_t precut; } eq_settings[EQ_PRESETS] = {\n")
    for name in ORDER:
        bands, precut = presets[name]
        w("    { {" + ", ".join("{%d, %d, %d}" % (fc, round(q * 10), round(g * 10)) for fc, q, g in bands)
          + "}, %d },   /* %s */\n" % (precut, name))
    w("};\n#endif\n#endif\n")

if __name__ == "__main__":
    main()
