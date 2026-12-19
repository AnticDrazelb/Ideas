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
};
#define NALB ((int)(sizeof albums / sizeof *albums))

/* The songs: each is a track of one of the albums above (track_cat, by its
 * index there), and some may be extra copies of one (to try Remove
 * Duplicates on). Songs can be deleted, so the albums and artists the UI
 * sees are those with songs left, numbered in the catalogue's order. */
#define MAXT 256
static int ntracks, track_cat[MAXT], track_no[MAXT], track_copy[MAXT];
static uint32_t track_ms[MAXT];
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
        k++;
    }
    int gone = ntracks - k;
    ntracks = k;
    relive();
    player_renumber(map);
    return gone;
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
    paint_covers();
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
