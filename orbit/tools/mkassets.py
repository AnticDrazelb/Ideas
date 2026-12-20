#!/usr/bin/env python3
"""Rasterises the fonts and icons ORBIT draws with into 4-bit coverage masks.

Everything on screen that isn't a rectangle or an album cover comes out of here:
Inter at four sizes, plus a small icon set drawn 8x oversized and box-filtered
down so every edge is anti-aliased. Output is plain C (src/assets.c) so the
device build needs no file system access to draw a single character.

    python3 tools/mkassets.py            # writes src/assets.c + src/assets.h
"""
import math, os, sys
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, '..', 'src')
INTER = '/usr/share/fonts/opentype/inter/'

ASCII = ''.join(chr(c) for c in range(32, 127))
EXTRA = '…·–—‘’“”×°éèêáàâäöóôüúñçíï'
FONTS = [
    # name,    file,                 px, glyphs,               coverage gamma
    ('f_small', 'Inter-SemiBold.otf',     10, ASCII + EXTRA, 0.80),
    ('f_body',  'Inter-Medium.otf',       13, ASCII + EXTRA, 0.85),
    ('f_title', 'InterDisplay-Bold.otf',  18, ASCII + EXTRA, 0.90),
    ('f_huge',  'InterDisplay-Bold.otf',  36, ' #0123456789:ABCDEFGHIJKLMNOPQRSTUVWXYZ', 1.0),
]

def pack4(img, gamma):
    w, h = img.size
    px = list(img.tobytes())
    nib = [min(15, int(round(((p / 255.0) ** gamma) * 15))) for p in px]
    if len(nib) & 1:
        nib.append(0)
    return bytes((nib[i] << 4) | nib[i + 1] for i in range(0, len(nib), 2))

def raster_font(name, file, px, chars, gamma):
    f = ImageFont.truetype(INTER + file, px)
    asc, desc = f.getmetrics()
    glyphs, blob = [], bytearray()
    for ch in chars:
        l, t, r, b = f.getbbox(ch, anchor='ls')
        w, h = max(0, r - l), max(0, b - t)
        adv = int(round(f.getlength(ch) * 16))
        off = len(blob)
        if w and h:
            im = Image.new('L', (w, h), 0)
            ImageDraw.Draw(im).text((-l, -t), ch, font=f, fill=255, anchor='ls')
            blob += pack4(im, gamma)
        glyphs.append((ord(ch), l, t, w, h, adv, off))
    return dict(name=name, glyphs=glyphs, blob=bytes(blob), asc=asc, desc=desc)

# ---------------------------------------------------------------- icons
SS = 8  # supersample

def icon(w, h, fn):
    im = Image.new('L', (w * SS, h * SS), 0)
    d = ImageDraw.Draw(im)
    S = lambda *v: [int(round(x * SS)) for x in v]
    fn(d, S, w, h)
    return im.resize((w, h), Image.BOX)

def i_artist(d, S, w, h):
    d.ellipse(S(3.6, 0.6, 8.4, 5.4), fill=255)
    d.pieslice(S(0.8, 6.6, 11.2, 17.0), 180, 360, fill=255)

def i_album(d, S, w, h):
    d.ellipse(S(0.5, 0.5, 11.5, 11.5), fill=255)
    d.ellipse(S(4.0, 4.0, 8.0, 8.0), fill=0)
    d.ellipse(S(5.2, 5.2, 6.8, 6.8), fill=255)

def i_song(d, S, w, h):
    d.ellipse(S(1.0, 7.6, 5.6, 11.6), fill=255)
    d.rectangle(S(4.3, 1.0, 5.6, 9.6), fill=255)
    d.polygon(S(4.3, 1.0, 10.6, 0.0, 10.6, 3.0, 5.6, 4.0), fill=255)

def i_shuffle(d, S, w, h):
    lw = int(1.5 * SS)
    d.line(S(0.5, 3, 3.5, 3, 8, 9, 9.5, 9), fill=255, width=lw, joint='curve')
    d.line(S(0.5, 9, 3.5, 9, 8, 3, 9.5, 3), fill=255, width=lw, joint='curve')
    d.polygon(S(9, 0.6, 12, 3, 9, 5.4), fill=255)
    d.polygon(S(9, 6.6, 12, 9, 9, 11.4), fill=255)

