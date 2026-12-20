/* The browser simulator's platform layer: a fictional record collection with
 * procedurally painted covers, a fake audio clock, and the exports the page's
 * JavaScript calls. Nothing in here ships to the iPod — on the device this
 * file is replaced by Rockbox glue (tagcache, the codec engine, real art). */
#include "orbit.h"
#include "gfx.h"
#include "fx.h"
#include "lib.h"
#include "plat.h"
#include "player.h"
#include "smart.h"

#ifdef __wasm__
#define EXPORT(name) __attribute__((export_name(#name)))
__attribute__((import_module("env"), import_name("js_click"))) void js_click(void);
#else                                   /* tools/bench.c links this natively */
#define EXPORT(name)
static void js_click(void) {}
#endif

/* ---------------------------------------------------------------- catalogue */

static const char *artists[] = {
    "Ada & the Fifths", "Hollis Grey", "Juniper Static", "Kite Theory", "Mara Okafor",
    "Night Driver", "Paper Lanterns", "Sunday Satellites", "The Overpass", "Velvet Arcade",
};
#define NART ((int)(sizeof artists / sizeof *artists))

enum { SUN, BLOBS, DOTS, BAUHAUS, RINGS, WAVES };

typedef struct {
    const char *title; int artist, year, style; uint32_t c0, c1, c2, c3;
    const char *tracks[10];
} album_t;

static const album_t albums[] = {
    { "Afterglow Avenue", 5, 2024, BLOBS, RGB(30, 10, 46), RGB(255, 84, 120), RGB(255, 170, 80), 0,
      { "Afterglow Avenue", "Dashboard Glow", "Neon Rain", "Cruise Control", "Last Gas for Miles",
        "Dawn on the Interstate", "Parallel Park", "Headlights" } },
    { "Chrome Hours", 5, 2019, SUN, RGB(16, 6, 40), RGB(150, 30, 110), RGB(255, 196, 70), 0,
      { "Midnight Arterial", "Sodium Lights", "Chrome Hours", "Tunnel Vision", "Overdrive Heart",
        "Exit 42", "Rearview" } },
    { "Coin Slot Heart", 9, 2022, DOTS, RGB(12, 4, 24), RGB(255, 60, 200), RGB(60, 230, 255), 0,
      { "Bonus Round", "Extra Life", "Cabinet Glow", "Two Player", "Ticket Counter", "Final Boss",
        "Credits Roll" } },
    { "Concrete Bloom", 8, 2015, BAUHAUS, RGB(160, 158, 152), RGB(52, 52, 56), RGB(236, 92, 140), 0,
      { "Rebar Roses", "Flyover", "Graffiti Spring", "Underpass Echo", "Concrete Bloom",
        "Rush Hour Waltz", "Bridge Lights", "Gridlock" } },
    { "Interval", 0, 2021, BAUHAUS, RGB(236, 226, 204), RGB(30, 46, 92), RGB(222, 74, 52), 0,
      { "Open Voicing", "Seventh Floor", "Tritone Kiss", "Rest Measure", "Modal Weather", "Resolve",
        "Coda for Two" } },
    { "Low Orbit", 2, 2023, RINGS, RGB(8, 10, 28), RGB(240, 130, 80), RGB(90, 70, 200), 0,
      { "Perigee", "Escape Velocity", "Tidal Lock", "Debris Field", "Weightless Sunday", "Reentry" } },
    { "Neon Psalms", 9, 2018, SUN, RGB(14, 0, 30), RGB(70, 0, 110), RGB(40, 255, 200), 0,
      { "Insert Coin", "High Score", "Pixel Saints", "Neon Psalm", "Continue?", "Joystick Heart",
        "Attract Mode", "Game Over (Reprise)" } },
    { "Quiet Machines", 1, 2018, DOTS, RGB(22, 28, 34), RGB(80, 200, 186), RGB(230, 230, 220), 0,
      { "Servo Lullaby", "Paper Robots", "Standby Light", "Warm Boot", "The Long Idle", "Fan Noise",
        "Sleep Mode" } },
    { "Salt & Honey", 4, 2022, BLOBS, RGB(42, 24, 8), RGB(252, 184, 40), RGB(236, 110, 48), 0,
      { "Salt", "Honey", "Tide Pool Hymn", "Kitchen Radio", "Glass Jar", "Sweet Water", "Brine",
        "Bee Season", "Lighthouse Keeper" } },
    { "Signal Garden", 2, 2020, RINGS, RGB(14, 38, 28), RGB(92, 210, 120), RGB(232, 240, 120), 0,
      { "Antenna Bloom", "Static Roses", "Dial Tone Spring", "Carrier Wave", "Weeds in the Wire",
        "Interference", "Bandwidth", "Night Frequency" } },
    { "Small Weather", 6, 2017, WAVES, RGB(210, 218, 226), RGB(120, 142, 172), RGB(60, 80, 116), 0,
      { "Drizzle", "Fog Over Fields", "Small Weather", "Barometer", "Snow Globe", "Heat Haze",
        "Umbrella Song" } },
    { "Tailwind", 3, 2016, WAVES, RGB(130, 196, 250), RGB(250, 250, 255), RGB(50, 104, 220), 0,
      { "Updraft", "Sixty Feet of String", "Crosswind", "Thermals", "The Long Tail",
        "Landing in Grass", "Gusts" } },
    { "Weekend Gravity", 7, 2021, BLOBS, RGB(250, 222, 200), RGB(240, 118, 88), RGB(70, 70, 150), 0,
      { "Saturday Orbit", "Lazy Moon", "Brunch on Mars", "Slow Rotation", "Hammock Physics",
        "Sunday Scaries", "Lunar Laundry" } },
    /* an audiobook (last: see lib_track_book) */
    { "Winter Lighthouse", 1, 2020, WAVES, RGB(200, 214, 228), RGB(70, 96, 130), RGB(236, 196, 120), 0,
      { "Chapter One", "Chapter Two", "Chapter Three", "Chapter Four", "Chapter Five", "Chapter Six" } },
};
#define NALB ((int)(sizeof albums / sizeof *albums))

