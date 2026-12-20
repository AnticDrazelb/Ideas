/* ORBIT's interface: views, motion, and the wheel.
 *
 * Every moving thing is a spring (fx.h) with a target. Input only ever moves
 * targets; the frame loop steps the springs and draws whatever they say. That
 * one rule is most of what makes it feel modern: nothing jumps, everything can
 * be interrupted mid-flight, and a fast spin of the wheel produces motion that
 * catches up instead of a slideshow. */
#include "orbit.h"
#include "gfx.h"
#include "fx.h"
#include "assets.h"
#include "lib.h"
#include "player.h"
#include "plat.h"
#include "art.h"
#include "smart.h"
#include "movie.h"
#define ORBIT_EQ_UI
#include "eqpresets.h"

#define SB_H    15
#define DETENT  4               /* wheel positions per list row: 24 rows per turn */
#define NOTCH   6               /* positions per volume notch in Now Playing: 16 per turn */
#define QUIET   250             /* ms after a button during which the wheel is ignored */
#define SEEK_HOLD 450           /* ms ⏮/⏭ must be held in Now Playing to seek */
#define PLAY_HOLD 500           /* ms ⏯ is held to bring up the options */
#define MAXV    8
#define MAXIDS  512             /* rows a view keeps ids for: an album's songs, search results */
#ifndef ORBIT_MAX_TRACKS
#define ORBIT_MAX_TRACKS 512
#endif
#ifndef ORBIT_MAX_ALBUMS
#define ORBIT_MAX_ALBUMS 256
#endif

/* the lists come dark or light (Settings, Appearance); Now Playing and the
 * lock screen are always dark, over the cover */
static int light;
#define BG      (light ? RGB(242, 242, 247) : RGB(9, 9, 13))
#define SURF    (light ? RGB(224, 224, 232) : RGB(30, 30, 38))
#define TXT     (light ? RGB(22, 22, 28) : RGB(240, 240, 245))
#define TXT2    (light ? RGB(100, 100, 112) : RGB(150, 150, 162))
#define TXT3    (light ? RGB(150, 150, 162) : RGB(96, 96, 108))
#define DSURF   RGB(30, 30, 38)
#define DTXT    RGB(240, 240, 245)
#define DTXT2   RGB(150, 150, 162)
#define DTXT3   RGB(96, 96, 108)
#define WHITE   RGB(255, 255, 255)
#define DEFAULT_ACCENT RGB(58, 122, 255)
#define RED     RGB(255, 84, 84)

/* the screens; from V_OPTIONS on they're sheets, brought up over the others */
enum { V_HOME, V_ARTISTS, V_ALBUMS, V_TRACKS, V_SONGS, V_PLAYLISTS, V_PLAYLIST, V_SETTINGS,
       V_ABOUT, V_EQ, V_CATS, V_RESULTS, V_MOVIES,
       V_OPTIONS, V_SLEEP, V_RATE, V_CONFIRM, V_DUPES, V_ADDTO, V_NAME, V_UPNEXT, V_LYRICS };
/* what the options act on */
enum { T_NONE, T_SONG, T_ALBUM, T_ARTIST, T_PLAYLIST };
/* the options, settings and sleep timer rows (kept in a view's ids) */
enum { O_PLAY_NEXT, O_UP_NEXT, O_ADD_PL, O_SHUFFLE_PL, O_QUEUE, O_GO_ALBUM, O_GO_ARTIST,
       O_PL_REMOVE, O_UQ_REMOVE, O_UQ_CLEAR, O_RENAME, O_DELETE, O_SLEEP, O_OFF, O_RATE, O_LYRICS };
enum { S_SHUFFLE, S_REPEAT, S_CROSSFADE, S_SOUNDCHECK, S_EQ, S_SPEAKER, S_LIGHT, S_ACCENT, S_CLICKS, S_REDUCE,
       S_AUTOSTART, S_DUPES };
#define MAXSET 14
/* the home screen's rows */
enum { H_PLAYLISTS, H_ARTISTS, H_ALBUMS, H_SONGS, H_GENRES, H_COMPOSERS, H_BOOKS, H_MOVIES, H_SEARCH,
       H_SHUFFLE, H_SHUFFLE_AL, H_SETTINGS, H_ABOUT };
/* what a name is being typed for */
enum { N_NEW, N_NEW_ADD, N_RENAME, N_SEARCH };

typedef struct {
    int kind, arg, sel, n, acc, had_card;
    int tk, cnt, from_np;       /* options: what they're for; delete: how many; opened over Now Playing */
    int pl, pi, uq;             /* options: the playlist and place in it, or the place in Up Next, it's for */
    uint32_t key[2];            /* the artist or album shown, by name, to find again after a delete */
    int16_t ids[MAXIDS];
    const char *title;
    uint32_t sel_t;
    spring_t scroll, pill, pillh, pos, knob[MAXSET];
} view_t;

static view_t vs[MAXV];
static int depth, popping;
static spring_t tr;                         /* 0..256: push/pop progress */

static struct {
    uint32_t now, last;
    int acc_ms, clock_h, clock_m, batt, charging, hold;
    int wlast, wpend, wkeys, lifted, vel, clicked;
    int buttons;                 /* held down now */
    uint32_t btn_t;              /* last pressed or let go */
    int click_sound, reduce, accent_mode;
    uint32_t acc_from, acc_to, acc_t, accent;
    uint32_t glow_from, glow_to, glow_t, glow;
    /* now playing */
    spring_t np, volbar, scrubv;
    int np_open, np_acc, scrub, scrub_moved, bd_album;
    uint32_t np_t, scrub_ms, scrub_t, vol_t, track_t, bd_t, song;
    int hold_btn, seeking;       /* ⏮/⏭ held in Now Playing */
    uint32_t hold_t0, seek_ms;
    int play_down, play_long;    /* ⏯: a tap plays and pauses, a hold brings up the options */
    uint32_t play_t0, click2_t;  /* the hold's second click, due then */
    int autostart;               /* ORBIT opens at power-on: 1, 0, or -1 where it can't */
    int eq, speaker, crossfade, soundcheck;   /* as the platform last said */
    char name[32];               /* a playlist's name, being typed */
    char name_hint[32];          /* ... and what it'll be if nothing is */
    int name_sel;                /* the name shown is selected: typing replaces it */
    /* overlays */
    spring_t toast;
    char toast_msg[40];
    int toast_icon, toast_n;
    uint32_t toast_t, letter_t, hold_t;
    int drew;                        /* the last frame changed fb */
    char letter[2];
} S;

static int16_t bd_grid[ART_GRID];
#ifndef ORBIT_LOWMEM
static uint16_t bd_new[LCD_W * LCD_H], bd_old[LCD_W * LCD_H];   /* for crossfading covers */
#endif
static int32_t accent_cache[ORBIT_MAX_ALBUMS];
static int all_by_title[ORBIT_MAX_TRACKS];
static int n_titles;
/* songs picked to delete: the extra copies Remove Duplicates found, or a
 * song or album from the options. A bit per song, kept in title order. */
static uint8_t picked[(ORBIT_MAX_TRACKS + 7) / 8];
static int n_picked, n_dupe_songs;
static int scratch[512];                    /* an album's or artist's songs, to queue */
static int idtmp[MAXIDS];                   /* a view's ids, for the calls that take ints */
static char query[32];                      /* what was searched for */
/* a song's words, laid out in lines; timed lines have the ms they're sung at */
#define LYR_MAX 320
static char lyr_buf[4096];
static const char *lyr_line[LYR_MAX];
static int32_t lyr_ms[LYR_MAX], lyr_cur = -2;
static int lyr_n, lyr_used, lyr_synced;

/* ---------------------------------------------------------------- helpers */

static void set(spring_t *s, int32_t target)
{
    s->target = target;
    if (S.reduce) spring_snap(s, target);
}

static char *cat(char *d, const char *s) { while (*s) *d++ = *s++; *d = 0; return d; }
/* names from the library can be long; no more of one than could be seen */
#define NAMEMAX 60
static char *catn(char *d, const char *s) { int n = NAMEMAX; while (*s && n-- > 0) *d++ = *s++; *d = 0; return d; }

static char *num(char *d, int v)
{
    char t[12]; int n = 0;
    if (v < 0) { *d++ = '-'; v = -v; }
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) *d++ = t[--n];
    *d = 0;
    return d;
}

static char *mmss(char *d, uint32_t ms)
{
    int s = (int)(ms / 1000);
    d = num(d, s / 60); *d++ = ':';
    *d++ = (char)('0' + (s % 60) / 10); *d++ = (char)('0' + s % 10); *d = 0;
    return d;
}

/* w * part / whole without 64-bit division (the ARM940T has no divider at all;
 * a 64-bit software divide per frame is a waste). Exact to 1/256 s. */
static int frac(int w, uint32_t part, uint32_t whole)
{
    if (!whole) return 0;
    if (part > whole) part = whole;
    return (int)((part >> 8) * (uint32_t)w / ((whole >> 8) | 1));
}

static int text_right(const font_t *f, int xr, int y, const char *s, uint32_t c, int a)
{
    int w = text_w(f, s);
    text(f, xr - w, y, s, c, a);
    return w;
}

static void text_center(const font_t *f, int cx, int y, const char *s, int maxw, uint32_t c, int a)
{
    int w = MIN(text_w(f, s), maxw);
    text_fit(f, cx - w / 2, y, s, maxw, c, a);
}

/* Long titles on the selected row glide sideways, with soft edges instead of
 * a hard clip, after a beat so you can read the start first. */
static void marquee(const font_t *f, int x, int y, int w, const char *s, uint32_t c, int a, uint32_t t0)
{
    int tw = text_w(f, s);
    if (tw <= w) { text(f, x, y, s, c, a); return; }
    int gap = 30, period = tw + gap, speed = 26;
    int el = (int)(S.now - t0) - 1000;
    int cycle = period * 1000 / speed + 1600;
    int off = el <= 0 ? 0 : MIN(period, (el % cycle) * speed / 1000);
    if (off >= period) off = 0;
    gfx_push();
    gfx_clip(x, y - f->asc - 1, w, f->asc + f->desc + 3);
    gfx_fade_x(off > 0 ? x : x - 12, x + w, 10);
    text(f, x - off, y, s, c, a);
    text(f, x - off + period, y, s, c, a);
    gfx_pop();
}

static int32_t album_accent(int al)
{
    if (al < 0) return DEFAULT_ACCENT;
    if (al < ORBIT_MAX_ALBUMS) {
        if (!accent_cache[al]) accent_cache[al] = (int32_t)art_accent(al, DEFAULT_ACCENT) | (int32_t)0x1000000;
        return accent_cache[al] & 0xFFFFFF;
    }
    return (int32_t)art_accent(al, DEFAULT_ACCENT);
}

static const uint32_t presets[] = { 0, RGB(58, 122, 255), RGB(255, 74, 120), RGB(92, 196, 70), RGB(240, 150, 40), RGB(140, 96, 255) };
static const char *preset_names[] = { "Dynamic", "Ocean", "Rose", "Lime", "Amber", "Violet" };
static const char *repeat_names[] = { "Off", "All", "One" };
static const char *setting_names[] = { "Shuffle", "Repeat", "Crossfade", "Sound Check", "EQ", "Gramophone mode",
                                       "Appearance", "Accent", "Wheel clicks", "Reduce motion", "Open at power-on",
                                       "Remove duplicates" };
static const char *speaker_names[] = { "Off", "Auto", "On" };
static const char *opt_names[] = { "Play Next", "Add to Up Next", "Add to Playlist…", "Shuffle",
                                   "Up Next", "Go to Album", "Go to Artist", "Remove from Playlist",
                                   "Remove from Up Next", "Clear Up Next", "Rename…", "Delete Song…",
                                   "Sleep Timer", "Switch Off", "Rate Song…", "Lyrics" };

static void toast(int ic, const char *msg)
{
    char *d = S.toast_msg; int n = 0;
    while (*msg && n < 38) { *d++ = *msg++; n++; }
    *d = 0;
    S.toast_icon = ic; S.toast_t = S.now; S.toast_n++;
    set(&S.toast, Q8(256));
}

/* ---------------------------------------------------------------- list geometry */

static const struct { const char *label; int icon; uint32_t tile; } home_items[] = {
    { "Playlists", I_PLAYLIST, RGB(236, 64, 170) },
    { "Artists", I_ARTIST, RGB(255, 78, 102) },
    { "Albums", I_ALBUM, RGB(255, 146, 38) },
    { "Songs", I_SONG, RGB(46, 196, 104) },
    { "Genres", I_GENRE, RGB(0, 168, 176) },
    { "Composers", I_COMPOSER, RGB(196, 120, 64) },
    { "Audiobooks", I_BOOK, RGB(232, 108, 44) },
    { "Movies", I_FILM, RGB(214, 52, 68) },
    { "Search", I_SEARCH, RGB(232, 176, 0) },
    { "Shuffle All", I_SHUFFLE, RGB(102, 90, 238) },
    { "Shuffle Albums", I_SHUFFLE, RGB(168, 84, 228) },
    { "Settings", I_SETTINGS, RGB(120, 124, 138) },
    { "About", I_INFO, RGB(38, 138, 255) },
};
#define HOME_N 13
#define CARD_H 44

static int has_card(const view_t *v) { return v->kind == V_HOME && v->had_card; }
static int header_h(const view_t *v)
{
    switch (v->kind) {
    case V_TRACKS:  return 62;
    case V_OPTIONS: return v->tk != T_NONE ? 48 : 28;
    case V_CONFIRM: return 64;
    case V_EQ:      return 56;
    case V_SLEEP: case V_RATE: case V_DUPES: case V_PLAYLIST: case V_UPNEXT: case V_RESULTS: case V_LYRICS: return 42;
    }
    return 28;
}
static int row_h(const view_t *v)
{
    switch (v->kind) {
    case V_SONGS: case V_DUPES: case V_PLAYLISTS: case V_PLAYLIST: case V_UPNEXT: case V_RESULTS: return 28;
    case V_LYRICS: return 15;
    }
    return 22;
}
/* the albums carousel: every album, or an artist's */
static int album_at(const view_t *v, int i) { return v->arg < 0 ? i : v->ids[i]; }
static int is_sheet(int kind) { return kind >= V_OPTIONS; }
static int row_hh(const view_t *v, int i) { return has_card(v) && i == 0 ? CARD_H : row_h(v); }
static int row_top(const view_t *v, int i)
{
    int h = header_h(v);
    if (has_card(v) && i > 0) return h + CARD_H + 4 + (i - 1) * row_h(v);
    return h + i * row_h(v);
}
static int total_h(const view_t *v) { return v->n ? row_top(v, v->n - 1) + row_hh(v, v->n - 1) + 8 : 0; }

static int setting_on(int code);
static void film_open(int i);

static void retarget(view_t *v)
{
    if (v->kind == V_ALBUMS || v->kind == V_NAME) { set(&v->pos, v->sel << 8); return; }
    if (v->kind == V_LYRICS) {                      /* the line at the wheel, in the middle */
        int vis = LCD_H - SB_H, t = row_top(v, v->sel) + row_h(v) / 2 - vis / 2;
        set(&v->scroll, Q8(CLAMP(t, 0, MAX(0, total_h(v) - vis))));
        return;
    }
    if (v->kind == V_SETTINGS)
        for (int i = 0; i < v->n; i++) set(&v->knob[i], setting_on(v->ids[i]) ? Q8(256) : 0);
    /* a pinned header (the EQ's curve) stays put over the rows */
    int pin = v->kind == V_EQ ? header_h(v) : 0;
    int vis = LCD_H - SB_H, top = row_top(v, v->sel), h = row_hh(v, v->sel);
    int t = v->scroll.target >> 8, margin = MIN(row_h(v), (vis - pin - h) / 2);
    if (v->sel == 0) t = 0;
    else {
        if (top - margin - pin < t) t = top - margin - pin;
        if (top + h + margin > t + vis) t = top + h + margin - vis;
    }
    t = CLAMP(t, 0, MAX(0, total_h(v) - vis));
    set(&v->scroll, Q8(t));
    set(&v->pill, Q8(top));
    set(&v->pillh, Q8(h));
}

/* ---------------------------------------------------------------- navigation */

static view_t *top(void) { return &vs[depth - 1]; }

static void finish_pop(void)
{
    if (!popping) return;
    depth--; popping = 0;
    spring_snap(&tr, Q8(256));
}

static uint32_t name_key(const char *a, const char *b)
{
    uint32_t h = 2166136261u;
    for (; *a; a++) h = (h ^ (unsigned char)*a) * 16777619u;
    h = (h ^ 0x1f) * 16777619u;
    for (; b && *b; b++) h = (h ^ (unsigned char)*b) * 16777619u;
    return h;
}

static int setting_on(int code)
{
    switch (code) {
    case S_SHUFFLE:   return player_shuffle();
    case S_CLICKS:    return S.click_sound;
    case S_REDUCE:    return S.reduce;
    case S_AUTOSTART: return S.autostart > 0;
    case S_CROSSFADE: return S.crossfade > 0;
    case S_SOUNDCHECK: return S.soundcheck > 0;
    }
    return 0;
}

/* ---- the songs picked to delete */
static int pk_i = -1, pk_k;             /* the pk_i-th picked song is all_by_title[pk_k] */
static int pick_get(int t) { return t >= 0 && t < ORBIT_MAX_TRACKS && (picked[t >> 3] >> (t & 7) & 1); }
static void pick_clear(void) { for (unsigned i = 0; i < sizeof picked; i++) picked[i] = 0; n_picked = 0; pk_i = -1; }
static void pick(int t)
{
    if (t < 0 || t >= ORBIT_MAX_TRACKS || pick_get(t)) return;
    picked[t >> 3] |= (uint8_t)(1 << (t & 7));
    n_picked++; pk_i = -1;
}
/* the i-th picked song in title order; rows ask in order, so carry on from the last */
static int picked_at(int i)
{
    if (i < 0 || i >= n_picked) return -1;
    int j = 0, k = 0;
    if (pk_i >= 0 && pk_i <= i) { j = pk_i; k = pk_k; }
    else while (k < n_titles && !pick_get(all_by_title[k])) k++;
    while (j < i && k < n_titles) { k++; while (k < n_titles && !pick_get(all_by_title[k])) k++; j++; }
    if (k >= n_titles) return -1;
    pk_i = i; pk_k = k;
    return all_by_title[k];
}