def i_settings(d, S, w, h):
    cx = cy = 6
    for k in range(8):
        a = k * math.pi / 4
        pts = []
        for da, rr in ((-0.28, 4.2), (-0.20, 5.9), (0.20, 5.9), (0.28, 4.2)):
            pts += [cx + rr * math.cos(a + da), cy + rr * math.sin(a + da)]
        d.polygon(S(*pts), fill=255)
    d.ellipse(S(1.6, 1.6, 10.4, 10.4), fill=255)
    d.ellipse(S(4.0, 4.0, 8.0, 8.0), fill=0)

def i_info(d, S, w, h):
    d.ellipse(S(0.5, 0.5, 11.5, 11.5), fill=255)
    d.ellipse(S(5.1, 2.4, 6.9, 4.2), fill=0)
    d.rounded_rectangle(S(5.2, 5.2, 6.8, 9.6), radius=int(0.6 * SS), fill=0)

def i_chevron(d, S, w, h):
    d.line(S(1.2, 0.8, 4.6, 4.5, 1.2, 8.2), fill=255, width=int(1.5 * SS), joint='curve')

def i_play(scale):
    def f(d, S, w, h):
        d.polygon(S(0.6 * scale, 0.2 * scale, w - 0.2 * scale, h / 2, 0.6 * scale, h - 0.2 * scale), fill=255)
    return f

def i_pause(d, S, w, h):
    bw = w * 0.34
    d.rounded_rectangle(S(0.3, 0.2, 0.3 + bw, h - 0.2), radius=int(w * 0.08 * SS), fill=255)
    d.rounded_rectangle(S(w - 0.3 - bw, 0.2, w - 0.3, h - 0.2), radius=int(w * 0.08 * SS), fill=255)

def i_next(d, S, w, h):
    d.polygon(S(0.5, 1, 6, 5, 0.5, 9), fill=255)
    d.polygon(S(5.5, 1, 11, 5, 5.5, 9), fill=255)

def i_prev(d, S, w, h):
    d.polygon(S(11.5, 1, 6, 5, 11.5, 9), fill=255)
    d.polygon(S(6.5, 1, 1, 5, 6.5, 9), fill=255)

def i_volume(d, S, w, h):
    d.polygon(S(0.5, 3.6, 3.2, 3.6, 6.6, 0.6, 6.6, 9.4, 3.2, 6.4, 0.5, 6.4), fill=255)
    lw = int(1.2 * SS)
    d.arc(S(4.6, 2.2, 9.2, 7.8), -55, 55, fill=255, width=lw)
    d.arc(S(4.0, -0.4, 12.4, 10.4), -55, 55, fill=255, width=lw)

def i_lock(d, S, w, h):
    d.arc(S(2.6, 0.6, 9.4, 9.0), 180, 360, fill=255, width=int(1.6 * SS))
    d.rectangle(S(2.6, 4.6, 4.2, 6.4), fill=255)
    d.rectangle(S(7.8, 4.6, 9.4, 6.4), fill=255)
    d.rounded_rectangle(S(0.6, 6.0, 11.4, 14.4), radius=int(1.6 * SS), fill=255)
    d.ellipse(S(5.0, 8.6, 7.0, 10.6), fill=0)

def i_repeat(d, S, w, h):
    lw = int(1.3 * SS)
    d.line(S(1, 5.5, 1, 3, 2.5, 1.8, 9, 1.8), fill=255, width=lw, joint='curve')
    d.polygon(S(8.4, -0.4, 11, 1.8, 8.4, 4.0), fill=255)
    d.line(S(11, 4.5, 11, 7, 9.5, 8.2, 3, 8.2), fill=255, width=lw, joint='curve')
    d.polygon(S(3.6, 6.0, 1, 8.2, 3.6, 10.4), fill=255)

def i_check(d, S, w, h):
    d.line(S(0.8, 4.6, 3.6, 7.4, 9.2, 1.4), fill=255, width=int(1.6 * SS), joint='curve')

def i_bolt(d, S, w, h):
    d.polygon(S(3.6, 0, 0.4, 4.6, 2.4, 4.6, 1.6, 8, 4.8, 3.2, 2.8, 3.2), fill=255)