/* The songs: each is a track of one of the albums above (track_cat, by its
 * index there), and some may be extra copies of one (to try Remove
 * Duplicates on). Songs can be deleted, so the albums and artists the UI
 * sees are those with songs left, numbered in the catalogue's order. */
#define MAXT 256
static int ntracks, track_cat[MAXT], track_no[MAXT], track_copy[MAXT];
static uint32_t track_ms[MAXT];
static int track_stars[MAXT], track_plays[MAXT];        /* what "iTunes" knows of your listening */
static uint32_t listen_clock = 3000000;
static int nalb, alb_cat[NALB], alb_live[NALB];        /* live album -> catalogue, and back (-1: gone) */
static int nart, art_cat[NART], art_live[NART];
static uint16_t art[NALB][ART * ART];

static void relive(void)
{
    nalb = nart = 0;
    for (int c = 0; c < NALB; c++) alb_live[c] = -1;
    for (int c = 0; c < NART; c++) art_live[c] = -1;
    for (int t = 0; t < ntracks; t++) alb_live[track_cat[t]] = 0;
    for (int c = 0; c < NALB; c++) if (!alb_live[c]) art_live[albums[c].artist] = 0;
    for (int c = 0; c < NALB; c++) if (!alb_live[c]) { alb_cat[nalb] = c; alb_live[c] = nalb++; }
    for (int c = 0; c < NART; c++) if (!art_live[c]) { art_cat[nart] = c; art_live[c] = nart++; }
}

int lib_artists(void)           { return nart; }
const char *lib_artist(int a)   { return a >= 0 && a < nart ? artists[art_cat[a]] : "Unknown Artist"; }
int lib_albums(void)            { return nalb; }
const char *lib_album(int al)   { return al >= 0 && al < nalb ? albums[alb_cat[al]].title : "Unknown Album"; }
int lib_album_artist(int al)    { return al >= 0 && al < nalb ? art_live[albums[alb_cat[al]].artist] : -1; }
int lib_album_year(int al)      { return al >= 0 && al < nalb ? albums[alb_cat[al]].year : 0; }
const uint16_t *lib_album_art(int al) { return al >= 0 && al < nalb ? art[alb_cat[al]] : 0; }
int lib_tracks(void)            { return ntracks; }
const char *lib_track(int t)    { return t >= 0 && t < ntracks ? albums[track_cat[t]].tracks[track_no[t] - 1] : ""; }
int lib_track_album(int t)      { return t >= 0 && t < ntracks ? alb_live[track_cat[t]] : -1; }
int lib_track_no(int t)         { return t >= 0 && t < ntracks ? track_no[t] : 0; }
uint32_t lib_track_ms(int t)    { return t >= 0 && t < ntracks ? track_ms[t] : 0; }
int lib_track_rank(int t)       { return t >= 0 && t < ntracks && !track_copy[t]; }   /* the original beats a copy */
int lib_track_book(int t)       { return t >= 0 && t < ntracks && track_cat[t] == NALB - 1; }
/* the copies aren't iTunes', so they can't be rated */
int lib_track_stars(int t)      { return t >= 0 && t < ntracks && !track_copy[t] ? track_stars[t] : -1; }
int lib_rate(int t, int stars)
{
    if (lib_track_stars(t) < 0 || stars < 0 || stars > 5) return -1;
    track_stars[t] = stars;
    smart_rated(t, stars, track_plays[t]);
    return stars;
}
void lib_played(int t)
{
    if (t < 0 || t >= ntracks) return;
    smart_played(t, ++listen_clock, ++track_plays[t]);
}

