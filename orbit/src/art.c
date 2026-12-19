/* Album art: drawing it at any size, and deriving the two things the "modern"
 * look leans on — a blurred backdrop for Now Playing and an accent colour that
 * tints the whole UI to match whatever's playing. */
#include "art.h"
#include "gfx.h"
#include "fx.h"
#include "lib.h"
#include "assets.h"

#define HALF (ART / 2)
#ifndef ORBIT_HALF_CACHE
#define ORBIT_HALF_CACHE 24
#endif
#define CACHE ORBIT_HALF_CACHE

/* Half-size copies (box filtered) so small draws never sample the master at
 * more than 2:1. A tiny LRU: the device can't hold every album at once. */
static uint16_t half[CACHE][HALF * HALF];
static int      half_id[CACHE] = { [0 ... CACHE - 1] = -1 };
static uint32_t half_use[CACHE], use_clock;

static const uint16_t *art_half(int al, const uint16_t *src)
{
    int slot = 0;
    for (int i = 0; i < CACHE; i++) {
        if (half_id[i] == al) { half_use[i] = ++use_clock; return half[i]; }
        if (half_use[i] < half_use[slot]) slot = i;
    }
    uint16_t *d = half[slot];
    for (int y = 0; y < HALF; y++)
        for (int x = 0; x < HALF; x++) {
            const uint16_t *s = src + (y * 2) * ART + x * 2;
            uint32_t a = from565(s[0]), b = from565(s[1]), c = from565(s[ART]), e = from565(s[ART + 1]);
            d[y * HALF + x] = to565(RGB((CR(a) + CR(b) + CR(c) + CR(e)) >> 2,
                                        (CG(a) + CG(b) + CG(c) + CG(e)) >> 2,
                                        (CB(a) + CB(b) + CB(c) + CB(e)) >> 2));
        }
    half_id[slot] = al; half_use[slot] = ++use_clock;
    return d;
}

void art_forget(void)
{
    for (int i = 0; i < CACHE; i++) { half_id[i] = -1; half_use[i] = 0; }
}

void art_draw(int al, int x, int y, int size, int r, int a)
{
    const uint16_t *src = al >= 0 ? lib_album_art(al) : 0;
    if (!src) {
        rrect(x, y, size, size, r, RGB(44, 44, 52), a);
        icon(I_SONG, x + (size - 12) / 2, y + (size - 12) / 2, RGB(120, 120, 132), a);
        return;
    }
    if (size == ART)       image(src, ART, ART, x, y, r, a);
    else if (size == HALF) image(art_half(al, src), HALF, HALF, x, y, r, a);
    else if (size > HALF)  image_scaled(src, ART, x, y, size, r, a);
    else                   image_scaled(art_half(al, src), HALF, x, y, size, r, a);
}

static void grid_avg(const uint16_t *src, int gw, int gh, int *rgb)
{
    for (int gy = 0; gy < gh; gy++)
        for (int gx = 0; gx < gw; gx++) {
            int x0 = gx * ART / gw, x1 = (gx + 1) * ART / gw;
            int y0 = gy * ART / gh, y1 = (gy + 1) * ART / gh;
            int r = 0, g = 0, b = 0, n = 0;
            for (int y = y0; y < y1; y += 2)
                for (int x = x0; x < x1; x += 2) {
                    uint32_t c = from565(src[y * ART + x]);
                    r += CR(c); g += CG(c); b += CB(c); n++;
                }
            int *o = rgb + (gy * gw + gx) * 3;
            o[0] = r / n; o[1] = g / n; o[2] = b / n;
        }
}

/* "Blur" for free: average the cover down to a 4x3 grid, push the saturation,
 * then stretch it back over the screen bilinearly with ordered dithering.
 * The result is the soft colour field behind Now Playing. The grid is all
 * that's kept: it's drawn out again each frame (straight onto the screen,
 * where memory's short) rather than held as a picture. */
enum { GW = 4, GH = 3 };

void art_backdrop_grid(int al, int16_t *grid)
{
    const uint16_t *src = al >= 0 ? lib_album_art(al) : 0;
    int g[GW * GH * 3];
    if (src) grid_avg(src, GW, GH, g);
    else for (int i = 0; i < GW * GH * 3; i++) g[i] = 40;
    for (int i = 0; i < GW * GH; i++) {
        int *c = g + i * 3, avg = (c[0] + c[1] + c[2]) / 3;
        for (int k = 0; k < 3; k++) grid[i * 3 + k] = (int16_t)(CLAMP(avg + (c[k] - avg) * 3 / 2, 0, 255) * 128);
    }
}