def i_playlist(d, S, w, h):
    for y in (1.0, 4.4, 7.8):
        d.rounded_rectangle(S(0.4, y, 6.6, y + 1.5), radius=int(0.6 * SS), fill=255)
    d.ellipse(S(6.4, 8.0, 9.8, 11.4), fill=255)
    d.rectangle(S(8.6, 1.0, 9.8, 9.6), fill=255)
    d.polygon(S(8.6, 1.0, 11.8, 2.2, 11.8, 4.4, 9.8, 3.6), fill=255)

def i_eq(d, S, w, h):
    lw = int(1.3 * SS)
    for x, k in ((2.0, 7.4), (6.0, 3.0), (10.0, 6.0)):
        d.line(S(x, 0.6, x, 11.4), fill=255, width=lw)
        d.rounded_rectangle(S(x - 1.9, k - 1.3, x + 1.9, k + 1.3), radius=int(0.8 * SS), fill=255)

def i_plus(d, S, w, h):
    d.rounded_rectangle(S(5.2, 0.8, 6.8, 11.2), radius=int(0.7 * SS), fill=255)
    d.rounded_rectangle(S(0.8, 5.2, 11.2, 6.8), radius=int(0.7 * SS), fill=255)

def i_backspace(d, S, w, h):
    d.polygon(S(0.4, 5, 4.4, 0.6, 13.6, 0.6, 13.6, 9.4, 4.4, 9.4), fill=255)
    lw = int(1.3 * SS)
    d.line(S(6.6, 2.8, 10.8, 7.2), fill=0, width=lw)
    d.line(S(6.6, 7.2, 10.8, 2.8), fill=0, width=lw)

def i_star(d, S, w, h):
    import math
    pts = []
    for k in range(10):
        r = 5.4 if k % 2 == 0 else 2.3
        a = math.pi / 2 + k * math.pi / 5
        pts += [5.5 + r * math.cos(a), 5.6 - r * math.sin(a)]
    d.polygon(S(*pts), fill=255)

def i_search(d, S, w, h):
    lw = int(1.6 * SS)
    d.ellipse(S(0.8, 0.8, 8.2, 8.2), outline=255, width=lw)
    d.line(S(7.0, 7.0, 11.2, 11.2), fill=255, width=int(2.0 * SS))

def i_genre(d, S, w, h):            # a guitar's body and neck
    d.ellipse(S(0.6, 5.0, 7.4, 11.6), fill=255)
    d.ellipse(S(1.6, 2.8, 6.0, 7.4), fill=255)
    d.ellipse(S(3.0, 6.6, 5.4, 9.0), fill=0)
    d.line(S(4.2, 7.8, 10.8, 1.2), fill=255, width=int(1.4 * SS))

def i_composer(d, S, w, h):         # a quill
    d.polygon(S(11.4, 0.6, 6.0, 3.0, 2.2, 8.4, 3.6, 9.8, 9.0, 6.0), fill=255)
    d.line(S(3.0, 9.0, 0.8, 11.4), fill=255, width=int(1.3 * SS))

def i_book(d, S, w, h):             # a book, its ribbon marking the place
    d.rounded_rectangle(S(1.4, 0.6, 10.6, 11.4), radius=int(1.4 * SS), fill=255)
    d.rectangle(S(3.0, 0.6, 3.9, 11.4), fill=0)
    d.polygon(S(6.6, 0.6, 9.0, 0.6, 9.0, 5.6, 7.8, 4.4, 6.6, 5.6), fill=0)

def i_film(d, S, w, h):             # a strip of film: its frame, holes down both sides
    d.rounded_rectangle(S(0.6, 1.4, 11.4, 10.6), radius=int(1.2 * SS), fill=255)
    for y in (2.6, 5.4, 8.2):
        d.rectangle(S(1.6, y, 2.8, y + 1.2), fill=0)
        d.rectangle(S(9.2, y, 10.4, y + 1.2), fill=0)
    d.rectangle(S(3.8, 2.6, 8.2, 9.4), fill=0)