int lib_artist_albums(int a, int *out, int max)
{
    int n = 0;
    for (int al = 0; al < nalb && n < max; al++) if (lib_album_artist(al) == a) out[n++] = al;
    for (int i = 1; i < n; i++)                       /* by year */
        for (int j = i; j > 0 && lib_album_year(out[j - 1]) > lib_album_year(out[j]); j--) {
            int t = out[j]; out[j] = out[j - 1]; out[j - 1] = t;
        }
    return n;
}

int lib_album_tracks(int al, int *out, int max)
{
    int n = 0;
    for (int t = 0; t < ntracks && n < max; t++) if (lib_track_album(t) == al) out[n++] = t;
    for (int i = 1; i < n; i++)                       /* by number */
        for (int j = i; j > 0 && track_no[out[j - 1]] > track_no[out[j]]; j--) {
            int t = out[j]; out[j] = out[j - 1]; out[j - 1] = t;
        }
    return n;
}

void player_renumber(const int *map);                /* player.c, for the simulator */
static void playlists_renumber(const int *map);

/* Deleting songs here only forgets them (there are no files to delete) */
int lib_delete(const int *ids, int n)
{
    static int map[MAXT];
    for (int t = 0; t < ntracks; t++) map[t] = 0;
    for (int i = 0; i < n; i++) if (ids[i] >= 0 && ids[i] < ntracks) map[ids[i]] = -1;
    int k = 0;
    for (int t = 0; t < ntracks; t++) {
        if (map[t] < 0) continue;
        map[t] = k;
        track_cat[k] = track_cat[t]; track_no[k] = track_no[t];
        track_copy[k] = track_copy[t]; track_ms[k] = track_ms[t];
        track_stars[k] = track_stars[t]; track_plays[k] = track_plays[t];
        k++;
    }
    int gone = ntracks - k;
    ntracks = k;
    relive();
    player_renumber(map);
    playlists_renumber(map);
    smart_renumber(map);
    return gone;
}

/* ---------------------------------------------------------------- playlists
 * A few that came from "iTunes" (fixed), and your own, kept in memory. */
#define MAXPL 24
static struct { char name[32]; int own, n; int ids[MAXT]; } pls[MAXPL];
static int npl;