/* ---- the views */
static int opt_tk, opt_np, opt_pk, opt_pa;     /* for the options being opened */
static int opt_pl = -1, opt_pi, opt_uq = -1;   /* ... a song in a playlist, or in Up Next */

/* a queue to show in Up Next: something playing, or paused */
/* Playlists by handle: ORBIT's smart ones are -1..-SMART_N, the library's
 * 0 up; in the Playlists list, New Playlist, then the smart ones, then the
 * rest */
/* A genre's, composer's or audiobook's songs are shown the same way, as
 * handles from -1000 down. An audiobook is an album with songs iTunes marks
 * as audiobooks: its chapters. */
#define CAT_BOOK 2
#define CAT_H(kind, i) (-1000 - ((i) * 3 + (kind)))
static int is_cat(int h) { return h <= -1000; }
static int is_smart(int h) { return h < 0 && h > -1000; }
static int cat_kind(int h) { return (-1000 - h) % 3; }
static int cat_i(int h) { return (-1000 - h) / 3; }
static int16_t books[ORBIT_MAX_ALBUMS]; static int n_books = -1;   /* albums that are audiobooks; found when first asked */
static int book_songs[512];
static int cats_n(int kind)
{
    if (kind != CAT_BOOK) return lib_cats(kind);
    if (n_books < 0) {
        n_books = 0;
        for (int al = 0; al < lib_albums() && n_books < ORBIT_MAX_ALBUMS; al++) {
            int k = lib_album_tracks(al, book_songs, 512), b = 0;
            for (int j = 0; j < k && !b; j++) b = lib_track_book(book_songs[j]);
            if (b) books[n_books++] = (int16_t)al;
        }
    }
    return n_books;
}
static const char *cat_name(int kind, int i) { return kind == CAT_BOOK ? lib_album(books[i]) : lib_cat(kind, i); }
static const int *cat_songs(int kind, int i, int *n)
{
    if (kind != CAT_BOOK) return lib_cat_songs(kind, i, n);
    int k = lib_album_tracks(books[i], book_songs, 512), m = 0;
    for (int j = 0; j < k; j++) if (lib_track_book(book_songs[j])) book_songs[m++] = book_songs[j];
    *n = m;
    return book_songs;
}
static const char *pl_name(int h)
{
    return is_cat(h) ? cat_name(cat_kind(h), cat_i(h)) : h < 0 ? smart_name(-1 - h) : lib_playlist(h);
}
static int pl_own(int h) { return h >= 0 && lib_playlist_own(h); }
static const int *pl_songs(int h, int *n)
{
    if (is_cat(h)) return cat_songs(cat_kind(h), cat_i(h), n);
    return h < 0 ? smart_songs(-1 - h, n) : lib_playlist_songs(h, n);
}
static int pl_size(int h) { int n = 0; if (h < 0) pl_songs(h, &n); else n = lib_playlist_size(h); return n; }
static const char *pl_tag(int h) { return is_cat(h) ? "c" : pl_own(h) ? "1" : "0"; }
static uint32_t pl_tile(int h)
{
    if (is_cat(h)) return home_items[H_GENRES + cat_kind(h)].tile;
    return h < 0 ? RGB(150, 90, 240) : pl_own(h) ? RGB(236, 64, 170) : RGB(70, 128, 236);
}
static int pl_icon(int h) { return is_cat(h) ? home_items[H_GENRES + cat_kind(h)].icon : h < 0 ? I_STAR : I_PLAYLIST; }
static char *pl_what(char *d, int h)
{
    if (is_cat(h)) return cat(d, cat_kind(h) == CAT_BOOK ? " · audiobook" : cat_kind(h) ? " · composer" : " · genre");
    if (h < 0) return cat(d, " · smart");
    return pl_own(h) ? d : cat(d, " · from iTunes");
}
static int pl_at(int row) { return row <= SMART_N ? -row : row - 1 - SMART_N; }
static int pl_row(int h) { return h < 0 ? -h : h + 1 + SMART_N; }

static int has_queue(void) { int st = player_state(); return st == PS_PLAYING || st == PS_PAUSED; }

static void fill_options(view_t *v)
{
    int tk = v->tk = opt_tk, t = v->arg, n = 0;
    int al = tk == T_SONG ? lib_track_album(t) : tk == T_ALBUM ? t : -1;
    v->from_np = opt_np; v->pl = opt_pl; v->pi = opt_pi; v->uq = opt_uq;
    if (opt_np && has_queue()) v->ids[n++] = O_QUEUE;
    if (v->uq >= 0) { v->ids[n++] = O_UQ_REMOVE; v->ids[n++] = O_UQ_CLEAR; }
    if (tk == T_PLAYLIST) v->ids[n++] = O_SHUFFLE_PL;
    if (tk != T_NONE && v->uq < 0) { v->ids[n++] = O_PLAY_NEXT; v->ids[n++] = O_UP_NEXT; }
    if (tk != T_NONE && tk != T_PLAYLIST) v->ids[n++] = O_ADD_PL;
    if (tk == T_SONG && plat_lyrics(t)) v->ids[n++] = O_LYRICS;
    if (tk == T_SONG && lib_track_stars(t) >= 0) v->ids[n++] = O_RATE;
    if (tk == T_SONG && !(opt_pk == V_TRACKS && opt_pa == al)) v->ids[n++] = O_GO_ALBUM;
    if (al >= 0 && !(opt_pk == V_ALBUMS && opt_pa >= 0 && opt_pa == lib_album_artist(al))) v->ids[n++] = O_GO_ARTIST;
    if (tk == T_SONG && v->pl >= 0 && pl_own(v->pl)) v->ids[n++] = O_PL_REMOVE;
    if (!opt_np && has_queue() && v->uq < 0 && opt_pk != V_UPNEXT) v->ids[n++] = O_QUEUE;
    if (tk == T_PLAYLIST && pl_own(t)) v->ids[n++] = O_RENAME;
    if (tk == T_SONG || tk == T_ALBUM || (tk == T_PLAYLIST && pl_own(t))) v->ids[n++] = O_DELETE;
    v->ids[n++] = O_SLEEP;
    v->ids[n++] = O_OFF;
    v->n = n;
    v->title = "Options";
}

/* the characters a playlist's name is typed with: Done, then these */
static const char ring[] = "\1ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789&-'";
#define RING_N ((int)sizeof ring - 1)

/* a name for a new playlist nobody has taken: the one asked for, or
 * Playlist 1, 2, ... */
static int same_name(const char *a, const char *b)
{
    for (;; a++, b++) {
        int p = *a >= 'a' && *a <= 'z' ? *a - 32 : *a, q = *b >= 'a' && *b <= 'z' ? *b - 32 : *b;
        if (p != q) return 0;
        if (!p) return 1;
    }
}
static int name_taken(const char *name)
{
    for (int p = 0; p < lib_playlists(); p++) if (same_name(pl_name(p), name)) return 1;
    return 0;
}

static int put_ids(view_t *v, int n)
{
    for (int i = 0; i < n; i++) v->ids[i] = (int16_t)idtmp[i];
    return n;
}
static const int *get_ids(const view_t *v)
{
    for (int i = 0; i < v->n; i++) idtmp[i] = v->ids[i];
    return idtmp;
}