ICONS = [  # name, w, h, painter   (codepoint = index + 1)
    ('I_ARTIST', 12, 12, i_artist), ('I_ALBUM', 12, 12, i_album),
    ('I_SONG', 12, 12, i_song), ('I_SHUFFLE', 12, 12, i_shuffle),
    ('I_SETTINGS', 12, 12, i_settings), ('I_INFO', 12, 12, i_info),
    ('I_CHEVRON', 6, 9, i_chevron), ('I_PLAY_S', 7, 8, i_play(0.6)),
    ('I_PAUSE_S', 7, 8, i_pause), ('I_PLAY_L', 13, 14, i_play(1.0)),
    ('I_PAUSE_L', 12, 14, i_pause), ('I_NEXT', 12, 10, i_next),
    ('I_PREV', 12, 10, i_prev), ('I_VOLUME', 12, 10, i_volume),
    ('I_LOCK', 12, 15, i_lock), ('I_REPEAT', 12, 10, i_repeat),
    ('I_CHECK', 10, 9, i_check), ('I_BOLT', 5, 8, i_bolt),
    ('I_PLAYLIST', 12, 12, i_playlist), ('I_EQ', 12, 12, i_eq),
    ('I_PLUS', 12, 12, i_plus), ('I_BACKSPACE', 14, 10, i_backspace),
    ('I_STAR', 11, 11, i_star), ('I_SEARCH', 12, 12, i_search),
    ('I_GENRE', 12, 12, i_genre), ('I_COMPOSER', 12, 12, i_composer),
    ('I_BOOK', 12, 12, i_book), ('I_FILM', 12, 12, i_film),
]

def raster_icons():
    glyphs, blob = [], bytearray()
    for k, (name, w, h, fn) in enumerate(ICONS):
        im = icon(w, h, fn)
        off = len(blob)
        blob += pack4(im, 1.0)
        glyphs.append((k + 1, 0, 0, w, h, w * 16, off))
    return dict(name='f_icons', glyphs=glyphs, blob=bytes(blob), asc=0, desc=0)

# ---------------------------------------------------------------- emit
def emit(fonts):
    c = ['/* Generated by tools/mkassets.py from Inter (SIL OFL 1.1). Do not edit. */',
         '#include "assets.h"', '']
    h = ['/* Generated by tools/mkassets.py. Do not edit. */', '#ifndef ORBIT_ASSETS_H',
         '#define ORBIT_ASSETS_H', '#include "font.h"', '']
    total = 0
    for f in fonts:
        n = f['name']
        g = f['glyphs']
        c.append('static const glyph_t %s_g[%d] = {' % (n, len(g)))
        for (cp, x, y, w, hh, adv, off) in g:
            c.append('  {%d,%d,%d,%d,%d,%d,%d},' % (cp, x, y, w, hh, adv, off))
        c.append('};')
        b = f['blob']
        c.append('static const unsigned char %s_b[%d] = {' % (n, max(1, len(b))))
        for i in range(0, len(b), 24):
            c.append('  ' + ','.join(str(v) for v in b[i:i + 24]) + ',')
        if not b:
            c.append('  0')
        c.append('};')
        c.append('const font_t %s = { %s_g, %s_b, %d, %d, %d };' % (
            n, n, n, len(g), f['asc'], f['desc']))
        c.append('')
        h.append('extern const font_t %s;' % n)
        total += len(b) + len(g) * 12
    h.append('')
    for k, (name, w, hh, fn) in enumerate(ICONS):
        h.append('#define %-12s %d' % (name, k + 1))
    h += ['', '#endif', '']
    open(os.path.join(SRC, 'assets.c'), 'w').write('\n'.join(c))
    open(os.path.join(SRC, 'assets.h'), 'w').write('\n'.join(h))
    print('assets: %d fonts + %d icons, %.1f KB of glyph data' % (
        len(fonts) - 1, len(ICONS), total / 1024))

if __name__ == '__main__':
    fonts = [raster_font(*spec) for spec in FONTS] + [raster_icons()]
    emit(fonts)
    if '--preview' in sys.argv:
        out = sys.argv[sys.argv.index('--preview') + 1]
        im = Image.new('L', (420, 200), 0)
        d = ImageDraw.Draw(im)
        y = 4
        for (n, file, px, chars, g) in FONTS[:3]:
            d.text((4, y), 'Afterglow Avenue — Night Driver 3:42', font=ImageFont.truetype(INTER + file, px), fill=230)
            y += px + 8
        x = 4
        for (name, w, hh, fn) in ICONS:
            im.paste(icon(w, hh, fn), (x, 120)); x += w + 6
        im.resize((im.width * 3, im.height * 3), Image.NEAREST).save(out)