static int upper(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
static int name_cmp(const char *a, const char *b)
{
    for (;; a++, b++) {
        int p = upper((unsigned char)*a), q = upper((unsigned char)*b);
        if (p != q || !p) return p - q;
    }
}

/* by name; returns where playlist `p` went */
static int pl_sort(int p)
{
    static char moving[32];
    for (int i = 0; i < 32; i++) moving[i] = pls[p].name[i];
    for (int i = 1; i < npl; i++)
        for (int j = i; j > 0 && name_cmp(pls[j - 1].name, pls[j].name) > 0; j--) {
            static __typeof__(pls[0]) t;
            t = pls[j]; pls[j] = pls[j - 1]; pls[j - 1] = t;
        }
    for (int i = 0; i < npl; i++) if (!name_cmp(pls[i].name, moving)) return i;
    return -1;
}

static int pl_named(const char *name)
{
    for (int i = 0; i < npl; i++) if (!name_cmp(pls[i].name, name)) return i;
    return -1;
}

static void pl_set_name(int p, const char *name)
{
    int i = 0;
    for (; name[i] && i < 31; i++) pls[p].name[i] = name[i];
    pls[p].name[i] = 0;
}

int lib_playlists(void)           { return npl; }
const char *lib_playlist(int p)   { return p >= 0 && p < npl ? pls[p].name : ""; }
int lib_playlist_own(int p)       { return p >= 0 && p < npl && pls[p].own; }
int lib_playlist_size(int p)      { return p >= 0 && p < npl ? pls[p].n : 0; }
const int *lib_playlist_songs(int p, int *n) { *n = lib_playlist_size(p); return p >= 0 && p < npl ? pls[p].ids : 0; }

int lib_playlist_new(const char *name)
{
    if (npl >= MAXPL) { orbit_hint("No room for more playlists"); return -1; }
    if (pl_named(name) >= 0) { orbit_hint("There's one called that already"); return -1; }
    pl_set_name(npl, name);
    pls[npl].own = 1; pls[npl].n = 0;
    npl++;
    return pl_sort(npl - 1);
}

int lib_playlist_add(int p, const int *ids, int n)
{
    if (!lib_playlist_own(p)) return -1;
    int got = 0;
    for (int i = 0; i < n && pls[p].n < MAXT; i++) pls[p].ids[pls[p].n++] = ids[i], got++;
    return got;
}

int lib_playlist_remove(int p, int i)
{
    if (!lib_playlist_own(p) || i < 0 || i >= pls[p].n) return -1;
    for (int k = i; k < pls[p].n - 1; k++) pls[p].ids[k] = pls[p].ids[k + 1];
    pls[p].n--;
    return 0;
}

int lib_playlist_rename(int p, const char *name)
{
    if (!lib_playlist_own(p)) return -1;
    int other = pl_named(name);
    if (other >= 0 && other != p) { orbit_hint("There's one called that already"); return -1; }
    pl_set_name(p, name);
    return pl_sort(p);
}

int lib_playlist_delete(int p)
{
    if (!lib_playlist_own(p)) return -1;
    for (int i = p; i < npl - 1; i++) pls[i] = pls[i + 1];
    npl--;
    return 0;
}

/* deleted songs leave every playlist (as iTunes' do on the iPod; yours
 * simply skip them) */
static void playlists_renumber(const int *map)
{
    for (int p = 0; p < npl; p++) {
        int k = 0;
        for (int i = 0; i < pls[p].n; i++) if (map[pls[p].ids[i]] >= 0) pls[p].ids[k++] = map[pls[p].ids[i]];
        pls[p].n = k;
    }
}

/* "iTunes'" playlists, as albums (catalogue order) and track numbers */
static const struct { const char *name; int own; signed char songs[16][2]; } sample_pls[] = {
    { "Road Trip", 0, { {0, 1}, {0, 3}, {11, 1}, {1, 5}, {11, 2}, {6, 2}, {0, 4}, {12, 1}, {3, 2}, {1, 6}, {-1, 0} } },
    { "Late Night", 0, { {7, 3}, {10, 2}, {5, 5}, {4, 4}, {7, 5}, {1, 1}, {10, 5}, {7, 7}, {-1, 0} } },
    { "Sunday Morning", 0, { {12, 2}, {8, 4}, {9, 5}, {12, 5}, {8, 2}, {10, 1}, {-1, 0} } },
    { "Favourites", 1, { {5, 2}, {8, 1}, {2, 4}, {-1, 0} } },
};

static void make_playlists(void)
{
    npl = 0;
    for (unsigned k = 0; k < sizeof sample_pls / sizeof *sample_pls; k++) {
        pl_set_name(npl, sample_pls[k].name);
        pls[npl].own = sample_pls[k].own; pls[npl].n = 0;
        for (int i = 0; i < 16 && sample_pls[k].songs[i][0] >= 0; i++)
            for (int t = 0; t < ntracks; t++)
                if (track_cat[t] == sample_pls[k].songs[i][0] && track_no[t] == sample_pls[k].songs[i][1] && !track_copy[t]) {
                    pls[npl].ids[pls[npl].n++] = t; break;
                }
        npl++;
    }
    pl_sort(0);
}

/* ---------------------------------------------------------------- cover art */

static uint32_t hash(uint32_t x) { x ^= x >> 16; x *= 0x7feb352d; x ^= x >> 15; x *= 0x846ca68b; x ^= x >> 16; return x; }

static int isqrt(int v)
{
    int r = 0, b = 1 << 14;
    while (b > v) b >>= 2;
    while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; }
    return r;
}