static int up(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
static int alnum(int c) { c = up(c); return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80; }
/* q at the start of a word of s, in any case: "ra" finds Neon Rain */
static int word_match(const char *s, const char *q)
{
    if (!s || !*q) return 0;
    for (const unsigned char *w = (const unsigned char *)s; *w; w++) {
        if (w != (const unsigned char *)s && alnum(w[-1])) continue;
        const unsigned char *a = w, *b = (const unsigned char *)q;
        while (*b && *a && up(*a) == up(*b)) a++, b++;
        if (!*b) return 1;
    }
    return 0;
}
/* how many things a search finds, while it's typed */
static int search_count(const char *q)
{
    static char last[32];
    static int cnt;
    if (same_name(last, q) && last[0]) return cnt;
    int i = 0;
    for (; q[i] && i < 31; i++) last[i] = q[i];
    last[i] = 0;
    cnt = 0;
    for (int a = 0; a < lib_artists(); a++) cnt += word_match(lib_artist(a), q);
    for (int al = 0; al < lib_albums(); al++) cnt += word_match(lib_album(al), q);
    for (int t = 0; t < n_titles; t++) cnt += word_match(lib_track(all_by_title[t]), q);
    return cnt;
}

static void lyr_add(const char *p, int len, int32_t ms)
{
    if (lyr_n >= LYR_MAX || lyr_used + len + 1 > (int)sizeof lyr_buf) return;
    char *d = lyr_buf + lyr_used;
    for (int i = 0; i < len; i++) d[i] = p[i];
    d[len] = 0;
    lyr_line[lyr_n] = d; lyr_ms[lyr_n++] = ms; lyr_used += len + 1;
}

/* a line of words, wrapped to the screen: its lines share its time */
static void lyr_wrap(const char *p, const char *end, int32_t ms)
{
    char tmp[128];
    while (p < end && *p == ' ') p++;
    while (p < end) {
        const char *last = 0, *q = p;               /* p..last fits */
        for (;;) {
            const char *w = q;
            while (w < end && *w != ' ') w++;       /* through the next word */
            int len = (int)(w - p);
            if (len >= (int)sizeof tmp) { if (!last) last = p + sizeof tmp - 1; break; }
            for (int i = 0; i < len; i++) tmp[i] = p[i];
            tmp[len] = 0;
            if (last && text_w(&f_body, tmp) > LCD_W - 24) break;
            last = w;
            q = w;
            while (q < end && *q == ' ') q++;
            if (q >= end) break;
        }
        lyr_add(p, (int)(last - p), ms);
        p = last;
        while (p < end && *p == ' ') p++;
    }
}

/* The words as they come: plain, or LRC, each line after its time,
 * [mm:ss.xx]. Tags such as [ar:...] are left out. */
static void lyrics_layout(const char *s)
{
    int blank = 1;
    lyr_n = lyr_used = lyr_synced = 0; lyr_cur = -2;
    while (s && *s && lyr_n < LYR_MAX) {
        const char *p = s, *e = s;
        while (*e && *e != '\n') e++;
        s = *e ? e + 1 : e;
        while (e > p && (e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) e--;
        int32_t ms = -1;
        int tag = 0;
        while (p < e && *p == '[') {
            const char *q = p + 1;
            int m = 0, sec = 0, fr = 0, k = 0, digits = 0;
            while (q < e && *q >= '0' && *q <= '9') { m = m * 10 + *q++ - '0'; digits = 1; }
            if (!digits || q >= e || *q != ':') { tag = 1; break; }
            q++;
            while (q < e && *q >= '0' && *q <= '9') sec = sec * 10 + *q++ - '0';
            if (q < e && (*q == '.' || *q == ':')) for (q++; q < e && *q >= '0' && *q <= '9'; q++) if (k < 3) { fr = fr * 10 + *q - '0'; k++; }
            while (k < 3) { fr *= 10; k++; }
            if (ms < 0) ms = (m * 60 + sec) * 1000 + fr;
            while (q < e && *q != ']') q++;
            p = q < e ? q + 1 : e;
        }
        if (tag) continue;
        if (ms >= 0) lyr_synced = 1;
        while (p < e && (*p == ' ' || *p == '\t')) p++;
        if (p == e) { if (!blank) lyr_add("", 0, ms); blank = 1; continue; }
        blank = 0;
        lyr_wrap(p, e, ms);
    }
    while (lyr_n && !lyr_line[lyr_n - 1][0]) lyr_n--;
}

static void fill_view(view_t *v)
{
    static const int sleep_min[] = { 0, 15, 30, 45, 60, 90, 120 };
    int arg = v->arg, n = 0;
    switch (v->kind) {
    case V_HOME:     v->had_card = player_state() != PS_NONE; v->n = HOME_N + v->had_card; v->title = "Orbit"; break;
    case V_ARTISTS:  v->n = lib_artists(); v->title = "Artists"; break;
    case V_ALBUMS:
        if (arg < 0) { v->n = lib_albums(); v->title = "Albums"; }
        else {
            v->n = put_ids(v, lib_artist_albums(arg, idtmp, MAXIDS)); v->title = lib_artist(arg);
            v->key[0] = name_key(lib_artist(arg), 0);
        }
        break;
    case V_CATS:     v->n = cats_n(arg); v->title = home_items[H_GENRES + arg].label; break;
    case V_MOVIES:   v->n = plat_movies(); v->title = "Movies"; break;
    case V_RESULTS: {
        for (int a = 0; a < lib_artists() && n < MAXIDS; a++) if (word_match(lib_artist(a), query)) v->ids[n++] = (int16_t)a;
        v->cnt = n;
        for (int al = 0; al < lib_albums() && n < MAXIDS; al++) if (word_match(lib_album(al), query)) v->ids[n++] = (int16_t)al;
        v->pi = n - v->cnt;
        for (int i = 0; i < n_titles && n < MAXIDS; i++)
            if (word_match(lib_track(all_by_title[i]), query)) v->ids[n++] = (int16_t)all_by_title[i];
        v->n = n; v->title = "Search";
        break;
    }
    case V_LYRICS:   lyrics_layout(plat_lyrics(arg)); v->n = lyr_n; v->cnt = lyr_synced; v->title = "Lyrics"; break;
    case V_TRACKS:
        v->n = put_ids(v, lib_album_tracks(arg, idtmp, MAXIDS)); v->title = lib_album(arg);
        v->key[0] = name_key(lib_album(arg), lib_artist(lib_album_artist(arg)));
        break;
    case V_SONGS:    v->n = n_titles; v->title = "Songs"; break;
    case V_PLAYLISTS:
        for (int k = 0; k < SMART_N; k++) smart_snap(k);
        v->n = 1 + SMART_N + lib_playlists(); v->title = "Playlists"; break;
    case V_PLAYLIST: {
        if (is_smart(arg)) smart_snap(-1 - arg);
        const int *ids = pl_songs(arg, &n);
        uint32_t ms = 0;
        for (int i = 0; i < n; i++) ms += lib_track_ms(ids[i]);
        v->n = n; v->cnt = (int)((ms + 30000) / 60000);
        v->title = pl_name(arg);
        v->key[0] = name_key(v->title, pl_tag(arg));
        break;
    }
    case V_ADDTO:
        v->ids[n++] = -1;                           /* New Playlist */
        for (int p = 0; p < lib_playlists() && n < MAXIDS; p++) if (pl_own(p)) v->ids[n++] = (int16_t)p;
        v->n = n; v->title = "Add to Playlist";
        break;
    case V_UPNEXT:   v->cnt = player_upnext_count(); v->n = MAX(0, v->cnt); v->title = "Up Next"; break;
    case V_EQ:       S.eq = plat_eq(-1); v->n = 1 + EQ_PRESETS; v->title = "EQ"; break;
    case V_NAME:     v->n = RING_N; if (!v->title) v->title = "New Playlist"; break;
    case V_SETTINGS:
        v->ids[n++] = S_SHUFFLE; v->ids[n++] = S_REPEAT;
        if (S.crossfade >= 0) v->ids[n++] = S_CROSSFADE;
        if (S.soundcheck >= 0) v->ids[n++] = S_SOUNDCHECK;
        v->ids[n++] = S_EQ;
        if (S.speaker >= 0) v->ids[n++] = S_SPEAKER;
        v->ids[n++] = S_LIGHT; v->ids[n++] = S_ACCENT; v->ids[n++] = S_CLICKS; v->ids[n++] = S_REDUCE;
        if (S.autostart >= 0) v->ids[n++] = S_AUTOSTART;
        v->ids[n++] = S_DUPES;
        v->n = n; v->title = "Settings";
        break;
    case V_ABOUT:    v->n = 8; v->title = "About"; break;
    case V_OPTIONS:  fill_options(v); break;
    case V_RATE:     for (; n < 6; n++) v->ids[n] = (int16_t)(5 - n);
                     v->n = n; v->title = "Rate Song"; break;
    case V_SLEEP:    for (; n < 7; n++) v->ids[n] = (int16_t)sleep_min[n];
                     v->n = n; v->title = "Sleep Timer"; break;
    case V_CONFIRM:  v->n = 2; v->title = "Delete"; break;
    case V_DUPES:    v->n = 1 + n_picked; v->title = "Duplicates"; break;
    }
}

static void push(int kind, int arg)
{
    finish_pop();
    if (depth >= MAXV) return;
    view_t *v = &vs[depth++];
    *v = (view_t){ 0 };
    v->kind = kind; v->arg = arg; v->sel_t = S.now;
    fill_view(v);
    spring_init(&v->scroll, 0, SPR_SNAPPY);
    spring_init(&v->pill, Q8(row_top(v, 0)), SPR_PILL);
    spring_init(&v->pillh, Q8(row_hh(v, 0)), SPR_PILL);
    spring_init(&v->pos, 0, SPR_SNAPPY);
    for (int i = 0; i < MAXSET; i++)
        spring_init(&v->knob[i], kind == V_SETTINGS && i < v->n && setting_on(v->ids[i]) ? Q8(256) : 0, SPR_TOGGLE);
    if (kind == V_ALBUMS && v->n) { S.glow_from = S.glow_to = S.glow = album_accent(album_at(v, 0)); }
    if (depth > 1) { spring_init(&tr, 0, SPR_SHEET); set(&tr, Q8(256)); }
}

/* put the selection on row i, there already rather than gliding */
static void select_row(view_t *v, int i)
{
    v->sel = CLAMP(i, 0, MAX(0, v->n - 1));
    retarget(v);
    spring_snap(&v->scroll, v->scroll.target); spring_snap(&v->pill, v->pill.target);
    spring_snap(&v->pillh, v->pillh.target); spring_snap(&v->pos, v->pos.target);
}

static void bump(view_t *v, int dir)
{
    if (S.reduce) return;
    if (v->kind == V_ALBUMS || v->kind == V_NAME) { v->pos.v += dir * 1400; return; }
    v->scroll.v += dir * Q8(110);
    v->pill.v += dir * Q8(60);
}

static void pop(void)
{
    finish_pop();
    if (depth <= 1) { bump(&vs[0], -1); return; }
    popping = 1;
    set(&tr, 0);
}

/* Opened the moment music is asked for, before the player has it going:
 * if nothing has started within a couple of seconds it closes again. */
static void open_np(void)
{
    S.np_open = 1; S.np_t = S.now;
    set(&S.np, Q8(256));
}

static void close_np(void)
{
    S.np_open = 0; S.scrub = 0; S.seeking = 0; S.hold_btn = 0;
    set(&S.np, 0); set(&S.scrubv, 0);
}

/* MENU, or ⏮ in a list: back a level. Options brought up over Now Playing
 * go back to it. */
static void back(void)
{
    finish_pop();
    int reopen = (top()->kind == V_OPTIONS || top()->kind == V_LYRICS) && top()->from_np;
    pop();
    if (reopen) open_np();
}

/* Done with the options and whatever was opened from them: the top one
 * slides away to where they were brought up (or Now Playing). */
static void close_sheets(void)
{
    finish_pop();
    int k = depth - 1;
    while (k > 1 && is_sheet(vs[k - 1].kind)) k--;
    int np = vs[k].kind == V_OPTIONS && vs[k].from_np;
    if (k < depth - 1) { vs[k] = vs[depth - 1]; depth = k + 1; }
    pop();
    if (np) open_np();
}

/* ... or gone at once, for somewhere else to slide in */
static void drop_sheets(void)
{
    finish_pop();
    while (depth > 1 && is_sheet(top()->kind)) depth--;
    spring_snap(&tr, Q8(256));
    if (depth > MAXV - 3) depth = 1;            /* room for the next options */
}

/* PLAY: pause and carry on; with nothing playing, pick up where the music
 * stopped, or failing that play everything */
static void play_pressed(void)
{
    int st = player_state();
    if (st == PS_PLAYING || st == PS_PAUSED) { player_toggle(); return; }
    if (st == PS_RESUME && player_resume()) { open_np(); return; }
    if (n_titles) { player_play(all_by_title, n_titles, -1); open_np(); }
}

static void play_all(int first)
{
    if (n_titles) player_play(all_by_title, n_titles, first);
}

/* Hold ⏯: the options for what's selected (or playing), or just the
 * ones for the iPod itself */
static int pl_song(view_t *v, int i);
static void open_options(void)
{
    finish_pop();
    view_t *v = top();
    if (v->kind == V_OPTIONS || v->kind == V_SLEEP || v->kind == V_RATE || v->kind == V_CONFIRM || v->kind == V_ADDTO ||
        v->kind == V_NAME || depth >= MAXV) return;
    opt_tk = T_NONE; opt_np = S.np_open; opt_pk = v->kind; opt_pa = v->arg;
    opt_pl = -1; opt_pi = 0; opt_uq = -1;
    int arg = -1;
    if (opt_np || (has_card(v) && v->sel == 0)) {
        arg = player_track();
        if (arg >= 0) opt_tk = T_SONG;
    } else if (v->n > 0) switch (v->kind) {
        case V_ARTISTS: opt_tk = T_ARTIST; arg = v->sel; break;
        case V_ALBUMS:  opt_tk = T_ALBUM; arg = album_at(v, v->sel); break;
        case V_TRACKS:  opt_tk = T_SONG; arg = v->ids[v->sel]; break;
        case V_CATS:    opt_tk = T_PLAYLIST; arg = CAT_H(v->arg, v->sel); break;
        case V_LYRICS:  opt_tk = T_SONG; arg = v->arg; break;
        case V_RESULTS:
            opt_tk = v->sel < v->cnt ? T_ARTIST : v->sel < v->cnt + v->pi ? T_ALBUM : T_SONG;
            arg = v->ids[v->sel];
            break;
        case V_SONGS:   opt_tk = T_SONG; arg = all_by_title[v->sel]; break;
        case V_PLAYLISTS: if (v->sel > 0) { opt_tk = T_PLAYLIST; arg = pl_at(v->sel); } break;
        case V_PLAYLIST: opt_tk = T_SONG; arg = pl_song(v, v->sel); opt_pl = v->arg; opt_pi = v->sel; break;
        case V_UPNEXT: {
            const char *nm;
            arg = player_upnext(v->sel, &nm);
            opt_tk = arg >= 0 ? T_SONG : T_NONE; opt_uq = v->sel;
            break;
        }
    }
    if (opt_np) { opt_pk = -1; close_np(); }
    push(V_OPTIONS, arg);
    S.clicked = 1; S.click2_t = S.now + 70;     /* a double click: the hold took */
}

/* a song, an album's songs, an artist's or a playlist's, in order */
static const int *songs_of(int tk, int arg, int *n)
{
    *n = 0;
    if (tk == T_PLAYLIST) return pl_songs(arg, n);
    if (tk == T_SONG) { scratch[0] = arg; *n = 1; }
    else if (tk == T_ALBUM) *n = lib_album_tracks(arg, scratch, 512);
    else if (tk == T_ARTIST) {
        int na = lib_artist_albums(arg, idtmp, MAXIDS);
        for (int i = 0; i < na && *n < 512; i++) *n += lib_album_tracks(idtmp[i], scratch + *n, 512 - *n);
    }
    return scratch;
}

/* a playlist's i-th song, asked for fresh (it can change underneath) */
static int pl_song(view_t *v, int i)
{
    int n;
    const int *ids = pl_songs(v->arg, &n);
    return i >= 0 && i < n ? ids[i] : -1;
}

static void sort_titles(void);
static int cmp_title(int a, int b);

/* After a delete every id is new (or after a playlist is made, renamed or
 * deleted, every playlist's): find each screen's artist, album or playlist
 * again by name and refresh its rows; any that's gone closes, with those
 * above. Sheets stay as they are, but for the lists of Up Next and the
 * playlists to add to. */
static void relink(void)
{
    for (int i = 0; i < depth; i++) {
        view_t *v = &vs[i];
        int ok = 1;
        if (is_sheet(v->kind) && v->kind != V_UPNEXT && v->kind != V_ADDTO) continue;
        if (v->kind == V_ALBUMS && v->arg >= 0) {
            ok = 0;
            for (int a = 0; a < lib_artists() && !ok; a++)
                if (name_key(lib_artist(a), 0) == v->key[0]) { v->arg = a; ok = 1; }
        } else if (v->kind == V_TRACKS) {
            ok = 0;
            for (int al = 0; al < lib_albums() && !ok; al++)
                if (name_key(lib_album(al), lib_artist(lib_album_artist(al))) == v->key[0]) { v->arg = al; ok = 1; }
        } else if (v->kind == V_PLAYLIST && v->arg >= 0) {
            ok = 0;
            for (int p = 0; p < lib_playlists() && !ok; p++)
                if (name_key(pl_name(p), pl_tag(p)) == v->key[0]) { v->arg = p; ok = 1; }
        } else if (v->kind == V_PLAYLIST && is_cat(v->arg)) {
            int k = cat_kind(v->arg);
            ok = 0;
            for (int c = 0; c < cats_n(k) && !ok; c++)
                if (name_key(cat_name(k, c), "c") == v->key[0]) { v->arg = CAT_H(k, c); ok = 1; }
        }
        if (!ok) { depth = MAX(1, i); break; }
        int sel = v->sel;
        fill_view(v);
        select_row(v, sel);
        v->acc = 0;
    }
    view_t *v = top();
    if (v->kind == V_ALBUMS && v->n) S.glow_from = S.glow_to = S.glow = album_accent(album_at(v, v->sel));
}

static void do_delete(void)
{
    int n = 0;
    for (int i = 0; i < n_titles; i++)              /* the picked songs, to the front */
        if (pick_get(all_by_title[i])) all_by_title[n++] = all_by_title[i];
    int got = lib_delete(all_by_title, n);
    pick_clear();
    sort_titles();
    for (int i = 0; i < ORBIT_MAX_ALBUMS; i++) accent_cache[i] = 0;
    art_forget();
    S.bd_album = -2;
    drop_sheets();
    relink();
    if (got < 0) return;                            /* the platform has said why */
    char m[40], *d = m;
    if (got == 1 && n == 1) cat(m, "Deleted 1 song");
    else {
        d = cat(m, "Deleted "); d = num(d, got);
        if (got < n) { d = cat(d, " of "); d = num(d, n); }  /* the platform couldn't do them all */
        cat(d, n == 1 ? " song" : " songs");
    }
    toast(got < n ? I_INFO : I_CHECK, m);
}

/* Same song: same album, number and title, and about as long. Of each set
 * of copies the best is kept and the rest picked. */
static int dupe_of(int a, int b)
{
    if (lib_track_album(a) != lib_track_album(b) || lib_track_no(a) != lib_track_no(b)) return 0;
    uint32_t x = lib_track_ms(a), y = lib_track_ms(b);
    return (x > y ? x - y : y - x) <= 2000;
}

static void find_dupes(void)
{
    pick_clear();
    n_dupe_songs = 0;
    for (int i = 0; i < n_titles;) {
        int j = i + 1;
        while (j < n_titles && !cmp_title(all_by_title[i], all_by_title[j])) j++;
        for (int k = i; j - i > 1 && j - i <= 256 && k < j; k++) {
            int a = all_by_title[k], copies = 0;
            if (pick_get(a)) continue;
            for (int m = k + 1; m < j; m++) copies += !pick_get(all_by_title[m]) && dupe_of(a, all_by_title[m]);
            if (!copies) continue;
            int best = a, rank = lib_track_rank(a);
            for (int m = k + 1; m < j; m++) {
                int b = all_by_title[m];
                if (pick_get(b) || !dupe_of(a, b)) continue;
                int r = lib_track_rank(b);
                if (r > rank || (r == rank && b < best)) { pick(best); best = b; rank = r; }
                else pick(b);
            }
            n_dupe_songs++;
        }
        i = j;
    }
}

static char *mins(char *d, int secs)
{
    d = num(d, (secs + 59) / 60);
    return cat(d, " min");
}

static void settings_activate(view_t *v)
{
    int code = v->ids[v->sel];
    switch (code) {
    case S_SHUFFLE: player_set_shuffle(!player_shuffle()); break;
    case S_REPEAT:  player_set_repeat((player_repeat() + 1) % 3); break;
    case S_CROSSFADE: {
        int want = S.crossfade <= 0, got = plat_crossfade(want);
        if (got >= 0) S.crossfade = got;
        toast(I_VOLUME, got != want ? "Couldn't change that" : want && !plat_crossfade_live() ? "Heard from the next start"
                       : want ? "Songs fade into each other" : "Crossfade off");
        break;
    }
    case S_SOUNDCHECK: {
        int want = S.soundcheck <= 0, got = plat_soundcheck(want);
        if (got >= 0) S.soundcheck = got;
        toast(I_VOLUME, got != want ? "Couldn't change that" : want ? "Songs play at one volume" : "Sound Check off");
        break;
    }
    case S_LIGHT:   light = !light; plat_save_prefs(orbit_prefs()); break;
    case S_EQ:
        push(V_EQ, 0);
        select_row(top(), MAX(0, S.eq));
        return;
    case S_SPEAKER: {
        int want = (S.speaker + 1) % 3, got = plat_speaker(want);
        if (got >= 0) S.speaker = got;
        toast(I_VOLUME, got != want ? "Couldn't change that" : got == SPK_AUTO ? "Gramophone when headphones are out"
                       : got == SPK_ALWAYS ? "Gramophone mode on" : "Gramophone mode off");
        break;
    }
    case S_ACCENT:  S.accent_mode = (S.accent_mode + 1) % 6; plat_save_prefs(orbit_prefs()); break;
    case S_CLICKS:  S.click_sound = !S.click_sound; plat_save_prefs(orbit_prefs()); break;
    case S_REDUCE:  S.reduce = !S.reduce; plat_save_prefs(orbit_prefs()); break;
    case S_AUTOSTART: {
        int want = S.autostart <= 0, got = plat_autostart(want);
        if (got >= 0) S.autostart = got;
        toast(I_INFO, got != want ? "Couldn't change that" : want ? "Orbit opens at power-on" : "Rockbox menu at power-on");
        break;
    }
    case S_DUPES:
        find_dupes();
        if (!n_picked) toast(I_CHECK, "No duplicates found");
        else push(V_DUPES, 0);
        return;
    }
    set(&v->knob[v->sel], setting_on(code) ? Q8(256) : 0);
}

/* a playlist's name, set to be typed: what there is so far, and what it
 * becomes if nothing is typed */
static void name_start(int purpose, int tk, int arg)
{
    S.name[0] = 0;
    if (purpose == N_SEARCH) {
        cat(S.name_hint, "Artists, albums, songs");
        S.name_sel = 0;
        push(V_NAME, -1);
        top()->cnt = N_SEARCH; top()->title = "Search";
        select_row(top(), 1);
        return;
    }
    if (purpose == N_RENAME) catn(S.name, pl_name(arg));
    S.name_sel = purpose == N_RENAME;
    S.name[sizeof S.name - 1] = 0;
    const char *want = purpose == N_RENAME ? pl_name(arg) : tk == T_ALBUM ? lib_album(arg)
                     : tk == T_ARTIST ? lib_artist(arg) : 0;
    int k = 1;
    if (want && (purpose == N_RENAME || !name_taken(want))) {
        int i = 0;
        for (; want[i] && i < (int)sizeof S.name_hint - 1; i++) S.name_hint[i] = want[i];
        S.name_hint[i] = 0;
    } else
        do { num(cat(S.name_hint, "Playlist "), k++); } while (name_taken(S.name_hint) && k < 1000);
    push(V_NAME, arg);
    view_t *v = top();
    v->cnt = purpose; v->tk = tk;
    v->title = purpose == N_RENAME ? "Rename" : "New Playlist";
    select_row(v, 1);
}

static void added_to(int p, int got, int n)
{
    if (got < 0) return;                            /* the platform has said why */
    char m[40], *d = m;
    if (n == 1) d = cat(m, got ? "Added to " : "Already in ");
    else { d = num(m, got); d = cat(d, got == 1 ? " song added to " : " songs added to "); }
    catn(d, pl_name(p));
    toast(I_PLAYLIST, m);
}

static void lyrics_follow(view_t *v, int now);
static void opt_activate(view_t *v)
{
    int tk = v->tk, arg = v->arg;
    switch (v->ids[v->sel]) {
    case O_PLAY_NEXT:
    case O_UP_NEXT: {
        int next = v->ids[v->sel] == O_PLAY_NEXT, n;
        const int *ids = songs_of(tk, arg, &n);
        int idle = player_state() == PS_NONE || player_state() == PS_RESUME;
        int got = player_insert(ids, n, next);
        close_sheets();
        if (idle) { if (got) open_np(); return; }
        char m[40], *d = m;
        if (got == 1) cat(m, next ? "Playing next" : "Added to Up Next");
        else { d = num(d, got); cat(d, next ? " songs play next" : " songs added"); }
        toast(I_SONG, m);
        return;
    }
    case O_ADD_PL:
        push(V_ADDTO, arg);
        top()->tk = tk;
        return;
    case O_SHUFFLE_PL: {
        int n;
        const int *ids = pl_songs(arg, &n);
        if (!n) { toast(I_INFO, "Nothing in it yet"); return; }
        char m[40]; catn(cat(m, "Shuffling "), pl_name(arg));
        player_play_shuffled(ids, n);
        drop_sheets();
        toast(I_SHUFFLE, m);
        open_np();
        return;
    }
    case O_QUEUE:
        push(V_UPNEXT, 0);
        return;
    case O_PL_REMOVE: {
        char m[40]; catn(cat(m, "Removed from "), pl_name(v->pl));
        int ok = lib_playlist_remove(v->pl, v->pi) >= 0;
        back();
        relink();
        if (ok) toast(I_PLAYLIST, m);
        return;
    }
    case O_UQ_REMOVE: {
        int ok = player_upnext_remove(v->uq) >= 0;
        back();
        relink();
        if (ok) toast(I_SONG, "Removed from Up Next");
        return;
    }
    case O_UQ_CLEAR: {
        int ok = player_upnext_clear() >= 0;
        close_sheets();
        relink();
        if (ok) toast(I_SONG, "Up Next cleared");
        return;
    }
    case O_RENAME:
        name_start(N_RENAME, T_PLAYLIST, arg);
        return;
    case O_GO_ALBUM: {
        drop_sheets();
        push(V_TRACKS, lib_track_album(arg));
        view_t *t = top();
        for (int i = 0; i < t->n; i++) if (t->ids[i] == arg) select_row(t, i);
        return;
    }
    case O_GO_ARTIST: {
        int al = tk == T_SONG ? lib_track_album(arg) : arg;
        drop_sheets();
        push(V_ALBUMS, lib_album_artist(al));
        view_t *t = top();
        for (int i = 0; i < t->n; i++) if (t->ids[i] == al) select_row(t, i);
        return;
    }
    case O_DELETE:
        if (tk == T_PLAYLIST) { push(V_CONFIRM, arg); top()->tk = tk; top()->cnt = 0; return; }
        pick_clear();
        if (tk == T_SONG) pick(arg);
        else for (int t = 0; t < n_titles; t++) if (lib_track_album(all_by_title[t]) == arg) pick(all_by_title[t]);
        push(V_CONFIRM, arg);
        top()->tk = tk; top()->cnt = n_picked;
        return;
    case O_SLEEP: push(V_SLEEP, 0); return;
    case O_RATE:  push(V_RATE, arg); select_row(top(), 5 - lib_track_stars(arg)); return;
    case O_LYRICS: {
        int np = v->from_np;
        drop_sheets();
        push(V_LYRICS, arg);
        top()->from_np = np;
        lyrics_follow(top(), 1);
        return;
    }
    case O_OFF:   plat_power_off(); return;
    }
}

static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }

/* the playlists list's row for playlist p, after it moved */
static void select_playlist(int p)
{
    for (int i = 0; i < depth; i++) if (vs[i].kind == V_PLAYLISTS) select_row(&vs[i], pl_row(p));
}

/* ---- typing a playlist's name: the wheel picks a character, ⏭ (or the
 * centre button) adds it, ⏮ takes the last one back, and Done (or nothing
 * typed at all) takes what's shown. Words start with capitals. */
static void name_done(view_t *v)
{
    char nm[32];
    int n = 0, purpose = v->cnt, tk = v->tk, arg = v->arg, id;
    if (purpose == N_SEARCH) {
        if (!S.name[0]) return;
        for (; S.name[n] && n < (int)sizeof query - 1; n++) query[n] = S.name[n];
        query[n] = 0;
        drop_sheets();
        push(V_RESULTS, 0);
        return;
    }
    const char *src = S.name[0] ? S.name : S.name_hint;
    while (*src == ' ') src++;
    for (; *src && n < (int)sizeof nm - 1; src++) nm[n++] = *src;
    while (n && nm[n - 1] == ' ') n--;
    nm[n] = 0;
    if (!n) return;
    if (purpose == N_RENAME) {
        uint32_t old = name_key(pl_name(arg), "1");
        if ((id = lib_playlist_rename(arg, nm)) < 0) return;
        for (int i = 0; i < depth; i++)                 /* the screens showing it follow it */
            if (vs[i].kind == V_PLAYLIST && vs[i].key[0] == old) { vs[i].arg = id; vs[i].key[0] = name_key(pl_name(id), "1"); }
        close_sheets();
        relink();
        select_playlist(id);
        toast(I_PLAYLIST, "Renamed");
        return;
    }
    if ((id = lib_playlist_new(nm)) < 0) return;
    if (purpose == N_NEW_ADD) {
        int k;
        const int *ids = songs_of(tk, arg, &k);
        int got = lib_playlist_add(id, ids, k);
        close_sheets();
        relink();
        added_to(id, got, k);
        return;
    }
    drop_sheets();
    relink();
    select_playlist(id);
    push(V_PLAYLIST, id);
    toast(I_PLAYLIST, "Hold play on a song to add it");
}

static void name_key_in(view_t *v)
{
    char c = ring[v->sel];
    int n = slen(S.name);
    S.clicked = 1;
    if (c == 1) { name_done(v); return; }
    if (S.name_sel) { S.name[0] = 0; n = 0; S.name_sel = 0; }   /* typing replaces the old name */
    if (n >= 28) { toast(I_INFO, "That's as long as it gets"); return; }
    if (c == ' ' && (!n || S.name[n - 1] == ' ')) return;          /* no spaces in a row */
    if (c >= 'A' && c <= 'Z' && n && S.name[n - 1] != ' ') c = (char)(c + 32);
    S.name[n] = c; S.name[n + 1] = 0;
}

static void name_backspace(void)
{
    int n = slen(S.name);
    if (n) S.name[n - 1] = 0;
    S.name_sel = 0;                                  /* ... or ⏮ edits it */
    S.clicked = 1;
}

static void do_delete_playlist(int p)
{
    char m[40]; catn(cat(m, "Deleted "), pl_name(p));
    int ok = lib_playlist_delete(p) >= 0;
    drop_sheets();
    relink();
    if (ok) toast(I_CHECK, m);
}

/* every album, in a random order, each from its first song */
static void shuffle_albums(void)
{
    static int order[ORBIT_MAX_ALBUMS];
    static uint32_t seed;
    int na = MIN(lib_albums(), ORBIT_MAX_ALBUMS), n = 0;
    if (!na) return;
    seed = seed * 1664525u + 1013904223u + S.now;
    for (int i = 0; i < na; i++) order[i] = i;
    for (int i = na - 1; i > 0; i--) {
        seed = seed * 1664525u + 1013904223u;
        int j = (int)((seed >> 8) % (uint32_t)(i + 1)), t = order[i]; order[i] = order[j]; order[j] = t;
    }
    for (int i = 0; i < na && n < 512; i++) {                    /* (not audiobooks) */
        int k = lib_album_tracks(order[i], scratch + n, 512 - n), m = n;
        for (int j = 0; j < k; j++) if (!lib_track_book(scratch[n + j])) scratch[m++] = scratch[n + j];
        n = m;
    }
    if (!n) return;
    player_set_shuffle(0);
    player_play(scratch, n, 0);
    toast(I_SHUFFLE, "Shuffling albums");
    open_np();
}

/* timed words follow the song: the line being sung, in the middle, unless
 * the wheel has just moved */
static void lyrics_follow(view_t *v, int now)
{
    if (!lyr_synced || player_track() != v->arg) { lyr_cur = -2; return; }
    uint32_t el = player_elapsed() + 250;
    int32_t cur = -1; int at = -1;
    for (int i = 0; i < lyr_n; i++)
        if (lyr_ms[i] >= 0 && (uint32_t)lyr_ms[i] <= el && lyr_ms[i] > cur) { cur = lyr_ms[i]; at = i; }
    if (cur == lyr_cur && !now) return;
    lyr_cur = cur;
    if (at >= 0 && (now || S.now - v->sel_t > 3500)) {
        while (at > 0 && lyr_ms[at - 1] == cur) at--;
        v->sel = at;
        if (now) { select_row(v, at); v->sel_t = S.now - 10000; }
    }
}

static void activate(view_t *v)
{
    if (!v->n) return;
    switch (v->kind) {
    case V_HOME: {
        int i = v->sel - v->had_card;
        if (i < 0) {
            if (player_state() == PS_RESUME) player_resume();
            open_np();
            return;
        }
        switch (i) {
        case H_PLAYLISTS: push(V_PLAYLISTS, 0); break;
        case H_ARTISTS:   push(V_ARTISTS, 0); break;
        case H_ALBUMS:    push(V_ALBUMS, -1); break;
        case H_SONGS:     push(V_SONGS, 0); break;
        case H_GENRES:    push(V_CATS, CAT_GENRE); break;
        case H_COMPOSERS: push(V_CATS, CAT_COMPOSER); break;
        case H_BOOKS:     push(V_CATS, CAT_BOOK); break;
        case H_MOVIES:    push(V_MOVIES, 0); break;
        case H_SEARCH:    name_start(N_SEARCH, T_NONE, -1); break;
        case H_SHUFFLE_AL: shuffle_albums(); break;
        case H_SHUFFLE: {
            if (!n_titles) return;
            /* audiobooks left out, as on any iPod: moved to the end for a
             * moment (the order's shuffled anyway), then sorted back */
            int n = n_titles;
            for (int j = 0; j < n; ) {
                if (!lib_track_book(all_by_title[j])) { j++; continue; }
                int x = all_by_title[j]; all_by_title[j] = all_by_title[--n]; all_by_title[n] = x;
            }
            if (n) player_play_shuffled(all_by_title, n);
            if (n < n_titles) sort_titles();
            if (!n) return;
            char m[40]; char *d = cat(m, "Shuffling "); d = num(d, n); cat(d, " songs");
            toast(I_SHUFFLE, m);
            open_np();
            break;
        }
        case H_SETTINGS:  push(V_SETTINGS, 0); break;
        default:          push(V_ABOUT, 0); break;
        }
        return;
    }
    case V_ARTISTS:  push(V_ALBUMS, v->sel); return;
    case V_ALBUMS:   push(V_TRACKS, album_at(v, v->sel)); return;
    case V_TRACKS:   player_play(get_ids(v), v->n, v->sel); open_np(); return;
    case V_CATS:     push(V_PLAYLIST, CAT_H(v->arg, v->sel)); return;
    case V_RESULTS: {
        int id = v->ids[v->sel];
        if (v->sel < v->cnt) push(V_ALBUMS, id);
        else if (v->sel < v->cnt + v->pi) push(V_TRACKS, id);
        else {
            int n = lib_album_tracks(lib_track_album(id), scratch, 512), at = 0;
            for (int i = 0; i < n; i++) if (scratch[i] == id) at = i;
            if (!n) { scratch[0] = id; n = 1; }
            player_play(scratch, n, at);
            open_np();
        }
        return;
    }
    case V_LYRICS:                                  /* a timed line: the song from there */
        if (lyr_synced && lyr_ms[v->sel] >= 0 && player_track() == v->arg) { player_seek((uint32_t)lyr_ms[v->sel]); S.clicked = 1; }
        return;
    case V_SONGS:    play_all(v->sel); open_np(); return;
    case V_MOVIES:   film_open(v->sel); return;
    case V_PLAYLISTS:
        if (v->sel == 0) name_start(N_NEW, T_NONE, -1);
        else push(V_PLAYLIST, pl_at(v->sel));
        return;
    case V_PLAYLIST: {
        int n;
        const int *ids = pl_songs(v->arg, &n);
        if (v->sel < n) { player_play(ids, n, v->sel); open_np(); }
        return;
    }
    case V_ADDTO: {
        if (v->sel == 0) { name_start(N_NEW_ADD, v->tk, v->arg); return; }
        int p = v->ids[v->sel], n;
        const int *ids = songs_of(v->tk, v->arg, &n);
        int got = lib_playlist_add(p, ids, n);
        close_sheets();
        relink();
        added_to(p, got, n);
        return;
    }
    case V_UPNEXT:
        player_upnext_play(v->sel);
        close_sheets();
        if (!S.np_open) open_np();
        return;
    case V_EQ:
        S.eq = plat_eq(v->sel);
        if (v->sel && S.eq == v->sel && !plat_eq_live()) toast(I_EQ, "Heard from the next start");
        else if (S.eq != v->sel) toast(I_INFO, "Couldn't change that");
        S.clicked = 1;
        return;
    case V_NAME: name_key_in(v); return;
    case V_SETTINGS: settings_activate(v); return;
    case V_OPTIONS:  opt_activate(v); return;
    case V_RATE: {
        int st = lib_rate(v->arg, v->ids[v->sel]);
        close_sheets();
        if (st > 0) { char m[24]; cat(num(cat(m, "Rated "), st), st == 1 ? " star" : " stars"); toast(I_STAR, m); }
        else if (st == 0) toast(I_STAR, "Rating removed");
        return;
    }
    case V_SLEEP: {
        int secs = plat_sleep(v->ids[v->sel]);
        char m[40];
        if (!secs) cat(m, "Sleep timer off");
        else mins(cat(m, "Music stops in "), secs);
        close_sheets();
        toast(I_INFO, m);
        return;
    }
    case V_CONFIRM:
        if (v->sel == 0) back();
        else if (v->tk == T_PLAYLIST) do_delete_playlist(v->arg);
        else do_delete();
        return;
    case V_DUPES:
        if (v->sel == 0) { push(V_CONFIRM, -1); top()->tk = T_NONE; top()->cnt = n_picked; }
        return;
    }
}

static const char *row_name(view_t *v, int i)
{
    if (v->kind == V_SONGS) return lib_track(all_by_title[i]);
    if (v->kind == V_CATS) return cat_name(v->arg, i);
    if (v->kind == V_MOVIES) return plat_movie_name(i);
    if (v->kind == V_ARTISTS) return lib_artist(i);
    if (v->kind == V_PLAYLISTS && i > 0) return pl_name(pl_at(i));
    return 0;
}

static char initial(const char *nm)
{
    char c = nm ? nm[0] : 0;
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    return c >= 'A' && c <= 'Z' ? c : '#';
}

/* the first row of the next letter (dir > 0), or of this letter, or if
 * there already, of the one before; i itself where there's none */
static int letter_row(view_t *v, int i, int dir)
{
    char c = initial(row_name(v, i));
    int j = i;
    if (dir > 0) {
        while (j < v->n && initial(row_name(v, j)) == c) j++;
        return j < v->n ? j : i;
    }
    while (j > 0 && initial(row_name(v, j - 1)) == c) j--;
    if (j < i || j == 0) return j;
    c = initial(row_name(v, --j));
    while (j > 0 && initial(row_name(v, j - 1)) == c) j--;
    return j;
}

static void list_wheel(view_t *v, int steps)
{
    if (!steps || v->n <= 0) return;
    /* Spin faster and each detent covers more rows, so a 2,000-song list is
     * a flick, not a workout. Short lists stay strictly one-to-one. */
    int mult = 256;
    if (v->n > 24 && S.vel > 150) mult = MIN(256 * 8, 256 + (S.vel - 150) * 3);
    /* faster still, in a long list by name: a detent a letter */
    int by_letter = (v->kind == V_SONGS || v->kind == V_ARTISTS || v->kind == V_CATS) && v->n > 40 && S.vel >= 280;   /* ~3 turns a second */
    v->acc += steps * (by_letter ? 256 : mult);
    int unit = DETENT * 256, moved = 0;
    while (v->acc >= unit) {
        v->acc -= unit;
        int to = by_letter ? letter_row(v, v->sel, 1) : v->sel + 1;
        if (to < v->n && to != v->sel) { v->sel = to; moved = 1; } else { v->acc = 0; bump(v, 1); break; }
    }
    while (v->acc <= -unit) {
        v->acc += unit;
        int to = by_letter ? letter_row(v, v->sel, -1) : v->sel - 1;
        if (to >= 0 && to != v->sel) { v->sel = to; moved = 1; } else { v->acc = 0; bump(v, -1); break; }
    }
    if (moved) {
        v->sel_t = S.now; S.clicked = 1;
        const char *nm = row_name(v, v->sel);
        if (nm && mult > 384) { S.letter[0] = initial(nm); S.letter[1] = 0; S.letter_t = S.now; }
        if (v->kind == V_ALBUMS) { S.glow_from = S.glow; S.glow_to = album_accent(album_at(v, v->sel)); S.glow_t = S.now; }
    }
}

/* ---------------------------------------------------------------- drawing: pieces */

static void eq_bars(int x, int y, uint32_t c, int a)
{
    for (int k = 0; k < 3; k++) {
        int h = player_playing() ? 3 + ((isin((int)(S.now * (3 + k)) / 4 + k * 300) + 256) * 6 >> 9) : 2 + k % 2 * 2;
        rrect(x + k * 4, y + 10 - h, 3, h, 1, c, a);
    }
}

static void battery(int x, int y, uint32_t c)
{
    rrect(x, y, 18, 9, 3, c, 90);
    rrect(x + 19, y + 3, 2, 3, 1, c, 90);
    int w = 16 * CLAMP(S.batt, 0, 100) / 100;
    uint32_t fc = S.charging ? RGB(60, 210, 100) : S.batt <= 20 ? RGB(255, 70, 60) : c;
    if (w > 0) rrect(x + 1, y + 1, MAX(w, 3), 7, 2, fc, 256);
    if (S.charging) icon(I_BOLT, x + 7, y + 1, S.batt > 55 ? BG : WHITE, 256);
}

static void status_items(uint32_t c)
{
    char t[8]; char *d = num(t, S.clock_h); *d++ = ':';
    *d++ = (char)('0' + S.clock_m / 10); *d++ = (char)('0' + S.clock_m % 10); *d = 0;
    text(&f_small, 8, 11, t, c, 256);
    battery(LCD_W - 29, 3, c);
    if (player_state() != PS_NONE)
        icon(player_state() == PS_PLAYING ? I_PLAY_S : I_PAUSE_S, LCD_W - 40, 3, c, 200);
}

static void status_bar(const char *t1, int a1, const char *t2, int a2)
{
    fill(0, 0, LCD_W, SB_H, BG);
    for (int k = 0; k < 6; k++) blend(0, SB_H + k, LCD_W, 1, BG, 220 - k * 36);
    status_items(TXT);
    if (t1 && a1 > 0) text_center(&f_small, LCD_W / 2, 11, t1, 92, TXT, a1);
    if (t2 && a2 > 0) text_center(&f_small, LCD_W / 2, 11, t2, 92, TXT, a2);
}

static void now_card(int x, int y, int w, int h)
{
    int al = player_album();
    rrect(x, y, w, h, 10, mix(DSURF, S.accent, 56), 256);
    int as = h - 10;
    art_draw(al, x + 5, y + 5, as, 6, 256);
    int tx = x + as + 12, tw = w - (tx - x) - 22;
    text_fit(&f_body, tx, y + h / 2 - 2, player_title(), tw, WHITE, 256);
    text_fit(&f_small, tx, y + h / 2 + 10, player_artist(), tw, RGB(205, 205, 215), 256);
    uint32_t len = player_length(), el = player_elapsed();
    int pw = w - (tx - x) - 10;
    rrect(tx, y + h - 6, pw, 2, 1, WHITE, 50);
    if (len) rrect(tx, y + h - 6, MAX(2, frac(pw, el, len)), 2, 1, WHITE, 220);
    icon(player_playing() ? I_PAUSE_S : I_PLAY_S, x + w - 15, y + h / 2 - 7, WHITE, 230);
}

static void toggle_switch(int xr, int y, int on256, uint32_t on_col)
{
    int x = xr - 26;
    rrect(x, y, 26, 14, 7, mix(light ? RGB(200, 200, 210) : RGB(58, 58, 66), on_col, on256), 256);
    int kx = x + 2 + (on256 * 12 >> 8);
    rrect(kx - 1, y + 2, 12, 12, 6, 0, 60);
    rrect(kx, y + 2, 10, 10, 5, WHITE, 256);
}

/* ---------------------------------------------------------------- drawing: rows */

static const char *opt_label(const view_t *v, int code)
{
    if (code == O_DELETE && v->tk == T_ALBUM) return "Delete Album…";
    if (code == O_DELETE && v->tk == T_PLAYLIST) return "Delete Playlist…";
    return opt_names[code];
}

static void draw_row(view_t *v, int i, int y, int h, int t)
{
    int sel = i == v->sel;
    uint32_t c1 = mix(TXT, WHITE, t), c2 = mix(TXT2, RGB(232, 232, 240), t), c3 = mix(TXT3, RGB(220, 220, 230), t);
    char buf[2 * NAMEMAX + 16];
    switch (v->kind) {
    case V_HOME: {
        if (has_card(v) && i == 0) {
            int in = t * 3 >> 8;
            now_card(4 + in, y + in, LCD_W - 8 - 2 * in, h - 2 * in);
            return;
        }
        int k = i - v->had_card;
        rrect(10, y + 3, 16, 16, 5, home_items[k].tile, 256);
        icon(home_items[k].icon, 12, y + 5, WHITE, 256);
        text(&f_body, 34, y + 15, home_items[k].label, c1, 256);
        if (k != H_SHUFFLE && k != H_SHUFFLE_AL) icon(I_CHEVRON, LCD_W - 18, y + 7, c3, 256);
        if (k <= H_MOVIES) {
            num(buf, k == H_PLAYLISTS ? lib_playlists() + SMART_N : k == H_ARTISTS ? lib_artists()
                   : k == H_ALBUMS ? lib_albums() : k == H_SONGS ? lib_tracks() : k == H_MOVIES ? plat_movies()
                   : cats_n(k - H_GENRES));
            text_right(&f_small, LCD_W - 24, y + 15, buf, c3, 256);
        }
        return;
    }
    case V_ARTISTS:
        if (sel) marquee(&f_body, 14, y + 15, 136, lib_artist(i), c1, 256, v->sel_t);
        else text_fit(&f_body, 14, y + 15, lib_artist(i), 136, c1, 256);
        icon(I_CHEVRON, LCD_W - 18, y + 7, c3, 256);
        return;
    case V_MOVIES: {
        uint32_t at = plat_movie_saved(i);
        int tw = 136;
        if (at) {
            char *d = mmss(buf, at);
            (void)d;
            tw -= text_w(&f_small, buf) + 6;
            text_right(&f_small, LCD_W - 24, y + 15, buf, c3, 256);
        }
        if (sel) marquee(&f_body, 14, y + 15, tw, plat_movie_name(i), c1, 256, v->sel_t);
        else text_fit(&f_body, 14, y + 15, plat_movie_name(i), tw, c1, 256);
        icon(I_FILM, LCD_W - 18, y + 5, c3, 256);
        return;
    }
    case V_CATS:
        if (sel) marquee(&f_body, 14, y + 15, 136, cat_name(v->arg, i), c1, 256, v->sel_t);
        else text_fit(&f_body, 14, y + 15, cat_name(v->arg, i), 136, c1, 256);
        icon(I_CHEVRON, LCD_W - 18, y + 7, c3, 256);
        return;
    case V_LYRICS: {
        int on = !lyr_synced || (lyr_ms[i] >= 0 && lyr_ms[i] == lyr_cur);
        text_fit(&f_body, 12, y + 12, lyr_line[i], LCD_W - 24, on ? TXT : TXT3, 256);
        return;
    }
    case V_RESULTS: {
        int id = v->ids[i], kind = i < v->cnt ? T_ARTIST : i < v->cnt + v->pi ? T_ALBUM : T_SONG;
        const char *title;
        if (kind == T_ALBUM) {
            art_draw(id, 7, y + 4, 20, 4, 256);
            title = lib_album(id);
            catn(cat(buf, "Album · "), lib_artist(lib_album_artist(id)));
        } else {
            rrect(9, y + 6, 16, 16, 5, kind == T_ARTIST ? RGB(255, 78, 102) : RGB(46, 196, 104), 256);
            icon(kind == T_ARTIST ? I_ARTIST : I_SONG, 11, y + 8, WHITE, 256);
            if (kind == T_ARTIST) { title = lib_artist(id); cat(buf, "Artist"); }
            else {
                int al = lib_track_album(id);
                title = lib_track(id);
                char *d = catn(buf, lib_artist(lib_album_artist(al))); d = cat(d, " · "); catn(d, lib_album(al));
            }
        }
        int tw = kind == T_SONG ? LCD_W - 44 : LCD_W - 56;
        if (sel) marquee(&f_body, 33, y + 13, tw, title, c1, 256, v->sel_t);
        else text_fit(&f_body, 33, y + 13, title, tw, c1, 256);
        text_fit(&f_small, 33, y + 24, buf, tw, c2, 256);
        if (kind != T_SONG) icon(I_CHEVRON, LCD_W - 18, y + 10, c3, 256);
        return;
    }
    case V_TRACKS: {
        int tr_id = v->ids[i];
        if (tr_id == player_track()) eq_bars(10, y + 5, t > 128 ? WHITE : S.accent, 256);
        else { num(buf, lib_track_no(tr_id)); text_right(&f_small, 22, y + 15, buf, c3, 256); }
        mmss(buf, lib_track_ms(tr_id));
        int dw = text_right(&f_small, LCD_W - 12, y + 15, buf, c2, 256);
        int tw = LCD_W - 12 - dw - 6 - 30;
        if (sel) marquee(&f_body, 30, y + 15, tw, lib_track(tr_id), c1, 256, v->sel_t);
        else text_fit(&f_body, 30, y + 15, lib_track(tr_id), tw, c1, 256);
        return;
    }
    case V_SONGS: case V_PLAYLIST: case V_UPNEXT: {
        const char *nm = 0;
        int tr_id = v->kind == V_SONGS ? all_by_title[i] : v->kind == V_PLAYLIST ? pl_song(v, i) : player_upnext(i, &nm);
        int al = lib_track_album(tr_id);
        int cur = v->kind != V_UPNEXT && tr_id >= 0 && tr_id == player_track(), tw = cur ? 130 : 148;
        const char *title = tr_id >= 0 ? lib_track(tr_id) : nm ? nm : "";
        if (sel) marquee(&f_body, 14, y + 13, tw, title, c1, 256, v->sel_t);
        else text_fit(&f_body, 14, y + 13, title, tw, c1, 256);
        if (tr_id >= 0) { char *d = catn(buf, lib_artist(lib_album_artist(al))); d = cat(d, " · "); catn(d, lib_album(al)); }
        else cat(buf, "Not in your library");
        text_fit(&f_small, 14, y + 24, buf, tw, c2, 256);
        if (cur) eq_bars(LCD_W - 24, y + 8, t > 128 ? WHITE : S.accent, 256);
        return;
    }
    case V_PLAYLISTS: {
        if (i == 0) {
            rrect(10, y + 6, 16, 16, 5, mix(RGB(58, 58, 66), S.accent, 160), 256);
            icon(I_PLUS, 12, y + 8, WHITE, 256);
            text(&f_body, 34, y + 19, "New Playlist…", c1, 256);
            return;
        }
        int p = pl_at(i), own = pl_own(p), cnt = pl_size(p);
        rrect(10, y + 6, 16, 16, 5, pl_tile(p), 256);
        if (p < 0) icon(I_STAR, 13, y + 9, WHITE, 256); else icon(I_PLAYLIST, 12, y + 8, WHITE, 256);
        if (sel) marquee(&f_body, 34, y + 13, 118, pl_name(p), c1, 256, v->sel_t);
        else text_fit(&f_body, 34, y + 13, pl_name(p), 118, c1, 256);
        (void)own;
        char *d = num(buf, cnt); d = cat(d, cnt == 1 ? " song" : " songs");
        pl_what(d, p);
        text_fit(&f_small, 34, y + 24, buf, 118, c2, 256);
        icon(I_CHEVRON, LCD_W - 18, y + 10, c3, 256);
        return;
    }
    case V_ADDTO: {
        int p = v->ids[i];
        if (p < 0) {
            icon(I_PLUS, 13, y + 5, t > 128 ? WHITE : S.accent, 256);
            text(&f_body, 32, y + 15, "New Playlist…", c1, 256);
            return;
        }
        icon(I_PLAYLIST, 13, y + 5, c2, 256);
        text_fit(&f_body, 32, y + 15, pl_name(p), LCD_W - 44, c1, 256);
        return;
    }
    case V_EQ: {
        text(&f_body, 14, y + 15, i ? eq_names[i - 1] : "Off", c1, 256);
        if (i == S.eq) icon(I_CHECK, LCD_W - 22, y + 7, t > 128 ? WHITE : S.accent, 256);
        return;
    }
    case V_SETTINGS: {
        int code = v->ids[i];
        text(&f_body, 14, y + 15, setting_names[code], c1, 256);
        if (code == S_EQ) {
            text_right(&f_small, LCD_W - 24, y + 15, S.eq > 0 ? eq_names[S.eq - 1] : S.eq ? "Custom" : "Off", c2, 256);
            icon(I_CHEVRON, LCD_W - 18, y + 7, c3, 256);
        } else if (code == S_SPEAKER) {
            text_right(&f_small, LCD_W - 12, y + 15, speaker_names[CLAMP(S.speaker, 0, 2)], c2, 256);
        } else if (code == S_REPEAT || code == S_ACCENT || code == S_LIGHT) {
            const char *val = code == S_REPEAT ? repeat_names[player_repeat()] : code == S_LIGHT ? (light ? "Light" : "Dark")
                            : preset_names[S.accent_mode];
            int w = text_right(&f_small, LCD_W - 12, y + 15, val, c2, 256);
            if (code == S_ACCENT) rrect(LCD_W - 12 - w - 12, y + 7, 8, 8, 4, S.accent_mode ? presets[S.accent_mode] : S.accent, 256);
            if (code == S_ACCENT && t > 128) rrect(LCD_W - 12 - w - 12, y + 7, 8, 8, 4, WHITE, 70);
        } else if (code == S_DUPES) {
            icon(I_CHEVRON, LCD_W - 18, y + 7, c3, 256);
        } else {
            toggle_switch(LCD_W - 12, y + 4, UNQ8(v->knob[i].x), t > 128 ? mix(S.accent, WHITE, 90) : S.accent);
        }
        return;
    }
    case V_OPTIONS: {
        int code = v->ids[i];
        const char *label = opt_label(v, code);
        text(&f_body, 14, y + 15, label, code == O_DELETE && t <= 128 ? RED : c1, 256);
        if (code == O_SLEEP) {
            int secs = plat_sleep(-1);
            if (secs) mins(buf, secs); else cat(buf, "Off");
            text_right(&f_small, LCD_W - 24, y + 15, buf, c2, 256);
        }
        if (code == O_RATE)
            for (int k = 0, st = lib_track_stars(v->arg); k < st; k++) icon(I_STAR, LCD_W - 35 - k * 11, y + 6, c2, 256);
        if (code == O_QUEUE) {
            int c = player_upnext_count();
            if (c >= 0) { num(buf, c); text_right(&f_small, LCD_W - 24, y + 15, buf, c2, 256); }
        }
        if (code == O_GO_ALBUM || code == O_GO_ARTIST || code == O_SLEEP || code == O_DELETE ||
            code == O_ADD_PL || code == O_QUEUE || code == O_RENAME || code == O_RATE || code == O_LYRICS)
            icon(I_CHEVRON, LCD_W - 18, y + 7, c3, 256);
        return;
    }
    case V_RATE: {
        int st = v->ids[i];
        uint32_t on = t > 128 ? WHITE : S.accent;
        if (!st) text(&f_body, 14, y + 15, "No Rating", c1, 256);
        else for (int k = 0; k < 5; k++) icon(I_STAR, 14 + k * 14, y + 5, k < st ? on : c3, 256);
        if (st == lib_track_stars(v->arg)) icon(I_CHECK, LCD_W - 22, y + 7, on, 256);
        return;
    }
    case V_SLEEP: {
        int m = v->ids[i];
        if (!m) cat(buf, "Off");
        else if (m % 60 == 0) cat(num(buf, m / 60), m == 60 ? " hour" : " hours");
        else cat(num(buf, m), " minutes");
        text(&f_body, 14, y + 15, buf, c1, 256);
        if (!m && !plat_sleep(-1)) icon(I_CHECK, LCD_W - 22, y + 7, t > 128 ? WHITE : S.accent, 256);
        return;
    }
    case V_CONFIRM:
        if (i == 0) { text(&f_body, 14, y + 15, "Cancel", c1, 256); return; }
        if (v->tk == T_PLAYLIST) cat(buf, "Delete Playlist");
        else if (v->cnt == 1) cat(buf, "Delete");
        else { char *d = cat(buf, "Delete "); d = num(d, v->cnt); cat(d, " Songs"); }
        text(&f_body, 14, y + 15, buf, t > 128 ? WHITE : RED, 256);
        return;
    case V_DUPES: {
        if (i == 0) {
            char *d = cat(buf, "Delete "); d = num(d, n_picked); cat(d, n_picked == 1 ? " Extra Copy" : " Extra Copies");
            text_fit(&f_body, 14, y + 13, buf, 148, t > 128 ? WHITE : RED, 256);
            text_fit(&f_small, 14, y + 24, "The best copy of each stays", 148, c2, 256);
            return;
        }
        int tr_id = picked_at(i - 1), al = lib_track_album(tr_id);
        if (sel) marquee(&f_body, 14, y + 13, 148, lib_track(tr_id), c1, 256, v->sel_t);
        else text_fit(&f_body, 14, y + 13, lib_track(tr_id), 148, c1, 256);
        char *d = catn(buf, lib_album(al)); d = cat(d, " · "); mmss(d, lib_track_ms(tr_id));
        text_fit(&f_small, 14, y + 24, buf, 148, c2, 256);
        return;
    }
    case V_ABOUT: {
        static const char *labels[] = { "Version", "Device", "SoC", "CPU", "Display", "Songs", "Albums", "Typeface" };
        static const char *vals[] = { "0.6", "iPod nano 2G", "Samsung S5L8701", "ARM940T · 192 MHz",
                                      "176×132 · 147 dpi", 0, 0, "Inter" };
        text(&f_body, 14, y + 15, labels[i], c1, 256);
        const char *val = vals[i];
        if (i == 5) { num(buf, lib_tracks()); val = buf; }
        if (i == 6) { num(buf, lib_albums()); val = buf; }
        text_right(&f_small, LCD_W - 12, y + 15, val, c2, 256);
        return;
    }
    }
}

/* what the options are for: its cover, its name, and what it is */
static void options_header(view_t *v, int y0)
{
    char buf[2 * NAMEMAX + 16];
    int t = v->arg, al = v->tk == T_SONG ? lib_track_album(t) : v->tk == T_ALBUM ? t : -1;
    if (v->tk == T_PLAYLIST) {
        int cnt = pl_size(t);
        shadow(10, y0 + 6, 36, 36, 5, 150);
        rrect(10, y0 + 6, 36, 36, 8, pl_tile(t), 256);
        icon(pl_icon(t), 22, y0 + 18, WHITE, 256);
        text_fit(&f_body, 54, y0 + 21, pl_name(t), LCD_W - 64, TXT, 256);
        char *d = num(buf, cnt); d = cat(d, cnt == 1 ? " song" : " songs");
        pl_what(d, t);
        text_fit(&f_small, 54, y0 + 35, buf, LCD_W - 64, TXT2, 256);
        return;
    }
    if (v->tk == T_ARTIST) { int als[1]; al = lib_artist_albums(t, als, 1) ? als[0] : -1; }
    shadow(10, y0 + 6, 36, 36, 5, 150);
    art_draw(al, 10, y0 + 6, 36, 5, 256);
    const char *name = v->tk == T_SONG ? lib_track(t) : v->tk == T_ALBUM ? lib_album(t) : lib_artist(t);
    text_fit(&f_body, 54, y0 + 21, name, LCD_W - 64, TXT, 256);
    if (v->tk == T_SONG) { char *d = catn(buf, lib_artist(lib_album_artist(al))); d = cat(d, " · "); catn(d, lib_album(al)); }
    else if (v->tk == T_ALBUM) catn(buf, lib_artist(lib_album_artist(al)));
    else { int n = lib_artist_albums(t, idtmp, MAXIDS); cat(num(buf, n), n == 1 ? " album" : " albums"); }
    text_fit(&f_small, 54, y0 + 35, buf, LCD_W - 64, TXT2, 256);
}

/* An EQ preset's sound, as a curve: louder up, bass on the left. 0: flat. */
static void eq_graph(int x0, int y0, int w, int h, int preset)
{
    rrect(x0, y0, w, h, 8, SURF, 256);
    int ph = h - 11;                                             /* the plot; the labels under it */
    int mid = y0 + 2 + ph / 2, gx = x0 + 8, gw = w - 16, half = ph / 2 - 3;
    for (int k = -1; k <= 1; k += 2) blend(gx, mid + k * half / 2, gw, 1, TXT, 14);     /* +-6 dB */
    blend(gx, mid, gw, 1, TXT, 46);                                                    /* 0 dB */
    const int8_t *c = preset > 0 ? eq_curve[preset - 1] : 0;
    uint32_t col = mix(S.accent, WHITE, 70);
    for (int x = 0; x < gw; x++) {
        int t = x * (EQ_CURVE_N - 1) * 256 / (gw - 1), k = MIN(t >> 8, EQ_CURVE_N - 2), f = t - (k << 8);
        /* half dB x256 -> 1/256 px: 12 dB (24 half dB) is `half` px */
        int v = c ? c[k] * (256 - f) + c[k + 1] * f : 0;
        int yq = (mid << 8) - v * half / 24;                     /* 1/256 px */
        yq = CLAMP(yq, (y0 + 2) << 8, (y0 + ph - 1) << 8);
        int yi = yq >> 8, fr = yq & 255;
        if (yi < mid) blend(gx + x, yi + 1, 1, mid - yi, S.accent, 60);
        else if (yi > mid) blend(gx + x, mid + 1, 1, yi - mid, S.accent, 60);
        blend(gx + x, yi, 1, 1, col, 256 - fr);                  /* a 2 px line, smoothed */
        blend(gx + x, yi + 1, 1, 1, col, 256);
        blend(gx + x, yi + 2, 1, 1, col, fr);
    }
    text(&f_small, gx, y0 + h - 2, "Bass", TXT3, 256);
    text_right(&f_small, gx + gw, y0 + h - 2, "Treble", TXT3, 256);
}

static void draw_header(view_t *v, int y0)
{
    char buf[2 * NAMEMAX + 16], *d;
    switch (v->kind) {
    case V_TRACKS: break;
    case V_EQ:
        eq_graph(8, y0 + 4, LCD_W - 16, 48, v->sel);
        if (S.eq < 0) text_right(&f_small, LCD_W - 16, y0 + 16, "Custom EQ in use", TXT2, 256);
        return;
    case V_PLAYLIST:
        text_fit(&f_title, 12, y0 + 21, v->title, LCD_W - 24, TXT, 256);
        d = num(buf, v->n); d = cat(d, v->n == 1 ? " song, " : " songs, "); d = num(d, v->cnt); d = cat(d, " min");
        pl_what(d, v->arg);
        text_fit(&f_small, 12, y0 + 34, buf, LCD_W - 24, TXT2, 256);
        return;
    case V_UPNEXT:
        text(&f_title, 12, y0 + 21, v->title, TXT, 256);
        if (v->cnt < 0) cat(buf, "Rockbox's own queue: can't show it");
        else if (!v->cnt) cat(buf, "Nothing more after this song");
        else cat(num(buf, v->cnt), v->cnt == 1 ? " song to come" : " songs to come");
        text_fit(&f_small, 12, y0 + 34, buf, LCD_W - 24, TXT2, 256);
        return;
    case V_OPTIONS:
        if (v->tk != T_NONE) { options_header(v, y0); return; }
        text(&f_title, 12, y0 + 21, v->title, TXT, 256);
        return;
    case V_RATE: case V_LYRICS:
        text(&f_title, 12, y0 + 21, v->title, TXT, 256);
        text_fit(&f_small, 12, y0 + 34, lib_track(v->arg), LCD_W - 24, TXT2, 256);
        return;
    case V_RESULTS:
        text(&f_title, 12, y0 + 21, v->title, TXT, 256);
        d = v->n ? cat(num(buf, v->n), v->n == 1 ? " match for \xe2\x80\x9c" : " matches for \xe2\x80\x9c")
                 : cat(buf, "Nothing found for \xe2\x80\x9c");
        cat(catn(d, query), "\xe2\x80\x9d");
        text_fit(&f_small, 12, y0 + 34, buf, LCD_W - 24, TXT2, 256);
        return;
    case V_SLEEP: {
        int secs = plat_sleep(-1);
        text(&f_title, 12, y0 + 21, v->title, TXT, 256);
        if (secs) mins(cat(buf, "Music stops in "), secs); else cat(buf, "Stop the music after a while");
        text_fit(&f_small, 12, y0 + 34, buf, LCD_W - 24, TXT2, 256);
        return;
    }
    case V_DUPES:
        text(&f_title, 12, y0 + 21, v->title, TXT, 256);
        d = num(buf, n_picked); d = cat(d, n_picked == 1 ? " extra copy of " : " extra copies of ");
        d = num(d, n_dupe_songs); cat(d, n_dupe_songs == 1 ? " song" : " songs");
        text_fit(&f_small, 12, y0 + 34, buf, LCD_W - 24, TXT2, 256);
        return;
    case V_CONFIRM:
        if (v->tk == T_PLAYLIST) {
            d = cat(buf, "Delete \xe2\x80\x9c"); d = catn(d, pl_name(v->arg)); cat(d, "\xe2\x80\x9d?");
            text_fit(&f_body, 12, y0 + 22, buf, LCD_W - 24, TXT, 256);
            text_fit(&f_small, 12, y0 + 38, "The playlist goes for good.", LCD_W - 24, TXT2, 256);
            text_fit(&f_small, 12, y0 + 51, "Its songs stay on the iPod.", LCD_W - 24, TXT2, 256);
            return;
        }
        /* Delete “Neon Rain”?  /  Delete 12 songs? */
        if (v->tk == T_SONG || v->tk == T_ALBUM) {
            d = cat(buf, "Delete \xe2\x80\x9c"); d = catn(d, v->tk == T_SONG ? lib_track(v->arg) : lib_album(v->arg));
            cat(d, "\xe2\x80\x9d?");
        } else { d = cat(buf, "Delete "); d = num(d, v->cnt); cat(d, v->cnt == 1 ? " extra copy?" : " extra copies?"); }
        text_fit(&f_body, 12, y0 + 22, buf, LCD_W - 24, TXT, 256);
        text_fit(&f_small, 12, y0 + 38, "Gone for good from the iPod,", LCD_W - 24, TXT2, 256);
        text_fit(&f_small, 12, y0 + 51, "and from iTunes' list on it.", LCD_W - 24, TXT2, 256);
        return;
    default:
        text(&f_title, 12, y0 + 21, v->title, TXT, 256);
        return;
    }
    int al = v->arg;
    shadow(10, y0 + 6, 48, 48, 7, 150);
    art_draw(al, 10, y0 + 6, 48, 7, 256);
    text_fit(&f_body, 66, y0 + 20, lib_album(al), LCD_W - 66 - 10, TXT, 256);
    d = catn(buf, lib_artist(lib_album_artist(al))); d = cat(d, " · "); num(d, lib_album_year(al));
    if (text_w(&f_small, buf) > LCD_W - 76) catn(buf, lib_artist(lib_album_artist(al)));
    text_fit(&f_small, 66, y0 + 33, buf, LCD_W - 76, TXT2, 256);
    uint32_t ms = 0;
    for (int i = 0; i < v->n; i++) ms += lib_track_ms(v->ids[i]);
    d = num(buf, v->n); d = cat(d, v->n == 1 ? " song, " : " songs, "); d = num(d, (int)((ms + 30000) / 60000)); cat(d, " min");
    text_fit(&f_small, 66, y0 + 46, buf, LCD_W - 76, TXT3, 256);
}

static int title_alpha(view_t *v)
{
    if (v->kind == V_HOME) return 0;
    if (v->kind == V_ALBUMS || v->kind == V_EQ) return 256;
    int s = UNQ8(v->scroll.x), at = header_h(v) / 2;
    return CLAMP((s - at) * 256 / 12, 0, 256);
}

static void draw_list(view_t *v)
{
    fill(0, 0, LCD_W, LCD_H, BG);
    int sc = UNQ8(v->scroll.x), y0 = SB_H - sc;
    if (v->kind != V_EQ) draw_header(v, y0);
    if (!v->n) {
        int y = MAX(70, y0 + header_h(v) + 30);
        text_center(&f_body, LCD_W / 2, y, v->kind == V_UPNEXT ? "Nothing up next" : v->kind == V_RESULTS ? "No matches"
                    : v->kind == V_LYRICS ? "No words for this song" : v->kind == V_CATS && v->arg == CAT_BOOK
                    ? "No audiobooks" : v->kind == V_MOVIES ? "No movies" : "Nothing here yet", 160, TXT3, 256);
        if (v->kind == V_MOVIES)
            text_center(&f_small, LCD_W / 2, y + 16, "Make them with film.html on a Mac", 160, TXT3, 256);
        if (v->kind == V_CATS && v->arg == CAT_BOOK)
            text_center(&f_small, LCD_W / 2, y + 16, "Those iTunes syncs show here", 160, TXT3, 256);
        if (v->kind == V_PLAYLIST && pl_own(v->arg))
            text_center(&f_small, LCD_W / 2, y + 16, "Hold play on a song to add it", 160, TXT3, 256);
        return;
    }
    int py = UNQ8(v->pill.x), ph = UNQ8(v->pillh.x);
    uint32_t pc = (v->kind == V_CONFIRM && v->sel == 1) || (v->kind == V_DUPES && v->sel == 0) ? RED : S.accent;
    if (v->kind != V_LYRICS) rrect(4, y0 + py, LCD_W - 8, ph, has_card(v) && ph > 30 ? 12 : 8, pc, 256);
    int rh = row_h(v), first = MAX(0, (sc - header_h(v)) / rh - 2), last = MIN(v->n - 1, first + LCD_H / rh + 4);
    for (int i = first; i <= last; i++) {
        int top = row_top(v, i), h = row_hh(v, i);
        int d = ABS(py - top), t = 256 - CLAMP(d * 256 / rh, 0, 256);
        draw_row(v, i, y0 + top, h, t);
    }
    for (int k = 0; k < 10; k++) blend(0, LCD_H - 10 + k, LCD_W, 1, BG, k * 24);
    if (v->kind == V_EQ) {                          /* the curve stays, the presets slide under it */
        int ph2 = header_h(v);
        fill(0, SB_H, LCD_W, ph2, BG);
        for (int k = 0; k < 6; k++) blend(0, SB_H + ph2 + k, LCD_W, 1, BG, 200 - k * 33);
        draw_header(v, SB_H);
    }
}

/* ---------------------------------------------------------------- albums carousel */

static int pl(int ad, const int *tab)
{
    int k = MIN(ad >> 8, 2), f = ad - (k << 8);
    if (ad >= 768) return tab[3];
    return tab[k] + (((tab[k + 1] - tab[k]) * f) >> 8);
}

static void cover(view_t *v, int i, int pos)
{
    static const int size[4] = { 78, 52, 40, 32 }, off[4] = { 0, 62, 106, 140 }, alpha[4] = { 256, 160, 90, 0 };
    int dist = (i << 8) - pos, ad = ABS(dist);
    int s = pl(ad, size), o = pl(ad, off), a = pl(ad, alpha);
    if (a <= 0) return;
    int cx = LCD_W / 2 + (dist < 0 ? -o : o), x = cx - s / 2, y = 61 - s / 2;
    int r = s > 60 ? 9 : 6;
    if (ad < 200) shadow(x, y, s, s, r, (200 - ad) * 200 / 200);
    art_draw(album_at(v, i), x, y, s, r, a);
}

static void draw_albums(view_t *v)
{
    vgrad(0, 0, LCD_W, 112, mix(BG, S.glow, 80), BG, 256);
    fill(0, 112, LCD_W, LCD_H - 112, BG);
    if (!v->n) { text_center(&f_body, LCD_W / 2, 70, "No albums", 160, TXT3, 256); return; }
    int pos = v->pos.x, c = CLAMP((pos + 128) >> 8, 0, v->n - 1);
    for (int d = 3; d >= 1; d--) {
        if (c - d >= 0) cover(v, c - d, pos);
        if (c + d < v->n) cover(v, c + d, pos);
    }
    cover(v, c, pos);
    int a = 256 - CLAMP(ABS(pos - (c << 8)) * 2, 0, 256);
    int al = album_at(v, c);
    text_center(&f_body, LCD_W / 2, 116, lib_album(al), 160, TXT, a);
    char buf[2 * NAMEMAX + 16];
    if (v->arg < 0) catn(buf, lib_artist(lib_album_artist(al)));
    else num(buf, lib_album_year(al));
    text_center(&f_small, LCD_W / 2, 128, buf, 160, TXT2, a);
}

/* Typing a playlist's name: what's typed, and the characters to pick from,
 * gliding past a fixed highlight as the wheel turns */
static void draw_name(view_t *v)
{
    fill(0, 0, LCD_W, LCD_H, BG);
    int y0 = SB_H;
    text(&f_title, 12, y0 + 21, v->title, TXT, 256);
    if (v->cnt == N_SEARCH && S.name[0]) {
        char buf[24]; int c = search_count(S.name);
        if (c) cat(num(buf, c), " found"); else cat(buf, "None found");
        text_right(&f_small, LCD_W - 12, y0 + 20, buf, TXT2, 256);
    }
    rrect(8, y0 + 30, LCD_W - 16, 26, 8, SURF, 256);
    int empty = !S.name[0];
    const char *shown = empty ? S.name_hint : S.name;
    int w = text_w(&f_body, shown), x = 16;
    if (w > LCD_W - 36) x = LCD_W - 20 - w;                  /* the end of a long name stays in view */
    gfx_push();
    gfx_clip(12, y0 + 30, LCD_W - 24, 26);
    if (S.name_sel && !empty) rrect(x - 3, y0 + 35, w + 6, 17, 4, S.accent, 110);   /* selected */
    text(&f_body, x, y0 + 48, shown, empty ? TXT3 : TXT, 256);
    gfx_pop();
    if (!S.name_sel && (S.now / 530) & 1) rrect(empty ? 16 : MIN(x + w + 1, LCD_W - 18), y0 + 36, 2, 15, 1, S.accent, 256);

    /* the characters */
    int cy = y0 + 84, pos = v->pos.x;
    rrect(LCD_W / 2 - 15, cy - 17, 30, 30, 9, S.accent, 256);
    int c = CLAMP((pos + 128) >> 8, 0, v->n - 1);
    for (int i = MAX(0, c - 4); i <= MIN(v->n - 1, c + 4); i++) {
        int dist = (i << 8) - pos, ad = ABS(dist);
        int cx = LCD_W / 2 + dist * 26 / 256, a = CLAMP(256 - ad * 60 / 256, 0, 256);
        if (a <= 0 || cx < -10 || cx > LCD_W + 10) continue;
        uint32_t col = ad < 128 ? WHITE : TXT;
        char ch = ring[i];
        if (ch == 1) icon(I_CHECK, cx - 5, cy - 7, col, a);
        else if (ch == ' ') rrect(cx - 6, cy + 2, 12, 2, 1, col, a);
        else { char t[2] = { ch, 0 }; text(&f_title, cx - text_w(&f_title, t) / 2, cy + 5, t, col, a); }
    }
    const char *what = ring[c] == 1 ? "Done" : ring[c] == ' ' ? "Space" : 0;
    if (what) text_center(&f_small, LCD_W / 2, cy + 26, what, 80, TXT2, 256);

    /* the buttons */
    int hy = LCD_H - 6;
    icon(I_NEXT, 14, hy - 9, TXT3, 256); text(&f_small, 30, hy, "Add", TXT2, 256);
    icon(I_PREV, LCD_W / 2 + 4, hy - 9, TXT3, 256); text(&f_small, LCD_W / 2 + 20, hy, "Delete", TXT2, 256);
}

static void draw_view(view_t *v)
{
    if (v->kind == V_ALBUMS) draw_albums(v);
    else if (v->kind == V_NAME) draw_name(v);
    else draw_list(v);
}

/* ---------------------------------------------------------------- now playing */

static uint32_t song_id(void)
{
    uint32_t h = 2166136261u;
    for (const char *p = player_title(); *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    for (const char *p = player_album_name(); *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    return h;
}

static void ensure_backdrop(int visible)
{
    int al = player_album();
    uint32_t id = song_id();
    if (id != S.song) { S.song = id; S.track_t = S.now; }
    if (al == S.bd_album) return;
    art_backdrop_grid(al, bd_grid);
#ifndef ORBIT_LOWMEM
    if (visible) { for (int i = 0; i < LCD_W * LCD_H; i++) bd_old[i] = bd_new[i]; S.bd_t = S.now; }
    else S.bd_t = S.now - 10000;
    art_backdrop_draw(bd_grid, bd_new, 256);
#else
    S.bd_t = visible ? S.now : S.now - 10000;     /* no room for two: fade up from dark */
#endif
    S.bd_album = al;
}

static void draw_np(void)
{
    int fade = CLAMP((int)(S.now - S.bd_t) * 256 / 450, 0, 256);
#ifndef ORBIT_LOWMEM
    if (fade < 256) { image(bd_old, LCD_W, LCD_H, 0, 0, 0, 256); image(bd_new, LCD_W, LCD_H, 0, 0, 0, fade); }
    else image(bd_new, LCD_W, LCD_H, 0, 0, 0, 256);
#else
    art_backdrop_draw(bd_grid, 0, fade);          /* no room for two: fade up from dark */
#endif
    if (player_state() == PS_NONE) {               /* asked for, not going yet */
        text_center(&f_body, LCD_W / 2, 70, "Starting…", 160, RGB(220, 220, 228), 200);
        return;
    }
    int al = player_album();
    char buf[48];

    status_items(RGB(235, 235, 240));
    /* "3 of 12", or just "12 songs" when the player can't say where it is */
    int pos = player_pos(), cnt = player_count();
    char *d = buf;
    if (pos >= 0) { d = num(d, pos + 1); d = cat(d, " of "); num(d, cnt); }
    else { d = num(d, cnt); cat(d, cnt == 1 ? " song" : " songs"); }
    text_center(&f_small, LCD_W / 2, 11, buf, 80, RGB(225, 225, 232), 200);

    shadow(9, 22, 64, 64, 9, 190);
    art_draw(al, 9, 22, 64, 9, 256);
    int tx = 82, tw = LCD_W - tx - 7;
    marquee(&f_title, tx, 40, tw, player_title(), WHITE, 256, S.track_t);
    text_fit(&f_body, tx, 56, player_artist(), tw, RGB(228, 228, 236), 236);
    text_fit(&f_small, tx, 70, player_album_name(), tw, RGB(200, 200, 212), 200);
    int fx = tx;
    uint32_t ic = mix(S.accent, WHITE, 120);
    if (player_shuffle()) { icon(I_SHUFFLE, fx, 76, ic, 256); fx += 18; }
    if (player_repeat()) {
        icon(I_REPEAT, fx, 77, ic, 256);
        if (player_repeat() == PL_REPEAT_ONE) text(&f_small, fx + 13, 86, "1", ic, 256);
    }

    uint32_t len = player_length();
    uint32_t el = S.seeking ? S.seek_ms : S.scrub && S.scrub_moved ? S.scrub_ms : player_elapsed();
    int vb = UNQ8(S.volbar.x), sv = UNQ8(S.scrubv.x), pa = 256 - vb;
    int bx = 10, bw = LCD_W - 20, by = 101, th = 3 + (sv * 3 >> 8);
    int fw = frac(bw, el, len);
    if (pa > 0) {
        rrect(bx, by - th / 2, bw, th, 2, WHITE, 64 * pa >> 8);
        rrect(bx, by - th / 2, MAX(fw, th), th, 2, WHITE, 235 * pa >> 8);
        if (sv > 0) {
            int ks = 5 + (sv * 4 >> 8);
            rrect(bx + fw - ks / 2, by - ks / 2, ks, ks, ks / 2, WHITE, sv * pa >> 8);
        }
        mmss(buf, el);
        text(&f_small, bx, 120, buf, RGB(220, 220, 228), pa);
        buf[0] = '-'; mmss(buf + 1, len > el ? len - el : 0);
        text_right(&f_small, bx + bw, 120, buf, RGB(220, 220, 228), pa);
        int ta = (256 - sv) * pa >> 8;
        if (ta > 0) {
            icon(I_PREV, 54, 111, WHITE, ta * 200 >> 8);
            icon(player_state() == PS_PLAYING ? I_PAUSE_L : I_PLAY_L, 82, 109, WHITE, ta);
            icon(I_NEXT, 110, 111, WHITE, ta * 200 >> 8);
        }
        if (sv > 0) { mmss(buf, el); text_center(&f_body, LCD_W / 2, 121, buf, 80, WHITE, sv * pa >> 8); }
    }
    if (vb > 0) {
        icon(I_VOLUME, bx, by - 5, WHITE, vb);
        int vx = bx + 18, vw = bw - 18;
        rrect(vx, by - 2, vw, 5, 2, WHITE, 64 * vb >> 8);
        rrect(vx, by - 2, MAX(5, vw * player_volume() / 100), 5, 2, WHITE, 240 * vb >> 8);
        num(buf, player_volume());
        text_center(&f_small, LCD_W / 2, 120, buf, 40, RGB(220, 220, 228), vb);
    }
}

/* ---------------------------------------------------------------- overlays */

static void draw_overlays(void)
{
    int tp = UNQ8(S.toast.x);
    if (tp > 0) {
        int w = text_w(&f_small, S.toast_msg) + 32, x = (LCD_W - w) / 2, y = -24 + (tp * 42 >> 8);
        shadow(x, y, w, 21, 10, 160);
        rrect(x, y, w, 21, 10, RGB(44, 44, 54), 250);
        icon(S.toast_icon, x + 9, y + (21 - icon_h(S.toast_icon)) / 2, WHITE, 256);
        text(&f_small, x + 25, y + 14, S.toast_msg, WHITE, 256);
    }
    int lt = (int)(S.now - S.letter_t);
    if (S.letter[0] && lt < 800) {
        int a = lt < 500 ? 256 : 256 - (lt - 500) * 256 / 300;
        shadow(LCD_W / 2 - 27, 44, 54, 54, 14, a * 200 >> 8);
        rrect(LCD_W / 2 - 27, 44, 54, 54, 14, mix(RGB(40, 40, 50), S.accent, 40), a * 250 >> 8);
        int w = text_w(&f_huge, S.letter);
        text(&f_huge, LCD_W / 2 - w / 2, 84, S.letter, WHITE, a);
    }
}

/* The hold switch on: the time, the battery and the song, on black */
static void draw_lock(void)
{
    int a = (int)(S.now - S.hold_t);
    a = a >= 250 ? 256 : 16 + a * 240 / 250;
    blend(0, 0, LCD_W, LCD_H, RGB(8, 8, 12), a);
    icon(I_LOCK, LCD_W / 2 - 6, 7, DTXT2, a);
    char t[24], *d = num(t, S.clock_h);
    *d++ = ':'; if (S.clock_m < 10) *d++ = '0';
    num(d, S.clock_m);
    text(&f_huge, LCD_W / 2 - text_w(&f_huge, t) / 2, 60, t, WHITE, a);
    d = S.charging ? cat(t, "Charging · ") : t;
    cat(num(d, CLAMP(S.batt, 0, 100)), "%");
    text_center(&f_small, LCD_W / 2, 76, t, LCD_W - 20, S.charging ? RGB(60, 210, 100) : S.batt <= 20 ? RGB(255, 70, 60) : DTXT2, a);
    int st = player_state();
    if (st == PS_NONE) { text_center(&f_small, LCD_W / 2, 116, "Slide Hold off to unlock", LCD_W - 20, DTXT3, a); return; }
    int al = player_album();
    rrect(8, 88, LCD_W - 16, 38, 9, DSURF, a * 220 >> 8);
    art_draw(al, 12, 92, 30, 5, a);
    text_fit(&f_body, 50, 105, player_title(), LCD_W - 66, DTXT, a);
    text_fit(&f_small, 50, 119, al >= 0 ? lib_artist(lib_album_artist(al)) : "", LCD_W - 66, DTXT2, a);
    icon(st == PS_PLAYING ? I_PLAY_S : I_PAUSE_S, LCD_W - 19, 98, DTXT2, a);
}

/* ---------------------------------------------------------------- input */

static int held(void)
{
    if (!S.hold) return 0;
    return 1;                        /* the lock screen says why */
}

void orbit_wheel_touch(int pos)
{
    if (pos < 0) { if (S.wlast >= 0) S.lifted = 1; S.wlast = -1; return; }
    if (S.wlast >= 0) {
        int d = pos - S.wlast;
        if (d > WHEEL_STEPS / 2) d -= WHEEL_STEPS;
        if (d < -WHEEL_STEPS / 2) d += WHEEL_STEPS;
        S.wpend += d;
    }
    S.wlast = pos;
}

/* keys and scroll wheels: deliberate, DETENT positions a step */
void orbit_wheel_step(int steps) { S.wkeys += steps; }

/* The wheel in Now Playing sets the volume, or the place in the song while
 * scrubbing, a notch at a time: a notch is NOTCH positions of a finger (a
 * sixteenth of a turn) or one key or scroll step. A finger that hasn't moved
 * a whole notch since it touched does nothing at all, so resting a thumb on
 * the wheel, brushing it, or the wobble of pressing a button never changes
 * what you hear. */
static void np_wheel(int touch, int keys)
{
    int notches = keys / DETENT + (keys % DETENT ? (keys > 0 ? 1 : -1) : 0);
    S.np_acc += touch;
    if (S.np_acc >= NOTCH || S.np_acc <= -NOTCH) { notches += S.np_acc / NOTCH; S.np_acc = 0; }
    if (!notches) return;
    if (S.scrub) {
        int mult = S.vel > 150 ? MIN(256 * 10, 256 + (S.vel - 150) * 4) : 256;
        if (!S.scrub_moved) { S.scrub_moved = 1; S.scrub_ms = player_elapsed(); }
        int ms = (int)S.scrub_ms + ((notches * 3000 * mult) >> 8);
        S.scrub_ms = (uint32_t)CLAMP(ms, 0, (int)player_length());
        S.scrub_t = S.now;
        S.clicked = 1;
        return;
    }
    int before = player_volume();
    player_volume_step(notches);
    if (player_volume() != before) S.clicked = 1;
    S.vol_t = S.now;
    set(&S.volbar, Q8(256));
}

static void seek_cancel(void)
{
    if (S.seeking) set(&S.scrubv, 0);
    S.seeking = 0; S.hold_btn = 0;
}

static void scrub_end(int commit)
{
    if (commit && S.scrub_moved) player_seek(S.scrub_ms);
    S.scrub = 0; S.scrub_moved = 0;
    set(&S.scrubv, 0);
}

/* ---------------------------------------------------------------- films
 * A film fills the screen. ⏯ pauses it; ⏮ ⏭ go back 10 s and on 30 s, or
 * held, rewind and fast-forward with the picture moving; the wheel is the
 * volume, or after the centre button, the place in the film (the centre
 * again, or a pause, goes there). MENU stops, keeping your place for next
 * time. Any of them brings up the film's name and where it's got to. */
static struct {
    int on, i, paused, scrub, scrub_moved, seeking, hold_btn, acc, lost, drawn, was_over;
    uint32_t sub_h;
    uint32_t len, ms, scrub_ms, scrub_t, ui_t, vol_t, hold_t0, seek_ms, save_t, pend, pend_t;
} F;

static char *hmmss(char *d, uint32_t ms)
{
    uint32_t h = ms / 3600000;
    if (!h) return mmss(d, ms);
    d = num(d, (int)h); *d++ = ':';
    ms %= 3600000;
    if (ms < 600000) *d++ = '0';
    return mmss(d, ms);
}

static uint32_t film_sound_at(uint32_t ms) { int32_t s = (int32_t)ms - mv_delay(); return s > 0 ? (uint32_t)s : 0; }

static void film_open(int i)
{
    int size = 0;
    void *mem = plat_movie_mem(&size);
    if (!mem || plat_movie_open(i) || mv_open(mem, size)) {
        plat_movie_close();
        toast(I_FILM, "This film can't be played");
        return;
    }
    { unsigned char *p = (unsigned char *)&F; for (unsigned k = 0; k < sizeof F; k++) p[k] = 0; }
    F.on = 1; F.i = i; F.len = mv_len();
    uint32_t at = plat_movie_saved(i);
    if (at + MIN(5000u, F.len / 20) >= F.len) at = 0;
    F.ms = at; F.ui_t = S.now; F.save_t = S.now;
    if (at) { F.pend = at; F.pend_t = S.now; }
    mv_show(mv_frame_at(at));
    plat_movie_start(film_sound_at(at));
    seek_cancel(); S.play_down = 0; S.scrub = 0;
}

static void film_close(int finished)
{
    plat_movie_save(F.i, finished || F.ms + MIN(10000u, F.len / 20) >= F.len ? 0 : F.ms);   /* seen to the end: from the start next time */
    plat_movie_close();
    F.on = 0;
    if (top()->kind == V_MOVIES) fill_view(top());
}

static void film_jump(uint32_t ms)
{
    if (ms + 1000 > F.len) ms = F.len > 1000 ? F.len - 1000 : 0;
    if (plat_movie_seek(film_sound_at(ms))) { toast(I_FILM, "This Rockbox can't skip in films"); return; }
    F.ms = F.pend = ms; F.pend_t = S.now;
}

static void film_scrub_end(int go)
{
    if (go && F.scrub_moved) film_jump(F.scrub_ms);
    F.scrub = F.scrub_moved = 0;
}

static void film_button(int btn, int down)
{
    F.ui_t = S.now;
    if (btn == BTN_NEXT || btn == BTN_PREV) {
        if (down) { if (F.scrub) film_scrub_end(0); F.hold_btn = btn; F.hold_t0 = S.now; return; }
        if (btn != F.hold_btn) return;
        F.hold_btn = 0;
        if (F.seeking) { F.seeking = 0; film_jump(F.seek_ms); }
        else film_jump(btn == BTN_NEXT ? F.ms + 30000 : F.ms > 10000 ? F.ms - 10000 : 0);
        S.clicked = 1;
        return;
    }
    if (!down) return;
    switch (btn) {
    case BTN_PLAY:
        if (F.scrub) film_scrub_end(1);
        F.paused = !F.paused;
        plat_movie_pause(F.paused);
        break;
    case BTN_MENU:
        if (F.seeking) { F.seeking = 0; F.hold_btn = 0; }
        else if (F.scrub) film_scrub_end(0);
        else film_close(0);
        break;
    case BTN_SELECT:
        if (F.scrub) film_scrub_end(1);
        else { F.scrub = 1; F.scrub_moved = 0; F.scrub_ms = F.ms; F.scrub_t = S.now; F.acc = 0; }
        break;
    }
}

static void film_wheel(int touch, int keys)
{
    int notches = keys / DETENT + (keys % DETENT ? (keys > 0 ? 1 : -1) : 0);
    F.acc += touch;
    if (F.acc >= NOTCH || F.acc <= -NOTCH) { notches += F.acc / NOTCH; F.acc = 0; }
    if (!notches) return;
    F.ui_t = S.now;
    if (F.scrub) {
        int step = (int)CLAMP(F.len / 120, 5000u, 60000u);
        int mult = S.vel > 150 ? MIN(256 * 6, 256 + (S.vel - 150) * 3) : 256;
        int ms = (int)F.scrub_ms + notches * (step * mult >> 8);
        F.scrub_ms = (uint32_t)CLAMP(ms, 0, (int)F.len - 1000);
        F.scrub_moved = 1; F.scrub_t = S.now;
        S.clicked = 1;
        return;
    }
    int before = player_volume();
    player_volume_step(notches);
    if (player_volume() != before) S.clicked = 1;
    F.vol_t = S.now;
}

/* the words, over the picture's foot or under it, split to fit */
static void film_subtitle(const char *s, int pic_bottom, int bar)
{
    static char lines[4][96];
    int n = 0;
    while (*s && n < 4) {
        const char *e = s;
        while (*e && *e != '\n') e++;
        /* as many words as fit */
        while (s < e && n < 4) {
            const char *cut = e, *sp = 0;
            for (;;) {
                int len = (int)(cut - s);
                if (len > 95) len = 95;
                for (int q = 0; q < len; q++) lines[n][q] = s[q];
                lines[n][len] = 0;
                if (text_w(&f_small, lines[n]) <= LCD_W - 8 || cut == s) break;
                sp = 0;
                for (const char *q = s; q < cut - 1; q++) if (*q == ' ') sp = q;
                if (!sp) break;
                cut = sp;
            }
            n++;
            s = cut;
            while (s < e && *s == ' ') s++;
        }
        s = *e ? e + 1 : e;
    }
    if (!n) return;
    int lh = 12, below = LCD_H - pic_bottom - (bar ? 26 : 0);
    int y = below >= n * lh + 4 ? LCD_H - below + 2 : LCD_H - (bar ? 26 : 0) - n * lh - 3;
    for (int k = 0; k < n; k++, y += lh) {
        int w = text_w(&f_small, lines[k]);
        int x = (LCD_W - w) / 2;
        blend(x - 3, y, w + 6, lh, 0, 150);
        text(&f_small, x, y + 9, lines[k], WHITE, 256);
    }
}

static void film_frame(int dt)
{
    int32_t s = plat_movie_ms();
    if (s == -2) { film_close(1); return; }
    if (s >= 0) {
        int32_t at = s + mv_delay();
        uint32_t ms = at > 0 ? (uint32_t)at : 0;
        /* after a jump, the sound takes a moment to get there */
        if (F.pend && (ms + 700 >= F.pend && ms <= F.pend + 3000)) F.pend = 0;
        if (F.pend && S.now - F.pend_t > 6000) F.pend = 0;
        if (!F.pend) F.ms = MIN(ms, F.len);
    }
    if (F.hold_btn && !F.seeking && S.now - F.hold_t0 > SEEK_HOLD) { F.seeking = 1; F.seek_ms = F.ms; }
    if (F.seeking) {
        int ms = (int)(S.now - F.hold_t0), rate = ms < 2500 ? 8 : 32;
        int to = (int)F.seek_ms + dt * rate * (F.hold_btn == BTN_NEXT ? 1 : -1);
        F.seek_ms = (uint32_t)CLAMP(to, 0, (int)F.len - 1000);
        F.ui_t = S.now;
    }
    if (F.scrub && S.now - F.scrub_t > 3000) film_scrub_end(1);
    if (S.now - F.save_t > 30000) { F.save_t = S.now; plat_movie_save(F.i, F.ms); }
    int moving = F.seeking || (F.scrub && F.scrub_moved);
    uint32_t show = F.seeking ? F.seek_ms : F.scrub && F.scrub_moved ? F.scrub_ms : F.ms;
    int changed = mv_show(mv_frame_at(show));

    /* ORBIT runs every 10 ms through a film, so each frame's shown on time;
     * the screen's drawn only when there's something new on it */
    int ui = F.paused || F.scrub || F.seeking || S.now - F.ui_t < 3000;
    const char *sub = moving ? 0 : mv_sub(show);
    uint32_t sh = 0;
    for (const char *q = sub; q && *q; q++) sh = sh * 31 + (unsigned char)*q;
    int over = ui || S.now - F.vol_t < 1500 || UNQ8(S.toast.x) > 0 || (S.letter[0] && S.now - S.letter_t < 800)
            || (S.hold && (S.now - S.hold_t < 1500 || S.now - S.btn_t < 1500));
    if (F.drawn && !changed && !over && !F.was_over && sh == F.sub_h) { S.drew = 0; return; }
    F.drawn = 1; F.was_over = over; F.sub_h = sh;

    /* the picture */
    int w = mv_w(), h = mv_h(), x = (LCD_W - w) / 2, y = (LCD_H - h) / 2;
    fill(0, 0, LCD_W, LCD_H, 0);
    image(mv_pixels(), w, h, x, y, 0, 256);
    /* what it is and where it's got to */
    if (sub) film_subtitle(sub, y + h, ui);
    if (ui) {
        vgrad(0, 0, LCD_W, 26, 0, 0, 0);
        blend(0, 0, LCD_W, 22, 0, 150);
        text_fit(&f_small, 8, 14, plat_movie_name(F.i), LCD_W - 16, WHITE, 256);
        blend(0, LCD_H - 26, LCD_W, 26, 0, 170);
        char a[16], b[20];
        hmmss(a, show);
        b[0] = '-'; hmmss(b + 1, F.len > show ? F.len - show : 0);
        text(&f_small, 8, LCD_H - 5, a, DTXT, 256);
        text_right(&f_small, LCD_W - 8, LCD_H - 5, b, DTXT, 256);
        int bx = 8, bw = LCD_W - 16, by = LCD_H - 20;
        int pos = F.len ? frac(bw, show, F.len) : 0;
        rrect(bx, by, bw, 3, 1, RGB(90, 90, 100), 256);
        rrect(bx, by, MAX(3, pos), 3, 1, moving ? S.accent : WHITE, 256);
        if (F.scrub || F.seeking) rrect(bx + pos - 3, by - 2, 7, 7, 3, WHITE, 256);
        if (F.paused && !moving) {
            rrect(LCD_W / 2 - 16, LCD_H / 2 - 16, 32, 32, 16, 0, 150);
            icon(I_PAUSE_L, LCD_W / 2 - 6, LCD_H / 2 - 7, WHITE, 256);
        }
    }
    if (S.now - F.vol_t < 1500) {
        int vw = 100, vx = (LCD_W - vw) / 2, vy = LCD_H / 2 - 9;
        rrect(vx - 22, vy - 6, vw + 30, 16, 8, 0, 170);
        icon(I_VOLUME, vx - 17, vy - 3, WHITE, 256);
        rrect(vx, vy, vw, 4, 2, RGB(90, 90, 100), 256);
        rrect(vx, vy, MAX(4, vw * player_volume() / 100), 4, 2, WHITE, 256);
    }
    if (S.hold && (S.now - S.hold_t < 1500 || S.now - S.btn_t < 1500))
        icon(I_LOCK, LCD_W - 18, 4, WHITE, 230);
}

/* The buttons, the same everywhere:
 *   MENU      back (hold it: leave ORBIT)
 *   ⏮ ⏭       in lists: back, and open (the centre button's switch is the
 *             first thing to wear out on these iPods, so it's never needed);
 *             in Now Playing: previous and next song, or hold to rewind and
 *             fast-forward
 *   ⏯         play and pause; with nothing playing, carry on where you were.
 *             Hold it: the options for what's selected or playing (play
 *             next, delete, the sleep timer, switch off)
 *   centre    open; in Now Playing, move through the song with the wheel
 *             (press again to jump there, MENU to leave it be) */
void orbit_button(int btn, int down)
{
    if (btn == BTN_HOLD) {
        S.hold = down; S.hold_t = S.now;
        if (!down) toast(I_LOCK, "Unlocked");
        if (down) { seek_cancel(); S.play_down = 0; }   /* a button held as the switch went on */
        return;
    }
    if (down) S.buttons |= btn; else S.buttons &= ~btn;
    S.btn_t = S.now;
    if (S.hold) { if (down) held(); seek_cancel(); S.play_down = 0; return; }
    if (F.on) { film_button(btn, down); return; }
    int np = S.np_open;
    if (btn == BTN_PLAY) {
        /* acts when let go: a tap plays or pauses; held, the options came up */
        if (down) { S.play_down = 1; S.play_long = 0; S.play_t0 = S.now; }
        else if (S.play_down) { S.play_down = 0; if (!S.play_long) play_pressed(); }
        return;
    }
    if (!down) {
        /* ⏮ ⏭ in Now Playing act when let go: a tap skips, a hold seeks */
        if (btn == S.hold_btn) {
            S.hold_btn = 0;
            if (S.seeking) { player_seek(S.seek_ms); S.seeking = 0; set(&S.scrubv, 0); }
            else if (np && player_state() != PS_NONE) {
                if (btn == BTN_NEXT) player_next(); else player_prev();
            }
        }
        return;
    }
    switch (btn) {
    case BTN_MENU:
        if (np && S.seeking) seek_cancel();
        else if (np && S.scrub) scrub_end(0);
        else if (np) close_np();
        else back();
        break;
    case BTN_SELECT:
        if (!np) { finish_pop(); activate(top()); }
        else if (S.scrub) scrub_end(1);
        else if (player_state() != PS_NONE && !S.seeking) {
            S.scrub = 1; S.scrub_moved = 0; S.scrub_t = S.now; S.np_acc = 0;
            set(&S.scrubv, Q8(256)); set(&S.volbar, 0);
        }
        break;
    case BTN_NEXT:
    case BTN_PREV:
        if (np) { if (S.scrub) scrub_end(0); S.hold_btn = btn; S.hold_t0 = S.now; break; }
        finish_pop();
        if (btn == BTN_NEXT) activate(top());
        else if (top()->kind == V_NAME && S.name[0]) name_backspace();   /* ⏮ while typing: take a letter back */
        else back();
        break;
    }
}

/* ---------------------------------------------------------------- frame */

void orbit_set_clock(int h, int m) { S.clock_h = h; S.clock_m = m; }
void orbit_set_battery(int pct, int charging) { S.batt = pct; S.charging = charging; }
uint32_t orbit_now(void) { return S.now; }
void orbit_hint(const char *msg) { toast(I_INFO, msg); }

/* ---------------------------------------------------------------- the splash
 * ORBIT's mark on black: a planet in a tilted orbit, a moon on the ring,
 * and the name; and under it, what's happening. ORBIT's build of Rockbox
 * shows the same picture at power-on (made from this by tools/mkboot.c),
 * so the iPod goes from Apple's logo straight to ORBIT's. */
#define MARK_R   11                  /* the planet */
#define MARK_RX  27                  /* the ring, before it's tilted 20 degrees */
#define MARK_RY  8
#define MARK_C   240                 /* cos, sin 20 degrees (x256) */
#define MARK_S   88

/* how much of pixel (px, py), 0..16, is the planet (0), the ring behind it
 * (1) or the ring in front (2), around (cx, cy); 4x4 samples each */
static int mark_cover(int px, int py, int cx, int cy, int part)
{
    int n = 0;
    for (int sy = 0; sy < 4; sy++)
        for (int sx = 0; sx < 4; sx++) {
            int x = (px - cx) * 8 + sx * 2 + 1, y = (py - cy) * 8 + sy * 2 + 1;   /* eighths of a pixel */
            if (!part) { n += x * x + y * y <= MARK_R * MARK_R * 64; continue; }
            int u = (x * MARK_C + y * MARK_S) >> 8, v = (y * MARK_C - x * MARK_S) >> 8;
            if ((part == 1) != (v < 0)) continue;
            int ao = MARK_RX * 8 + 9, bo = MARK_RY * 8 + 9, ai = MARK_RX * 8 - 9, bi = MARK_RY * 8 - 9;
            /* inside the outer ellipse, outside the inner */
            long long uo = (long long)u * u * bo * bo + (long long)v * v * ao * ao,
                      ui = (long long)u * u * bi * bi + (long long)v * v * ai * ai;
            n += uo <= (long long)ao * ao * bo * bo && ui > (long long)ai * ai * bi * bi;
        }
    return n;
}

void orbit_splash(const char *msg)
{
    const int cx = LCD_W / 2, cy = 50;
    gfx_reset();
    fill(0, 0, LCD_W, LCD_H, RGB(0, 0, 0));
    for (int part = 1; part <= 2; part++) {
        if (part == 2)                                   /* the planet, lit from above */
            for (int y = cy - MARK_R - 1; y <= cy + MARK_R; y++)
                for (int x = cx - MARK_R - 1; x <= cx + MARK_R; x++) {
                    int c = mark_cover(x, y, cx, cy, 0);
                    if (c) blend(x, y, 1, 1, mix(RGB(120, 176, 255), RGB(52, 70, 210), (y - cy + MARK_R) * 256 / (2 * MARK_R)), c * 16);
                }
        for (int y = cy - 20; y <= cy + 20; y++)
            for (int x = cx - 30; x <= cx + 30; x++) {
                int c = mark_cover(x, y, cx, cy, part);
                if (c) blend(x, y, 1, 1, RGB(236, 238, 255), c * 15);
            }
    }
    /* a moon on the ring, in front: (u, v) = (23, 4) tilted back */
    {
        const int mx = cx * 8 + (23 * 8 * MARK_C - 4 * 8 * MARK_S) / 256, my = cy * 8 + (23 * 8 * MARK_S + 4 * 8 * MARK_C) / 256;
        for (int y = my / 8 - 4; y <= my / 8 + 4; y++)
            for (int x = mx / 8 - 4; x <= mx / 8 + 4; x++) {
                int n = 0;
                for (int sy = 0; sy < 4; sy++)
                    for (int sx = 0; sx < 4; sx++) {
                        int dx = x * 8 + sx * 2 + 1 - mx, dy = y * 8 + sy * 2 + 1 - my;
                        n += dx * dx + dy * dy <= 3 * 3 * 64;
                    }
                if (n) blend(x, y, 1, 1, RGB(255, 74, 120), n * 16);
            }
    }
    text(&f_title, cx - text_w(&f_title, "Orbit") / 2, 96, "Orbit", WHITE, 256);
    if (msg && *msg) text(&f_small, cx - text_w(&f_small, msg) / 2, 118, msg, TXT2, 256);
}

/* the last message shown, and how many there have been (for tests) */
int orbit_toast(const char **msg) { *msg = S.toast_msg; return S.toast_n; }

/* Where the UI is, in words: "view|row|label|np", e.g. "Albums|9|Night Ferry|0".
 * For automated tests; nothing on the iPod calls it. */
const char *orbit_where(void)
{
    static char buf[2 * NAMEMAX + 32];
    char tmp[24];
    view_t *v = top();
    const char *label = "";
    int sel = v->sel;
    if (v->n > 0) switch (v->kind) {
    case V_HOME:     label = sel < v->had_card ? "Now Playing" : home_items[sel - v->had_card].label; break;
    case V_ALBUMS:   label = lib_album(album_at(v, sel)); break;
    case V_TRACKS:   label = lib_track(v->ids[sel]); break;
    case V_LYRICS:   label = lyr_line[sel]; break;
    case V_RESULTS:  label = sel < v->cnt ? lib_artist(v->ids[sel]) : sel < v->cnt + v->pi ? lib_album(v->ids[sel])
                           : lib_track(v->ids[sel]); break;
    case V_SETTINGS: label = setting_names[v->ids[sel]]; break;
    case V_OPTIONS:  label = opt_label(v, v->ids[sel]); break;
    case V_PLAYLISTS: label = sel ? pl_name(pl_at(sel)) : "New Playlist…"; break;
    case V_PLAYLIST: label = lib_track(pl_song(v, sel)); break;
    case V_UPNEXT:   { const char *nm = ""; int t = player_upnext(sel, &nm); label = t >= 0 ? lib_track(t) : nm; break; }
    case V_ADDTO:    label = sel ? pl_name(v->ids[sel]) : "New Playlist…"; break;
    case V_EQ:       label = sel ? eq_names[sel - 1] : "Off"; break;
    case V_NAME:     label = S.name; break;
    case V_SLEEP: case V_RATE: num(tmp, v->ids[sel]); label = tmp; break;
    case V_CONFIRM:  label = sel ? "Delete" : "Cancel"; break;
    case V_DUPES:    label = sel ? lib_track(picked_at(sel - 1)) : "Delete"; break;
    default:         label = row_name(v, sel); if (!label) label = ""; break;
    }
    if (F.on) {                     /* a film: where it is, in seconds */
        char *d = cat(buf, "Film|"); d = num(d, (int)(F.ms / 1000));
        d = cat(d, "|"); d = catn(d, plat_movie_name(F.i)); cat(d, F.paused ? "|3" : "|2");   /* (2 playing, 3 paused) */
        return buf;
    }
    char *d = catn(buf, v->title ? v->title : ""); d = cat(d, "|"); d = num(d, sel);
    d = cat(d, "|"); d = catn(d, label); d = cat(d, S.np_open ? "|1" : "|0");
    return buf;
}

/* ORBIT's own settings, packed: bit 8 says they're there */
uint32_t orbit_prefs(void)
{
    return 0x100u | (uint32_t)S.accent_mode | (uint32_t)S.click_sound << 4 | (uint32_t)S.reduce << 5 | (uint32_t)light << 6;
}

void orbit_set_prefs(uint32_t p)
{
    if (!(p & 0x100)) return;
    S.accent_mode = (int)(p & 7) % 6;
    S.click_sound = (int)(p >> 4 & 1);
    S.reduce = (int)(p >> 5 & 1);
    light = (int)(p >> 6 & 1);
}

void orbit_art_ready(int al)
{
    if (al >= 0 && al < ORBIT_MAX_ALBUMS) accent_cache[al] = 0;
    if (al == S.bd_album) S.bd_album = -2;          /* rebuild the backdrop with the real cover */
}

static int cmp_title(int a, int b)
{
    const unsigned char *x = (const unsigned char *)lib_track(a), *y = (const unsigned char *)lib_track(b);
    for (;; x++, y++) {
        int p = *x >= 'a' && *x <= 'z' ? *x - 32 : *x, q = *y >= 'a' && *y <= 'z' ? *y - 32 : *y;
        if (p != q || !p) return p - q;
    }
}

void orbit_init(void)
{
    S.wlast = -1; S.click_sound = 1; S.batt = 80; S.clock_h = 9; S.clock_m = 41;
    S.bd_album = -2; S.song = 1;
    S.accent = S.acc_to = S.acc_from = DEFAULT_ACCENT;
    S.autostart = plat_autostart(-1);
    S.eq = plat_eq(-1);
    S.speaker = plat_speaker(-1);
    S.crossfade = plat_crossfade(-1);
    S.soundcheck = plat_soundcheck(-1);
    spring_init(&S.np, 0, SPR_SHEET);
    spring_init(&S.volbar, 0, SPR_SNAPPY);
    spring_init(&S.scrubv, 0, SPR_PILL);
    spring_init(&S.toast, 0, SPR_PILL);
    spring_init(&tr, Q8(256), SPR_SHEET);
    sort_titles();
    push(V_HOME, 0);
}

/* every song, by title, for Songs and Shuffle All */
static void sort_titles(void)
{
    int n = n_titles = MIN(lib_tracks(), ORBIT_MAX_TRACKS);
    pk_i = -1; n_books = -1;
    for (int i = 0; i < n; i++) all_by_title[i] = i;
    /* heapsort: in place, O(n log n), fine for a few thousand titles on an ARM9 */
    int *a = all_by_title;
    for (int start = n / 2 - 1, end = n - 1; end > 0;) {
        int root;
        if (start >= 0) root = start--;
        else { int t = a[0]; a[0] = a[end]; a[end] = t; end--; root = 0; }
        for (;;) {
            int c = 2 * root + 1;
            if (c > end) break;
            if (c + 1 <= end && cmp_title(a[c], a[c + 1]) < 0) c++;
            if (cmp_title(a[root], a[c]) >= 0) break;
            int t = a[root]; a[root] = a[c]; a[c] = t; root = c;
        }
    }
}

int orbit_drew(void) { return S.drew; }

void orbit_frame(uint32_t now)
{
    S.drew = 1;
    int dt = S.last ? (int)(now - S.last) : 16;
    dt = CLAMP(dt, 0, 100);
    S.last = S.now = now;
    int steps = (S.acc_ms + dt) / 4;
    S.acc_ms = (S.acc_ms + dt) % 4;

    player_tick();

    /* wheel: velocity first (it drives acceleration), then route */
    int w = S.wpend, k = S.wkeys; S.wpend = S.wkeys = 0;
    if (dt > 0) {
        int inst = ABS(w + k) * 1000 / dt;
        S.vel = w || k ? (S.vel + inst * 2) / 3 : S.vel * 3 / 4;
    }
    /* a thumb on the wheel moves a little as it presses a button: not a turn */
    if (S.buttons || S.now - S.btn_t < QUIET) { w = 0; S.np_acc = 0; top()->acc = 0; }
    if ((w || k) && held()) w = k = 0;
    if (w || k) {
        if (F.on) film_wheel(w, k);
        else if (S.np_open) np_wheel(w, k);
        else { finish_pop(); list_wheel(top(), w + k); }
    }
    if (S.lifted) {                    /* a finger let go: part-turns don't carry over */
        S.lifted = 0; S.np_acc = 0; top()->acc = 0;
    }
    /* ⏯ held: the options (it does nothing more when let go) */
    if (S.play_down && !S.play_long && S.now - S.play_t0 >= PLAY_HOLD) {
        S.play_long = 1;
        open_options();
    }
    if (S.click2_t && (int32_t)(S.now - S.click2_t) >= 0) { S.clicked = 1; S.click2_t = 0; }
    if (S.clicked && S.click_sound) plat_click();
    S.clicked = 0;

    /* ⏮ ⏭ held in Now Playing: rewind and fast-forward, faster after 2 s */
    if (S.hold_btn && S.np_open) {
        int ms = (int)(S.now - S.hold_t0);
        if (!S.seeking && ms > SEEK_HOLD && player_state() != PS_NONE) {
            S.seeking = 1; S.seek_ms = player_elapsed();
            set(&S.scrubv, Q8(256)); set(&S.volbar, 0);
        }
        if (S.seeking) {
            int rate = ms < 2500 ? 6 : 20, len = (int)player_length();
            int to = (int)S.seek_ms + dt * rate * (S.hold_btn == BTN_NEXT ? 1 : -1);
            S.seek_ms = (uint32_t)CLAMP(to, 0, MAX(0, len - 1000));
        }
    }

    if (top()->kind == V_LYRICS && !popping) lyrics_follow(top(), 0);

    /* Up Next as it changes: a song ends, or one's added */
    if (top()->kind == V_UPNEXT && !popping && player_upnext_count() != top()->cnt) {
        view_t *v = top();
        int sel = v->sel;
        fill_view(v);
        select_row(v, sel);
    }

    /* home grows a now-playing card the moment something plays */
    view_t *home = &vs[0];
    int hc = player_state() != PS_NONE;
    if (!hc && S.np_open && S.now - S.np_t > 2500) close_np();   /* the music stopped */
    if (hc != home->had_card) {
        home->had_card = hc; home->n = HOME_N + hc;
        home->sel = CLAMP(home->sel + (hc ? 1 : -1), 0, home->n - 1);
        if (hc) home->sel = 0;
        spring_snap(&home->pill, Q8(row_top(home, home->sel)));
        spring_snap(&home->pillh, Q8(row_hh(home, home->sel)));
    }

    /* timers */
    if (S.toast.target && S.now - S.toast_t > 1600) set(&S.toast, 0);
    if (S.volbar.target && S.now - S.vol_t > 1400) set(&S.volbar, 0);
    if (S.scrub && S.now - S.scrub_t > 2500) scrub_end(1);   /* jumps only if the wheel moved it */

    /* accent colour follows the music (or the chosen preset) */
    int playing_al = player_album();
    uint32_t want = S.accent_mode ? presets[S.accent_mode]
                  : playing_al >= 0 ? (uint32_t)album_accent(playing_al) : DEFAULT_ACCENT;
    if (want != S.acc_to) { S.acc_from = S.accent; S.acc_to = want; S.acc_t = S.now; }
    int at = S.reduce ? 256 : CLAMP((int)(S.now - S.acc_t) * 256 / 500, 0, 256);
    S.accent = mix(S.acc_from, S.acc_to, ease_out(at));
    int gt = S.reduce ? 256 : CLAMP((int)(S.now - S.glow_t) * 256 / 350, 0, 256);
    S.glow = mix(S.glow_from, S.glow_to, ease_out(gt));

    /* springs */
    for (int i = MAX(0, depth - 2); i < depth; i++) {
        view_t *v = &vs[i];
        retarget(v);
        spring_step(&v->scroll, steps); spring_step(&v->pill, steps);
        spring_step(&v->pillh, steps); spring_step(&v->pos, steps);
        for (int k = 0; k < MAXSET; k++) spring_step(&v->knob[k], steps);
    }
    spring_step(&tr, steps); spring_step(&S.np, steps); spring_step(&S.volbar, steps);
    spring_step(&S.scrubv, steps); spring_step(&S.toast, steps);
    if (popping && tr.x <= 0) finish_pop();

    /* draw */
    gfx_reset();
    if (F.on) {
        film_frame(dt);
        if (F.on) { if (S.drew) draw_overlays(); return; }
    }
    int npp = UNQ8(S.np.x);
    ensure_backdrop(npp > 0);
    if (npp < 256) {
        int p = UNQ8(tr.x);
        view_t *v = top();
        if (depth >= 2 && p < 256) {
            view_t *u = &vs[depth - 2];
            gfx_push(); gfx_translate(-(p * 60 >> 8), 0); draw_view(u); gfx_pop();
            blend(0, 0, LCD_W, LCD_H, 0, p * 110 >> 8);
            int x = LCD_W - (LCD_W * p >> 8);
            for (int k = 1; k <= 4; k++) blend(x - k, 0, 1, LCD_H, 0, (5 - k) * 18 * p >> 8);
            gfx_push(); gfx_translate(x, 0); draw_view(v); gfx_pop();
            status_bar(u->title, title_alpha(u) * (256 - p) >> 8, v->title, title_alpha(v) * p >> 8);
        } else {
            draw_view(v);
            status_bar(v->title, title_alpha(v), 0, 0);
        }
    }
    if (npp > 0) {
        if (npp < 256) blend(0, 0, LCD_W, LCD_H, 0, npp * 140 >> 8);
        gfx_push();
        gfx_translate(0, LCD_H - (LCD_H * npp >> 8));
        for (int k = 1; k <= 5; k++) blend(0, -k, LCD_W, 1, 0, (6 - k) * 22);
        gfx_clip(0, 0, LCD_W, LCD_H);
        draw_np();
        gfx_pop();
    }
    if (S.hold) draw_lock();
    draw_overlays();
}
