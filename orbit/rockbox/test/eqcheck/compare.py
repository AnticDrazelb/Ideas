"""Compare what Rockbox's fixed-point EQ filters do with each preset (the
output of eqcheck, given as the argument) with the curves tools/eqfit.py
designed, at 44.1 and 48 kHz. Fails if any differs by more than 0.25 dB, or
if any preset can clip (its response above 0 dB, after the precut)."""
import os, re, sys, subprocess
import numpy as np
top = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..")
sys.path.insert(0, os.path.join(top, "tools"))
import eqfit
exe = sys.argv[1]
src = open(os.path.join(top, "src", "eqpresets.h")).read()
rows = re.findall(r"\{ \{(.*?)\}, (\d+) \},\s+/\* (.*?) \*/", src)
f = []
x = 20.0
while x <= 20000 and len(f) < 64:
    f.append(x); x *= 2 ** (1 / 3)
f = np.array(f)
bad = False
for fs in (44100, 48000):
    out = subprocess.run([exe, str(fs)], capture_output=True, text=True).stdout.splitlines()
    eqfit.FS = float(fs)
    worst = 0
    for line, (bands, precut, name) in zip(out, rows):
        b = [tuple(int(v) for v in t) for t in re.findall(r"\{(-?\d+), (-?\d+), (-?\d+)\}", bands)]
        model = eqfit.response([(c, q / 10, g / 10) for c, q, g in b], f) - int(precut) / 10
        rb = np.array([float(v) for v in line[len(name):].split()])
        d = np.max(np.abs(rb - model))
        worst = max(worst, d)
        print(f"{fs} {name:18s} max diff {d:.3f} dB   peak {rb.max():+.2f} dB")
        bad |= d > 0.25 or rb.max() > 0.05
    print(fs, "worst", round(worst, 3))
print("FAIL" if bad else "OK: Rockbox's filters do what the presets were designed to")
sys.exit(1 if bad else 0)