static uint32_t paint(const album_t *a, int x, int y, int seed)
{
    uint32_t c0 = a->c0, c1 = a->c1, c2 = a->c2;
    switch (a->style) {
    case SUN: {
        uint32_t bg = mix(c0, c1, y * 256 / (ART - 1));
        int dx = x - 40, dy = y - 46, d2 = dx * dx + dy * dy, r = 25;
        int band = y > 44 && ((y - 44) % 7) < (y - 44) / 6;
        if (d2 < r * r && !band) return mix(c2, mix(c2, c1, 150), CLAMP((y - 21) * 256 / 50, 0, 256));
        int d = isqrt(d2);
        if (d >= r && d < r + 14) return mix(bg, c2, (r + 14 - d) * 70 / 14);
        if (y > 64) {                                  /* a perspective floor grid */
            int gx = ((x - 40) * 16 / (y - 54)) & 7, gy = (y * y / 40) % 6;
            if (gx == 0 || gy == 0) return mix(bg, c2, 90);
        }
        return bg;
    }
    case BLOBS: {
        static const int bx[3] = { 18, 62, 60 }, by[3] = { 24, 58, 14 }, br[3] = { 46, 48, 32 };
        uint32_t col[3] = { c1, c2, mix(c1, c2, 128) };
        int wr = 0, wg = 0, wb = 0, ws = 0;
        for (int k = 0; k < 3; k++) {
            int ox = bx[(k + seed) % 3], oy = by[k];
            int d2 = (x - ox) * (x - ox) + (y - oy) * (y - oy), r2 = br[k] * br[k];
            if (d2 >= r2) continue;
            int w = 256 - d2 * 256 / r2; w = w * w >> 8;
            wr += CR(col[k]) * w; wg += CG(col[k]) * w; wb += CB(col[k]) * w; ws += w;
        }
        if (!ws) return c0;
        uint32_t blob = RGB(wr / ws, wg / ws, wb / ws);
        return mix(c0, blob, MIN(256, ws));
    }
    case DOTS: {
        int cx = (x & ~7) + 4, cy = (y & ~7) + 4, dx = x - cx, dy = y - cy;
        int rad = 1 + (x + (ART - y)) * 4 / (2 * ART) + ((isin(x * 9 + y * 5) + 256) >> 8);
        uint32_t ink = mix(c1, c2, x * 256 / ART);
        return dx * dx + dy * dy <= rad * rad ? ink : mix(c0, ink, 26);
    }
    case BAUHAUS: {
        int cell = (y / 40) * 2 + x / 40, lx = x % 40, ly = y % 40;
        uint32_t pal[3] = { c0, c1, c2 };
        uint32_t bg = pal[(cell + seed) % 3], fg = pal[(cell + seed + 1) % 3];
        int corner = (int)(hash((uint32_t)(cell + seed * 7)) & 3);
        int ax = corner & 1 ? 39 : 0, ay = corner & 2 ? 39 : 0;
        int d2 = (lx - ax) * (lx - ax) + (ly - ay) * (ly - ay);
        if (cell == ((seed + 2) & 3)) return d2 < 38 * 38 && d2 > 22 * 22 ? fg : bg;
        return d2 < 38 * 38 ? fg : bg;
    }
    case RINGS: {
        int dx = x - 30, dy = y - 50, d = isqrt(dx * dx + dy * dy);
        uint32_t base = mix(c0, mix(c0, c2, 90), y * 256 / ART);
        if (d < 15) return mix(c1, c2, d * 120 / 15);
        if (d % 8 < 3) return mix(base, (d / 8) & 1 ? c1 : c2, CLAMP(256 - d * 3, 40, 256));
        return base;
    }
    default: {                                         /* WAVES */
        int v = y * 4 + (isin(x * 10 + y * 3 + seed * 90) * 22 >> 8);
        int band = v / 36;
        uint32_t c = band % 3 == 0 ? c0 : band % 3 == 1 ? c1 : c2;
        int edge = v % 36;
        return edge < 4 ? mix(c, RGB(255, 255, 255), 40) : c;
    }
    }
}

static void paint_covers(void)
{
#ifdef BENCH            /* same pixel count, cheap pattern: per-frame cost doesn't depend on content */
    for (int al = 0; al < NALB; al++)
        for (int i = 0; i < ART * ART; i++) art[al][i] = to565(mix(albums[al].c0, albums[al].c1, (i % ART) * 3));
    return;
#endif
    for (int al = 0; al < NALB; al++)
        for (int y = 0; y < ART; y++)
            for (int x = 0; x < ART; x++) {
                uint32_t c = paint(&albums[al], x, y, al);
                int g = (int)(hash((uint32_t)(al * 7919 + y * ART + x)) & 7) - 3;   /* film grain */
                art[al][y * ART + x] = dither565(CLAMP(CR(c) + g, 0, 255), CLAMP(CG(c) + g, 0, 255),
                                                 CLAMP(CB(c) + g, 0, 255), x, y);
            }
}