static const uint8_t bayer[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };

void art_backdrop_draw(const int16_t *g, uint16_t *out, int fade)
{
    uint16_t row[LCD_W];
    fade = CLAMP(fade, 0, 256);
    for (int y = 0; y < LCD_H; y++) {
        int x0 = 0, x1 = LCD_W;
        uint16_t *dst = out ? out + y * LCD_W : gfx_row(y, &x0, &x1);
        if (!dst) continue;
        int fy = ((y * 2 + 1) * GH * 128 / LCD_H) - 128;          /* Q8 grid coords */
        int y0 = CLAMP(fy >> 8, 0, GH - 2), ty = CLAMP(fy - (y0 << 8), 0, 256);
        int shade = (150 - y * 70 / LCD_H) * fade >> 8;             /* darker toward the bottom */
        int col[GW][3];                                             /* this row, at each grid column */
        for (int gx = 0; gx < GW; gx++)
            for (int k = 0; k < 3; k++) {
                int a = g[(y0 * GW + gx) * 3 + k], c = g[((y0 + 1) * GW + gx) * 3 + k];
                col[gx][k] = ((a + (((c - a) * ty) >> 8)) >> 7) * shade;  /* 8.8 fixed */
            }
        const uint8_t *bt = bayer + ((y & 3) << 2);
#define PX(r, gg, bb, x) do { int t_ = bt[(x) & 3], r_ = MIN(255, ((r) >> 8) + (t_ >> 1)), \
            g_ = MIN(255, ((gg) >> 8) + (t_ >> 2)), b_ = MIN(255, ((bb) >> 8) + (t_ >> 1)); \
            row[x] = (uint16_t)(((r_ >> 3) << 11) | ((g_ >> 2) << 5) | (b_ >> 3)); } while (0)
        /* across the row: linear between grid columns, stepped not recomputed */
        int seg = LCD_W / GW, x = 0;
        for (int c0 = 0; c0 < GW; c0++) {
            int c1 = MIN(c0 + 1, GW - 1), end = c0 == GW - 1 ? LCD_W : (c0 + 1) * seg + seg / 2;
            if (c0 == 0) for (; x < seg / 2; x++) PX(col[0][0], col[0][1], col[0][2], x);
            if (c0 == GW - 1) { for (; x < LCD_W; x++) PX(col[c0][0], col[c0][1], col[c0][2], x); break; }
            int r = col[c0][0], gg = col[c0][1], bb = col[c0][2];
            int dr = (col[c1][0] - r) / seg, dg = (col[c1][1] - gg) / seg, db = (col[c1][2] - bb) / seg;
            for (; x < end; x++) {
                PX(r, gg, bb, x);
                r += dr; gg += dg; bb += db;
            }
        }
#undef PX
        for (int i = x0; i < x1; i++) dst[i] = row[i];
    }
}

/* Pick the most vivid reasonably-bright region of the cover, then normalise it
 * so white text on top of it always reads. Grey covers keep the default. */
uint32_t art_accent(int al, uint32_t fallback)
{
    const uint16_t *src = al >= 0 ? lib_album_art(al) : 0;
    if (!src) return fallback;
    int g[8 * 8 * 3], best = -1, bs = 0;
    grid_avg(src, 8, 8, g);
    for (int i = 0; i < 64; i++) {
        int *c = g + i * 3;
        int mx = MAX(c[0], MAX(c[1], c[2])), mn = MIN(c[0], MIN(c[1], c[2]));
        if (mx < 50) continue;
        int score = (mx - mn) * 3 + mx;
        if (mx - mn > 40 && score > bs) { bs = score; best = i; }
    }
    if (best < 0) return fallback;
    int *c = g + best * 3, mx = MAX(c[0], MAX(c[1], c[2]));
    int r = c[0] * 225 / mx, gg = c[1] * 225 / mx, b = c[2] * 225 / mx;
    int luma = (r * 77 + gg * 150 + b * 29) >> 8;
    if (luma > 150) { r = r * 150 / luma; gg = gg * 150 / luma; b = b * 150 / luma; }
    return RGB(r, gg, b);
}
