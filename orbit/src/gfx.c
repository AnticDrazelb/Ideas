#include "gfx.h"
#include "fx.h"
#include "assets.h"

#ifdef ORBIT_FB_POINTER
uint16_t *fb;
#else
uint16_t fb[LCD_W * LCD_H];
#endif

typedef struct { int ox, oy, x0, y0, x1, y1, fx0, fx1, fw, fmul; } gstate_t;
static gstate_t G, stack[8];
static int sp;

void gfx_reset(void) { G = (gstate_t){ 0, 0, 0, 0, LCD_W, LCD_H, 0, 0, 0, 0 }; sp = 0; }
void gfx_push(void)  { if (sp < 8) stack[sp++] = G; }
void gfx_pop(void)   { if (sp > 0) G = stack[--sp]; }
void gfx_translate(int dx, int dy) { G.ox += dx; G.oy += dy; }
/* one divide here instead of two per text pixel: the CPU has no divider */
void gfx_fade_x(int x0, int x1, int w) { G.fx0 = x0 + G.ox; G.fx1 = x1 + G.ox; G.fw = w; G.fmul = w ? (32 << 8) / w : 0; }

uint16_t *gfx_row(int y, int *x0, int *x1)
{
    int yy = y + G.oy;
    if (yy < G.y0 || yy >= G.y1) return 0;
    *x0 = MAX(0, G.x0 - G.ox); *x1 = MIN(LCD_W, G.x1 - G.ox);
    return *x1 > *x0 ? fb + yy * LCD_W + G.ox : 0;
}

void gfx_clip(int x, int y, int w, int h)
{
    x += G.ox; y += G.oy;
    G.x0 = MAX(G.x0, x);     G.y0 = MAX(G.y0, y);
    G.x1 = MIN(G.x1, x + w); G.y1 = MIN(G.y1, y + h);
}

uint32_t mix(uint32_t a, uint32_t b, int t)
{
    return RGB(lerp(CR(a), CR(b), t), lerp(CG(a), CG(b), t), lerp(CB(a), CB(b), t));
}

static const uint8_t bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };

uint16_t dither565(int r, int g, int b, int x, int y)
{
    int t = bayer[((y & 3) << 2) | (x & 3)];
    r = MIN(255, r + (t >> 1)); g = MIN(255, g + (t >> 2)); b = MIN(255, b + (t >> 1));
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

/* Blend one RGB565 pixel toward `s` by a/32, all three channels in one
 * multiply: spread the fields apart so they can't carry into each other. */
static inline uint16_t bl(uint16_t d, uint32_t sx, unsigned a)
{
    uint32_t dx = (d | ((uint32_t)d << 16)) & 0x07E0F81F;
    dx = (dx + (((sx - dx) * a) >> 5)) & 0x07E0F81F;
    return (uint16_t)(dx | (dx >> 16));
}
static inline uint32_t spread(uint16_t s) { return (s | ((uint32_t)s << 16)) & 0x07E0F81F; }

/* clip a rect (in local coords) to screen coords; returns 0 if empty */
static int cliprect(int *x, int *y, int *w, int *h)
{
    int x0 = MAX(*x + G.ox, G.x0), y0 = MAX(*y + G.oy, G.y0);
    int x1 = MIN(*x + G.ox + *w, G.x1), y1 = MIN(*y + G.oy + *h, G.y1);
    if (x1 <= x0 || y1 <= y0) return 0;
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
    return 1;
}

void fill(int x, int y, int w, int h, uint32_t c)
{
    if (!cliprect(&x, &y, &w, &h)) return;
    uint16_t p = to565(c);
    for (int j = 0; j < h; j++) {
        uint16_t *d = fb + (y + j) * LCD_W + x;
        for (int i = 0; i < w; i++) d[i] = p;
    }
}

void blend(int x, int y, int w, int h, uint32_t c, int a)
{
    if (a <= 0) return;
    if (a >= 256) { fill(x, y, w, h, c); return; }
    if (!cliprect(&x, &y, &w, &h)) return;
    uint32_t s = spread(to565(c));
    unsigned a5 = (unsigned)(a + 4) >> 3;
    for (int j = 0; j < h; j++) {
        uint16_t *d = fb + (y + j) * LCD_W + x;
        for (int i = 0; i < w; i++) d[i] = bl(d[i], s, a5);
    }
}

void vgrad(int x, int y, int w, int h, uint32_t top, uint32_t bot, int a)
{
    int y_local = y, hh = h;
    if (h <= 0 || !cliprect(&x, &y, &w, &h)) return;
    int y_start = y - (y_local + G.oy);
    for (int j = 0; j < h; j++) {
        int t = ((y_start + j) << 8) / (hh > 1 ? hh - 1 : 1);
        uint32_t c = mix(top, bot, t);
        int r = CR(c), g = CG(c), b = CB(c);
        uint16_t *d = fb + (y + j) * LCD_W + x;
        if (a >= 256) {
            uint16_t pat[4];
            for (int k = 0; k < 4; k++) pat[k] = dither565(r, g, b, x + k, y + j);
            for (int i = 0; i < w; i++) d[i] = pat[i & 3];
        } else {
            unsigned a5 = (unsigned)(a + 4) >> 3;
            for (int i = 0; i < w; i++)
                d[i] = bl(d[i], spread(dither565(r, g, b, x + i, y + j)), a5);
        }
    }
}

/* ---- rounded corners: per-radius coverage masks, built on first use ---- */
#define MAXR 16
static uint8_t corner[MAXR + 1][MAXR * MAXR];
static uint8_t corner_ok[MAXR + 1];

static const uint8_t *corner_mask(int r)
{
    if (!corner_ok[r]) {
        /* 4x4 supersampled coverage of the quarter circle centred at (r, r) */
        for (int j = 0; j < r; j++)
            for (int i = 0; i < r; i++) {
                int n = 0;
                for (int sy = 0; sy < 4; sy++)
                    for (int sx = 0; sx < 4; sx++) {
                        int px = i * 8 + sx * 2 + 1 - r * 8, py = j * 8 + sy * 2 + 1 - r * 8;
                        n += px * px + py * py <= r * r * 64;
                    }
                corner[r][j * r + i] = (uint8_t)n;      /* 0..16 */
            }
        corner_ok[r] = 1;
    }
    return corner[r];
}

/* coverage 0..16 of pixel (i, j) inside a w x h box with corner radius r */
static inline int rcov(const uint8_t *m, int i, int j, int w, int h, int r)
{
    int cx = i < r ? i : i >= w - r ? w - 1 - i : -1;
    int cy = j < r ? j : j >= h - r ? h - 1 - j : -1;
    if (cx < 0 || cy < 0) return 16;
    return m[cy * r + cx];
}

/* Rounded rect. Per-pixel coverage only in the corner squares; every other
 * pixel of a row goes through a tight span loop. `hole` (local coords, may be
 * empty) is skipped entirely: shadows use it to not paint under their object. */
static void rrect_hole(int x, int y, int w, int h, int r, uint32_t c, int a,
                       int hx0, int hy0, int hx1, int hy1)
{
    if (a <= 0 || w <= 0 || h <= 0) return;
    r = MIN(r, MIN(w, h) / 2); r = CLAMP(r, 0, MAXR);
    const uint8_t *m = corner_mask(r);
    uint32_t s = spread(to565(c));
    uint16_t solid = (uint16_t)(s | s >> 16);
    int a16 = a > 256 ? 256 : a;
    unsigned af = (unsigned)(a16 * 16 + 64) >> 7;
    int sx0 = x + G.ox, sy0 = y + G.oy;
    int i0 = MAX(0, G.x0 - sx0), i1 = MIN(w, G.x1 - sx0);
    for (int j = 0; j < h; j++) {
        int yy = sy0 + j;
        if (yy < G.y0 || yy >= G.y1) continue;
        uint16_t *row = fb + yy * LCD_W + sx0;
        int corner_row = (j < r || j >= h - r);
        int in_hole = y + j >= hy0 && y + j < hy1;
        for (int i = i0; i < i1;) {
            if (in_hole && x + i >= hx0 && x + i < hx1) { i = hx1 - x; continue; }
            if (corner_row || i < r || i >= w - r) {
                int cov = rcov(m, i, j, w, h, r);
                unsigned a5 = (unsigned)(a16 * cov + 64) >> 7;
                if (a5) row[i] = a5 >= 32 ? solid : bl(row[i], s, a5);
                i++;
                continue;
            }
            int end = MIN(i1, w - r);
            if (in_hole && hx0 - x > i) end = MIN(end, hx0 - x);
            if (af >= 32) for (; i < end; i++) row[i] = solid;
            else for (; i < end; i++) row[i] = bl(row[i], s, af);
        }
    }
}

void rrect(int x, int y, int w, int h, int r, uint32_t c, int a)
{
    rrect_hole(x, y, w, h, r, c, a, 0, 0, 0, 0);
}

/* Soft drop shadow: a few concentric, nearly transparent rrects, painted only
 * where the object above them won't cover. */
void shadow(int x, int y, int w, int h, int r, int a)
{
    for (int k = 3; k >= 1; k--)
        rrect_hole(x - k, y - k + 2, w + 2 * k, h + 2 * k, r + k, 0, a / (k + 1),
                   x + r / 2, y + r / 2, x + w - r / 2, y + h - r / 2);
}

void image(const uint16_t *px, int w, int h, int x, int y, int r, int a)
{
    if (r == 0 && a >= 256) {
        int cx = x, cy = y, cw = w, ch = h;
        if (!cliprect(&cx, &cy, &cw, &ch)) return;
        const uint16_t *src = px + (cy - y - G.oy) * w + (cx - x - G.ox);
        for (int j = 0; j < ch; j++) {
            uint16_t *d = fb + (cy + j) * LCD_W + cx;
            const uint16_t *q = src + j * w;
            for (int i = 0; i < cw; i++) d[i] = q[i];
        }
        return;
    }
    r = CLAMP(r, 0, MAXR);
    const uint8_t *m = corner_mask(r);
    int sx0 = x + G.ox, sy0 = y + G.oy;
    for (int j = 0; j < h; j++) {
        int yy = sy0 + j;
        if (yy < G.y0 || yy >= G.y1) continue;
        uint16_t *row = fb + yy * LCD_W;
        const uint16_t *src = px + j * w;
        int edge = (j < r || j >= h - r);
        for (int i = 0; i < w; i++) {
            int xx = sx0 + i;
            if (xx < G.x0 || xx >= G.x1) continue;
            int cov = r && (edge || i < r || i >= w - r) ? rcov(m, i, j, w, h, r) : 16;
            unsigned a5 = (unsigned)(a * cov + 64) >> 7;
            if (a5 >= 32) row[xx] = src[i];
            else if (a5) row[xx] = bl(row[xx], spread(src[i]), a5);
        }
    }
}

/* ---------------------------------------------------------------- text */

static int utf8(const char **sp)
{
    const unsigned char *s = (const unsigned char *)*sp;
    int c = *s++;
    if (c >= 0xE0 && (s[0] & 0xC0) == 0x80 && (s[1] & 0xC0) == 0x80) {
        c = ((c & 0x0F) << 12) | ((s[0] & 0x3F) << 6) | (s[1] & 0x3F); s += 2;
    } else if (c >= 0xC0 && (s[0] & 0xC0) == 0x80) {
        c = ((c & 0x1F) << 6) | (s[0] & 0x3F); s += 1;
    }
    *sp = (const char *)s;
    return c;
}

static const glyph_t *find(const font_t *f, int cp)
{
    if (cp >= 32 && cp < 127 && f->n > cp - 32 && f->g[cp - 32].cp == cp) return &f->g[cp - 32];
    for (int i = 0; i < f->n; i++) if (f->g[i].cp == cp) return &f->g[i];
    return cp == '?' ? 0 : find(f, '?');
}

static void draw_glyph(const font_t *f, const glyph_t *g, int x, int y, uint32_t s, const uint8_t *lut)
{
    const unsigned char *b = f->bits + g->off;
    int j0 = MAX(0, G.y0 - y), j1 = MIN(g->h, G.y1 - y);
    int i0 = MAX(0, G.x0 - x), i1 = MIN(g->w, G.x1 - x);
    for (int j = j0; j < j1; j++) {
        uint16_t *row = fb + (y + j) * LCD_W;
        for (int i = i0; i < i1; i++) {
            int xx = x + i, k = j * g->w + i;
            int n = (b[k >> 1] >> ((k & 1) ? 0 : 4)) & 15;
            if (!n) continue;
            unsigned a = lut[n];
            if (G.fw) {
                int l = ((xx - G.fx0) * G.fmul) >> 8, r = ((G.fx1 - 1 - xx) * G.fmul) >> 8;
                a = a * (unsigned)CLAMP(MIN(l, r), 0, 32) >> 5;
            }
            if (a >= 32) row[xx] = (uint16_t)(s | s >> 16);
            else if (a) row[xx] = bl(row[xx], s, a);
        }
    }
}

static void make_lut(uint8_t *lut, int a)
{
    a = CLAMP(a, 0, 256);
    for (int n = 0; n < 16; n++) lut[n] = (uint8_t)((n * a * 32 / 15 + 128) >> 8);
}

int text_w(const font_t *f, const char *s)
{
    int pen = 0;
    while (*s) { const glyph_t *g = find(f, utf8(&s)); if (g) pen += g->adv; }
    return (pen + 8) >> 4;
}

int text(const font_t *f, int x, int y, const char *s, uint32_t c, int a)
{
    uint8_t lut[16]; make_lut(lut, a);
    uint32_t sx = spread(to565(c));
    int pen = (x + G.ox) << 4, base = y + G.oy;
    while (*s) {
        const glyph_t *g = find(f, utf8(&s));
        if (!g) continue;
        if (g->w) draw_glyph(f, g, ((pen + 8) >> 4) + g->x, base + g->y, sx, lut);
        pen += g->adv;
    }
    return ((pen + 8) >> 4) - x - G.ox;
}

/* Draw as much of `s` as fits in maxw, ending in an ellipsis if cut. */
int text_fit(const font_t *f, int x, int y, const char *s, int maxw, uint32_t c, int a)
{
    if (text_w(f, s) <= maxw) return text(f, x, y, s, c, a);
    char buf[128];
    int ell = text_w(f, "…"), n = 0, pen = 0;
    const char *p = s;
    while (*p && n < 120) {
        const char *q = p;
        const glyph_t *g = find(f, utf8(&q));
        int adv = g ? g->adv : 0;
        if (((pen + adv + 8) >> 4) + ell > maxw) break;
        pen += adv;
        while (p < q) buf[n++] = *p++;
    }
    while (n > 0 && buf[n - 1] == ' ') n--;
    buf[n++] = (char)0xE2; buf[n++] = (char)0x80; buf[n++] = (char)0xA6; buf[n] = 0;
    return text(f, x, y, buf, c, a);
}

void icon(int id, int x, int y, uint32_t c, int a)
{
    if (id < 1 || id > f_icons.n) return;
    uint8_t lut[16]; make_lut(lut, a);
    draw_glyph(&f_icons, &f_icons.g[id - 1], x + G.ox, y + G.oy, spread(to565(c)), lut);
}
int icon_w(int id) { return id >= 1 && id <= f_icons.n ? f_icons.g[id - 1].w : 0; }
int icon_h(int id) { return id >= 1 && id <= f_icons.n ? f_icons.g[id - 1].h : 0; }

/* Bilinear scaled blit of a square image with rounded corners. Used for the
 * album carousel, where covers grow and shrink continuously. Keep sw/dw under
 * 2 (callers pick a half-size source below that) or it starts to alias. */
void image_scaled(const uint16_t *px, int sw, int x, int y, int dw, int r, int a)
{
    if (dw <= 0) return;
    r = CLAMP(r, 0, MIN(MAXR, dw / 2));
    const uint8_t *m = corner_mask(r);
    int step = (sw << 8) / dw;
    int sx0 = x + G.ox, sy0 = y + G.oy;
    static uint8_t col_u[LCD_W * 2], col_w[LCD_W * 2];
    if (dw > LCD_W * 2) return;
    for (int i = 0; i < dw; i++) {
        int u = ((i * step) + (step >> 1)) - 128;
        int u0 = CLAMP(u >> 8, 0, sw - 2), fu = u < 0 ? 0 : (u - (u0 << 8));
        col_u[i] = (uint8_t)u0; col_w[i] = (uint8_t)((unsigned)CLAMP(fu, 0, 255) >> 3);
    }
    int i0 = MAX(0, G.x0 - sx0), i1 = MIN(dw, G.x1 - sx0);
    for (int j = 0; j < dw; j++) {
        int yy = sy0 + j;
        if (yy < G.y0 || yy >= G.y1) continue;
        int v = ((j * step) + (step >> 1)) - 128;
        int v0 = CLAMP(v >> 8, 0, sw - 2), fv = v < 0 ? 0 : (v - (v0 << 8));
        unsigned wv = (unsigned)CLAMP(fv, 0, 255) >> 3;
        const uint16_t *r0 = px + v0 * sw, *r1 = r0 + sw;
        uint16_t *row = fb + yy * LCD_W;
        int edge = (j < r || j >= dw - r);
        for (int i = i0; i < i1; i++) {
            int xx = sx0 + i, u0 = col_u[i];
            unsigned wu = col_w[i];
            uint16_t top = bl(r0[u0], spread(r0[u0 + 1]), wu);
            uint16_t bot = bl(r1[u0], spread(r1[u0 + 1]), wu);
            uint16_t p = bl(top, spread(bot), wv);
            int cov = r && (edge || i < r || i >= dw - r) ? rcov(m, i, j, dw, dw, r) : 16;
            unsigned a5 = (unsigned)(a * cov + 64) >> 7;
            if (a5 >= 32) row[xx] = p;
            else if (a5) row[xx] = bl(row[xx], spread(p), a5);
        }
    }
}