/* ---------------------------------------------------------------- fake audio */

static int a_track = -1, a_paused, a_volume;
static uint32_t a_pos, a_since;

static uint32_t elapsed(void)
{
    uint32_t e = a_paused ? a_pos : a_pos + (orbit_now() - a_since);
    uint32_t len = lib_track_ms(a_track);
    return e > len ? len : e;
}
void plat_audio_start(int t)        { a_track = t; a_pos = 0; a_since = orbit_now(); a_paused = 0; }
void plat_audio_pause(int p)
{
    if (p && !a_paused) a_pos = elapsed();
    if (!p && a_paused) a_since = orbit_now();
    a_paused = p;
}
uint32_t plat_audio_elapsed(void)   { return a_track < 0 ? 0 : elapsed(); }
void plat_audio_seek(uint32_t ms)   { a_pos = ms; a_since = orbit_now(); }
int  plat_audio_ended(void)         { return a_track >= 0 && elapsed() >= lib_track_ms(a_track); }
void plat_audio_volume(int pct)     { a_volume = pct; }
void plat_click(void)               { js_click(); }

/* ---------------------------------------------------------------- exports */

/* ---------------------------------------------------------------- the rest of the iPod */

static uint32_t sleep_at;                /* the sleep timer: when it switches off (0: off) */
static int powered_off, autostart;
static uint32_t prefs;

int plat_sleep(int minutes)
{
    if (minutes >= 0) sleep_at = minutes ? orbit_now() + (uint32_t)minutes * 60000u : 0;
    return sleep_at > orbit_now() ? (int)((sleep_at - orbit_now() + 999) / 1000) : 0;
}

/* the screen goes dark and the music stops; any button wakes it */
void plat_power_off(void)
{
    powered_off = 1;
    sleep_at = 0;
    if (player_playing()) player_toggle();
}

int plat_autostart(int on) { if (on >= 0) autostart = on; return autostart; }
void plat_save_prefs(uint32_t p) { prefs = p; }

/* the sound: remembered, nothing to hear */
static int eq_preset, speaker = SPK_OFF;
int plat_eq(int preset) { if (preset >= 0) eq_preset = preset; return eq_preset; }
int plat_eq_live(void) { return 1; }
int plat_speaker(int mode) { if (mode >= 0 && mode <= SPK_ALWAYS) speaker = mode; return speaker; }
static int strcmp_(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return (unsigned char)*a - (unsigned char)*b; }
static int crossfade, soundcheck;
int plat_crossfade(int on) { if (on >= 0) crossfade = on; return crossfade; }
int plat_crossfade_live(void) { return 1; }
int plat_soundcheck(int on) { if (on >= 0) soundcheck = on; return soundcheck; }

/* words for a couple of songs: one timed (LRC), one plain */
const char *plat_lyrics(int track)
{
    const char *t = lib_track(track);
    if (!strcmp_(t, "Neon Rain"))
        return "[ti:Neon Rain]\n[ar:Night Driver]\n"
               "[00:01.00]Neon rain on the windscreen\n[00:06.50]every light a little louder than it's been\n"
               "[00:12.00]\n[00:14.00]Keep the engine humming low\n[00:19.00]there's a city where the night roads go\n"
               "[00:25.00]Neon rain, neon rain\n[00:30.00]wash the whole day out again\n";
    if (!strcmp_(t, "Dashboard Glow"))
        return "Green light on the dashboard\r\nall the way to the coast\r\n\r\n"
               "Radio low and the windows down, and the long road home is the part I love the most\r\n";
    return 0;
}

/* ---------------------------------------------------------------- genres and composers */

static const char *genres[] = { "Electronic", "Indie", "Jazz", "Pop", "Rock", "Ambient", "Soul" };
static const char *cat_of(int kind, int c)          /* a catalogue album's; 0: none */
{
    if (kind == CAT_GENRE) return c % 9 == 4 ? 0 : genres[c * 5 % 7];
    return albums[c].artist % 3 == 2 ? 0 : artists[albums[c].artist];
}
static const char *cat_names[2][32];
static int ncat[2], cat_songs_buf[MAXT];
static void cats_build(int kind)
{
    int n = 0, unknown = 0;
    for (int al = 0; al < nalb; al++) {
        const char *nm = cat_of(kind, alb_cat[al]);
        if (!nm) { unknown = 1; continue; }
        int k = 0;
        while (k < n && name_cmp(cat_names[kind][k], nm) < 0) k++;
        if (k < n && !name_cmp(cat_names[kind][k], nm)) continue;
        for (int j = n++; j > k; j--) cat_names[kind][j] = cat_names[kind][j - 1];
        cat_names[kind][k] = nm;
    }
    if (unknown) cat_names[kind][n++] = kind ? "Unknown Composer" : "Unknown Genre";
    ncat[kind] = n;
}
int lib_cats(int kind) { cats_build(kind & 1); return ncat[kind & 1]; }
const char *lib_cat(int kind, int i) { kind &= 1; cats_build(kind); return i >= 0 && i < ncat[kind] ? cat_names[kind][i] : ""; }
const int *lib_cat_songs(int kind, int i, int *n)
{
    const char *want = lib_cat(kind, i);
    int unknown = i == ncat[kind & 1] - 1 && !strcmp_(want, kind ? "Unknown Composer" : "Unknown Genre");
    *n = 0;
    for (int al = 0; al < nalb; al++) {
        const char *nm = cat_of(kind, alb_cat[al]);
        if (unknown ? nm != 0 : !nm || strcmp_(nm, want)) continue;
        *n += lib_album_tracks(al, cat_songs_buf + *n, MAXT - *n);
    }
    return cat_songs_buf;
}

/* ---------------------------------------------------------------- exports */

/* flags: 1 = with a few extra copies of songs, for Remove Duplicates */
EXPORT(sim_init_with) void sim_init_with(int flags)
{
    for (int al = 0; al < NALB; al++)
        for (int k = 0; k < 10 && albums[al].tracks[k]; k++) {
            track_cat[ntracks] = al; track_no[ntracks] = k + 1;
            track_ms[ntracks] = (140 + hash((uint32_t)ntracks * 31u + 7u) % 190) * 1000;
            ntracks++;
        }
    /* copies of three songs, one of them twice, listed before the originals
     * where that's possible (the best copy is kept, not the first) */
    static const int copies[] = { 2, 2, 17, 40 };
    for (int i = 0; (flags & 1) && i < 4 && ntracks < MAXT; i++) {
        int t = copies[i];
        track_cat[ntracks] = track_cat[t]; track_no[ntracks] = track_no[t];
        track_ms[ntracks] = track_ms[t] + 700; track_copy[ntracks] = 1;
        ntracks++;
    }
    relive();
    make_playlists();
    paint_covers();
    /* a listening history: later albums added later, some songs played
     * and rated */
    smart_reset();
    for (int t = 0; t < ntracks; t++) {
        uint32_t h = hash((uint32_t)t * 2654435761u + 99u);
        if (!track_copy[t]) {
            track_plays[t] = h % 3 ? (int)(h >> 8) % 23 : 0;
            track_stars[t] = h % 5 == 1 ? 5 : h % 5 == 2 ? 4 : h % 7 == 3 ? 3 : 0;
        }
        smart_offer(t, 1000000u + (uint32_t)track_cat[t] * 1440u + (uint32_t)track_no[t],
                    track_plays[t] ? 2000000u + (h >> 4) % 900000u : 0, track_plays[t], track_stars[t]);
    }
    orbit_init();
}
EXPORT(sim_init) void sim_init(void) { sim_init_with(0); }

EXPORT(sim_fb) uint16_t *sim_fb(void) { return fb; }
EXPORT(sim_frame) void sim_frame(uint32_t now)
{
    if (sleep_at && now >= sleep_at) plat_power_off();          /* the sleep timer ran out */
    if (powered_off) { for (int i = 0; i < LCD_W * LCD_H; i++) fb[i] = 0; return; }
    orbit_frame(now);
}
EXPORT(sim_wheel_touch) void sim_wheel_touch(int pos) { if (!powered_off) orbit_wheel_touch(pos); }
EXPORT(sim_wheel_step) void sim_wheel_step(int steps) { if (!powered_off) orbit_wheel_step(steps); }
EXPORT(sim_button) void sim_button(int b, int down)
{
    if (powered_off) { if (down && b != BTN_HOLD) powered_off = 2; else if (!down && powered_off == 2) powered_off = 0; return; }
    orbit_button(b, down);
}
EXPORT(sim_clock) void sim_clock(int h, int m) { orbit_set_clock(h, m); }
EXPORT(sim_battery) void sim_battery(int pct, int chg) { orbit_set_battery(pct, chg); }
/* test hook: jump the current song to `ms` (used by the screenshot script) */
EXPORT(sim_seek) void sim_seek(uint32_t ms) { plat_audio_seek(ms); }
EXPORT(sim_volume) int sim_volume(void) { return a_volume; }
/* for tools/coretest.js: where the UI is, and what's playing */
EXPORT(sim_where) const char *sim_where(void) { return orbit_where(); }
EXPORT(sim_elapsed) uint32_t sim_elapsed(void) { return player_elapsed(); }
EXPORT(sim_title) const char *sim_title(void) { return player_title(); }
EXPORT(sim_off) int sim_off(void) { return powered_off; }
EXPORT(sim_playing) int sim_playing(void) { return player_playing(); }
EXPORT(sim_sleep) int sim_sleep(void) { return plat_sleep(-1); }
EXPORT(sim_copies) int sim_copies(void) { int n = 0; for (int t = 0; t < ntracks; t++) n += track_copy[t]; return n; }
EXPORT(sim_albums) int sim_albums(void) { return nalb; }
EXPORT(sim_tracks) int sim_tracks(void) { return ntracks; }
EXPORT(sim_queue) int sim_queue(void) { return player_count(); }
EXPORT(sim_pos) int sim_pos(void) { return player_pos(); }
EXPORT(sim_autostart) int sim_autostart(void) { return autostart; }
EXPORT(sim_prefs) uint32_t sim_prefs(void) { return prefs; }
EXPORT(sim_eq) int sim_eq(void) { return eq_preset; }
EXPORT(sim_speaker) int sim_speaker(void) { return speaker; }
EXPORT(sim_crossfade) int sim_crossfade(void) { return crossfade; }
EXPORT(sim_soundcheck) int sim_soundcheck(void) { return soundcheck; }
EXPORT(sim_playlists) int sim_playlists(void) { return npl; }
EXPORT(sim_playlist_size) int sim_playlist_size(int p) { return lib_playlist_size(p); }
EXPORT(sim_upnext) int sim_upnext(void) { return player_upnext_count(); }

/* ---- films: the demo (tools/demo.orbf, copied in by the page), with a
 * clock for its sound */
#include "movie.h"
static uint8_t film_data[320 * 1024];
static uint32_t film_len, f_saved, f_pos, f_since;
static int f_on, f_paused;
static uint16_t film_mem[(MV_MAX_W * MV_MAX_H * 2 + 20 * 1024) / 2];
EXPORT(sim_film_buf) uint8_t *sim_film_buf(void) { return film_data; }
EXPORT(sim_film_set) void sim_film_set(uint32_t n) { film_len = n <= sizeof film_data ? n : 0; }
EXPORT(sim_film_saved) uint32_t sim_film_saved(void) { return f_saved; }
EXPORT(sim_drew) int sim_drew(void) { return orbit_drew(); }
int plat_movies(void) { return film_len ? 1 : 0; }
const char *plat_movie_name(int i) { (void)i; return "Mandelbrot Dive"; }
int plat_movie_open(int i) { return film_len && i == 0 ? 0 : -1; }
void *plat_movie_mem(int *size) { *size = sizeof film_mem; return film_mem; }
int plat_movie_read(uint32_t off, void *buf, int len)
{
    if (off >= film_len) return 0;
    if ((uint32_t)len > film_len - off) len = (int)(film_len - off);
    for (int i = 0; i < len; i++) ((uint8_t *)buf)[i] = film_data[off + i];
    return len;
}
static uint32_t f_el(void) { return f_paused ? f_pos : f_pos + (orbit_now() - f_since); }
void plat_movie_start(uint32_t ms)
{
    if (player_playing()) player_toggle();      /* the film's sound in the music's place */
    f_pos = ms; f_since = orbit_now(); f_paused = 0; f_on = 1;
}
int32_t plat_movie_ms(void)
{
    if (!f_on) return -1;
    uint32_t e = f_el(), end = mv_len() > (uint32_t)(mv_delay() > 0 ? mv_delay() : 0) ? mv_len() - (uint32_t)(mv_delay() > 0 ? mv_delay() : 0) : 0;
    return e >= end ? -2 : (int32_t)e;
}
void plat_movie_pause(int p) { if (p && !f_paused) f_pos = f_el(); if (!p && f_paused) f_since = orbit_now(); f_paused = p; }
int plat_movie_seek(uint32_t ms) { f_pos = ms; f_since = orbit_now(); return 0; }
void plat_movie_close(void) { f_on = 0; }
uint32_t plat_movie_saved(int i) { (void)i; return f_saved; }
void plat_movie_save(int i, uint32_t ms) { (void)i; f_saved = ms; }
