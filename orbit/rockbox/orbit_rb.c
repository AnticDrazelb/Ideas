/* ORBIT on the iPod: the Rockbox plugin that hosts the core.
 *
 * Rockbox keeps doing everything underneath — storage, the database, decoding,
 * the audio codec, USB, power. This file is the seam: it reads the wheel and
 * buttons, copies ORBIT's framebuffer to the LCD, serves the library out of
 * the tag database, drives Rockbox's playlist and playback engine, and loads
 * cover art (folder images or JPEGs embedded in the tracks) into a small cache.
 *
 * Leave ORBIT: hold MENU for a second. Playback carries on.
 */
#include "plugin.h"
#include "lib/pluginlib_exit.h"

#include "orbit.h"
#include "lib.h"
#include "player.h"
#include "plat.h"

extern uint16_t fb[];

#define MS(t) ((uint32_t)(t) * (1000 / HZ))

/* the core's tables are sized by these too (see orbit.make) */
#ifndef ORBIT_MAX_TRACKS
#define ORBIT_MAX_TRACKS 4000
#endif
#ifndef ORBIT_MAX_ALBUMS
#define ORBIT_MAX_ALBUMS 1024
#endif
#define MAX_ARTISTS ORBIT_MAX_ALBUMS

/* ------------------------------------------------------------------ memory */

/* Everything sized at run time comes out of what's left of the plugin buffer
 * once ORBIT's own code and statics are loaded. */
static unsigned char *pool;
static size_t pool_left;

static void *take(size_t n)
{
    n = (n + 3) & ~(size_t)3;
    if (n > pool_left) return NULL;
    void *p = pool;
    pool += n; pool_left -= n;
    return p;
}

/* ------------------------------------------------------------------ library */

struct trk { int32_t idx; uint32_t title; uint32_t ms; uint16_t album; uint16_t no; };
struct alb { uint32_t title; uint16_t artist; uint16_t year; int32_t first; };

static struct trk *trk;  static int ntrk, maxtrk;
static struct alb *alb;  static int nalb, maxalb;
static uint32_t *art_name; static int nart, maxart;      /* artist name offsets */
static char *str; static uint32_t str_used, str_max;
static int *qbuf;                                         /* scratch for building queues */
static bool lib_truncated;

static uint32_t intern(const char *s)
{
    size_t n = rb->strlen(s) + 1;
    if (str_used + n > str_max) return 0;                 /* offset 0 is "" */
    uint32_t off = str_used;
    rb->memcpy(str + off, s, n);
    str_used += n;
    return off;
}

static int find_or_add_artist(const char *name)
{
    for (int i = nart - 1; i >= 0; i--)                   /* recent first: tracks come grouped */
        if (!rb->strcmp(str + art_name[i], name)) return i;
    if (nart >= maxart) return 0;
    art_name[nart] = intern(name);
    return nart++;
}

static int find_or_add_album(const char *title, int artist, int year)
{
    for (int i = nalb - 1; i >= 0; i--)
        if (alb[i].artist == artist && !rb->strcmp(str + alb[i].title, title)) return i;
    if (nalb >= maxalb) return 0;
    alb[nalb] = (struct alb){ intern(title), (uint16_t)artist, (uint16_t)year, -1 };
    return nalb++;
}

static bool untagged(const char *s) { return !*s || !rb->strcmp(s, "<Untagged>"); }

/* Sort helpers: the UI lists artists and albums in id order, so ids are
 * assigned alphabetically once the whole library is read. */
static int remap[ORBIT_MAX_ALBUMS];

static int cmpi(const char *a, const char *b) { return rb->strcasecmp(a, b); }

static void sort_ids(int n, int (*cmp)(int, int), int *order)
{
    for (int i = 0; i < n; i++) order[i] = i;
    for (int gap = n / 2; gap > 0; gap /= 2)              /* shell sort: small, no recursion */
        for (int i = gap; i < n; i++)
            for (int j = i - gap; j >= 0 && cmp(order[j], order[j + gap]) > 0; j -= gap) {
                int t = order[j]; order[j] = order[j + gap]; order[j + gap] = t;
            }
}
static int cmp_artist(int a, int b) { return cmpi(str + art_name[a], str + art_name[b]); }
static int cmp_album(int a, int b)  { return cmpi(str + alb[a].title, str + alb[b].title); }

static void build_library(void)
{
    static struct tagcache_search tcs;
    static char buf[TAGCACHE_BUFSZ], title[TAGCACHE_BUFSZ], album[TAGCACHE_BUFSZ], artist[TAGCACHE_BUFSZ];
    str_used = 1; str[0] = 0;
    if (!rb->tagcache_search(&tcs, tag_filename)) return;
    long shown = 0;
    while (rb->tagcache_get_next(&tcs, buf, sizeof buf)) {
        if (ntrk >= maxtrk || str_used + 3 * TAGCACHE_BUFSZ > str_max) { lib_truncated = true; break; }
        int idx = tcs.idx_id;
        const char *base = rb->strrchr(buf, '/');
        rb->strlcpy(title, base ? base + 1 : buf, sizeof title);
        if (rb->tagcache_retrieve(&tcs, idx, tag_title, buf, sizeof buf) && !untagged(buf))
            rb->strlcpy(title, buf, sizeof title);
        if (!rb->tagcache_retrieve(&tcs, idx, tag_album, album, sizeof album) || untagged(album))
            rb->strlcpy(album, "Unknown Album", sizeof album);
        if (!rb->tagcache_retrieve(&tcs, idx, tag_albumartist, artist, sizeof artist) || untagged(artist))
            if (!rb->tagcache_retrieve(&tcs, idx, tag_artist, artist, sizeof artist) || untagged(artist))
                rb->strlcpy(artist, "Unknown Artist", sizeof artist);
        int disc = rb->tagcache_get_numeric(&tcs, tag_discnumber);
        int no = rb->tagcache_get_numeric(&tcs, tag_tracknumber);
        int year = rb->tagcache_get_numeric(&tcs, tag_year);
        long len = rb->tagcache_get_numeric(&tcs, tag_length);
        int a = find_or_add_artist(artist);
        int al = find_or_add_album(album, a, year > 0 ? year : 0);
        trk[ntrk] = (struct trk){ idx, intern(title), len > 0 ? (uint32_t)len : 0, (uint16_t)al,
                                  (uint16_t)((disc > 1 ? disc * 100 : 0) + (no > 0 ? no : 0)) };
        ntrk++;
        if (*rb->current_tick - shown > HZ / 4) {
            rb->splashf(0, "Reading your library… %d", ntrk);
            shown = *rb->current_tick;
        }
    }
    rb->tagcache_search_finish(&tcs);

    /* alphabetical ids for artists and albums */
    int *order = qbuf;
    sort_ids(nart, cmp_artist, order);
    static uint32_t tmp_name[MAX_ARTISTS];
    for (int i = 0; i < nart; i++) { tmp_name[i] = art_name[order[i]]; remap[order[i]] = i; }
    for (int i = 0; i < nart; i++) art_name[i] = tmp_name[i];
    for (int i = 0; i < nalb; i++) alb[i].artist = (uint16_t)remap[alb[i].artist];

    sort_ids(nalb, cmp_album, order);
    struct alb *sorted = (struct alb *)(qbuf + maxtrk);   /* qbuf has room for both */
    for (int i = 0; i < nalb; i++) { sorted[i] = alb[order[i]]; remap[order[i]] = i; }
    rb->memcpy(alb, sorted, nalb * sizeof *alb);
    for (int t = 0; t < ntrk; t++) {
        trk[t].album = (uint16_t)remap[trk[t].album];
        if (alb[trk[t].album].first < 0) alb[trk[t].album].first = t;
    }
}

int lib_artists(void)          { return nart; }
const char *lib_artist(int a)  { return a >= 0 && a < nart ? str + art_name[a] : "Unknown Artist"; }
int lib_albums(void)           { return nalb; }
const char *lib_album(int al)  { return al >= 0 && al < nalb ? str + alb[al].title : "Unknown Album"; }
int lib_album_artist(int al)   { return al >= 0 && al < nalb ? alb[al].artist : -1; }
int lib_album_year(int al)     { return al >= 0 && al < nalb ? alb[al].year : 0; }
int lib_tracks(void)           { return ntrk; }
const char *lib_track(int t)   { return t >= 0 && t < ntrk ? str + trk[t].title : ""; }
int lib_track_album(int t)     { return t >= 0 && t < ntrk ? trk[t].album : -1; }
int lib_track_no(int t)        { return t >= 0 && t < ntrk ? trk[t].no % 100 : 0; }
uint32_t lib_track_ms(int t)   { return t >= 0 && t < ntrk ? trk[t].ms : 0; }

int lib_artist_albums(int a, int *out, int max)
{
    int n = 0;
    for (int al = 0; al < nalb && n < max; al++) if (alb[al].artist == a) out[n++] = al;
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && alb[out[j - 1]].year > alb[out[j]].year; j--) {
            int t = out[j]; out[j] = out[j - 1]; out[j - 1] = t;
        }
    return n;
}

int lib_album_tracks(int al, int *out, int max)
{
    int n = 0;
    for (int t = 0; t < ntrk && n < max; t++) if (trk[t].album == al) out[n++] = t;
    for (int i = 1; i < n; i++)                           /* by disc, then track number */
        for (int j = i; j > 0 && trk[out[j - 1]].no > trk[out[j]].no; j--) {
            int t = out[j]; out[j] = out[j - 1]; out[j - 1] = t;
        }
    return n;
}

/* the path of a track, for the playlist and for finding its cover */
static struct tagcache_search path_tcs;
static bool path_open;

static bool track_path(int t, char *buf, int len)
{
    if (!path_open) {
        if (!rb->tagcache_search(&path_tcs, tag_filename)) return false;
        path_open = true;
    }
    return rb->tagcache_retrieve(&path_tcs, trk[t].idx, tag_filename, buf, len);
}
static void path_done(void) { if (path_open) rb->tagcache_search_finish(&path_tcs); path_open = false; }

/* ------------------------------------------------------------------ playback */

static int shuffle_on, vol_pct = 50;
static char cur_path[MAX_PATH];
static int cur_track = -1;
static long resolved_at = -1;

static struct mp3entry *current(void)
{
    if (!(rb->audio_status() & AUDIO_STATUS_PLAY)) return NULL;
    return rb->audio_current_track();
}

/* Which library track is Rockbox playing? Asked once per frame at most, and
 * only searched for when the file changes — which also covers playback that
 * was started outside ORBIT. */
int player_track(void)
{
    if (resolved_at == *rb->current_tick) return cur_track;
    resolved_at = *rb->current_tick;
    struct mp3entry *id3 = current();
    if (!id3) { cur_track = -1; cur_path[0] = 0; return -1; }
    if (!rb->strcmp(id3->path, cur_path)) return cur_track;
    rb->strlcpy(cur_path, id3->path, sizeof cur_path);
    cur_track = -1;
    if (id3->tagcache_idx > 0)
        for (int t = 0; t < ntrk; t++) if (trk[t].idx == id3->tagcache_idx - 1) { cur_track = t; break; }
    if (cur_track < 0 && id3->title)
        for (int t = 0; t < ntrk && cur_track < 0; t++)
            if (!rb->strcmp(str + trk[t].title, id3->title) &&
                (!id3->album || !rb->strcmp(str + alb[trk[t].album].title, id3->album)))
                cur_track = t;
    return cur_track;
}

int player_playing(void) { int s = rb->audio_status(); return (s & AUDIO_STATUS_PLAY) && !(s & AUDIO_STATUS_PAUSE); }
int player_pos(void)     { return MAX(0, rb->playlist_get_display_index() - 1); }
int player_count(void)   { return rb->playlist_amount(); }
uint32_t player_elapsed(void) { struct mp3entry *i = current(); return i ? i->elapsed : 0; }
uint32_t player_length(void)  { struct mp3entry *i = current(); return i ? i->length : 0; }
void player_seek(uint32_t ms) { if (current()) rb->audio_ff_rewind(ms); }
void player_tick(void) {}
int  player_shuffle(void) { return shuffle_on; }
void player_set_shuffle(int on) { shuffle_on = on; }

int player_repeat(void)
{
    int m = rb->global_settings->repeat_mode;
    return m == REPEAT_ONE ? PL_REPEAT_ONE : m == REPEAT_ALL ? PL_REPEAT_ALL : PL_REPEAT_OFF;
}
void player_set_repeat(int mode)
{
    rb->global_settings->repeat_mode = mode == PL_REPEAT_ONE ? REPEAT_ONE : mode == PL_REPEAT_ALL ? REPEAT_ALL : REPEAT_OFF;
    if (current()) rb->audio_flush_and_reload_tracks();
}

/* ORBIT's 0-100 % spans the player's range in dB, up to your volume limit */
static void vol_range(int *lo, int *hi)
{
    *lo = rb->sound_min(SOUND_VOLUME);
    *hi = rb->sound_max(SOUND_VOLUME);
    int lim = rb->global_settings->volume_limit;
    if (lim > *lo && lim < *hi) *hi = lim;
}

int player_volume(void) { return vol_pct; }
void player_set_volume(int pct)
{
    vol_pct = pct < 0 ? 0 : pct > 100 ? 100 : pct;
    int lo, hi;
    vol_range(&lo, &hi);
    int v = lo + (hi - lo) * vol_pct / 100;
    rb->global_status->volume = v;
    rb->sound_set(SOUND_VOLUME, v);
}

void player_toggle(void)
{
    int s = rb->audio_status();
    if (s & AUDIO_STATUS_PLAY) { if (s & AUDIO_STATUS_PAUSE) rb->audio_resume(); else rb->audio_pause(); }
    else if (rb->playlist_amount() > 0) rb->playlist_start(0, 0, 0);
}

void player_next(void) { if (current()) rb->audio_next(); }
void player_prev(void)
{
    struct mp3entry *i = current();
    if (!i) return;
    if (i->elapsed > 3000) rb->audio_ff_rewind(0);
    else rb->audio_prev();
}

/* ORBIT shuffles the queue itself before handing it over, so Rockbox's
 * playlist order is exactly the order ORBIT shows. */
void player_play(const int *ids, int n, int first)
{
    if (n <= 0) return;
    n = MIN(n, maxtrk);
    for (int i = 0; i < n; i++) qbuf[i] = ids[i];
    if (first < 0) first = shuffle_on ? rb->rand() % n : 0;
    int start = first;
    if (shuffle_on) {
        int t = qbuf[0]; qbuf[0] = qbuf[first]; qbuf[first] = t;
        for (int i = n - 1; i > 1; i--) {
            int j = 1 + rb->rand() % i;
            t = qbuf[i]; qbuf[i] = qbuf[j]; qbuf[j] = t;
        }
        start = 0;
    }
    if (rb->playlist_create(NULL, NULL) != 0) return;
    static char path[MAX_PATH];
    long shown = *rb->current_tick;
    for (int i = 0; i < n; i++) {
        if (track_path(qbuf[i], path, sizeof path))
            rb->playlist_insert_track(NULL, path, PLAYLIST_INSERT_LAST, false, false);
        else if (i <= start && start > 0) start--;
        if ((i & 31) == 31) {
            rb->yield();
            if (n > 200 && *rb->current_tick - shown > HZ / 4) {
                rb->splashf(0, "Queueing %d of %d…", i + 1, n);
                shown = *rb->current_tick;
            }
        }
    }
    path_done();
    rb->playlist_sync(NULL);
    rb->playlist_start(start, 0, 0);
    cur_path[0] = 0; resolved_at = -1;
}

void plat_click(void) { rb->beep_play(4000, 2, 1200); }

/* the core's sim-only transport hooks, unused here */
void plat_audio_start(int t) { (void)t; }
void plat_audio_pause(int p) { (void)p; }
uint32_t plat_audio_elapsed(void) { return 0; }
void plat_audio_seek(uint32_t ms) { (void)ms; }
int plat_audio_ended(void) { return 0; }
void plat_audio_volume(int pct) { (void)pct; }

/* ------------------------------------------------------------------ cover art */

#define ART_SLOTS 10
#define ART_BYTES (ART * ART * 2)
#define CACHE_DIR ROCKBOX_DIR "/orbit"

static uint16_t *art_px[ART_SLOTS];
static int art_al[ART_SLOTS];
static unsigned art_use[ART_SLOTS], art_clock;
static unsigned char *art_state;          /* per album: 0 unknown, 1 wanted, 2 none */
static unsigned char *decode_buf; static size_t decode_size;
static int want[8], nwant;

const uint16_t *lib_album_art(int al)
{
    if (al < 0 || al >= nalb) return NULL;
    for (int i = 0; i < ART_SLOTS; i++)
        if (art_al[i] == al) { art_use[i] = ++art_clock; return art_px[i]; }
    if (art_state[al] == 0) {                 /* remember the most recent requests */
        art_state[al] = 1;
        if (nwant == 8) { art_state[want[0]] = 0; rb->memmove(want, want + 1, 7 * sizeof *want); nwant--; }
        want[nwant++] = al;
    }
    return NULL;
}

static unsigned fnv(const char *s, unsigned h) { while (*s) h = (h ^ (unsigned char)*s++) * 16777619u; return h; }

static void cache_name(int al, char *buf, int len)
{
    unsigned h = fnv(lib_album(al), fnv(lib_artist(alb[al].artist), 2166136261u));
    rb->snprintf(buf, len, CACHE_DIR "/%08x.565", h);
}

/* Decode a cover to ART x ART (centred if it isn't square). */
static bool decode_cover(int al, uint16_t *out)
{
    static struct mp3entry id3;
    static char path[MAX_PATH], img[MAX_PATH + 16];
    if (alb[al].first < 0 || !track_path(alb[al].first, path, sizeof path)) { path_done(); return false; }
    path_done();
    if (!rb->get_metadata(&id3, -1, path)) return false;
    struct bitmap bm = { .width = ART, .height = ART, .format = FORMAT_NATIVE, .data = decode_buf };
    int fmt = FORMAT_NATIVE | FORMAT_RESIZE | FORMAT_KEEP_ASPECT, r = -1;
    if (rb->search_albumart_files(&id3, ":", img, sizeof img)) {
        const char *ext = rb->strrchr(img, '.');
        if (ext && !rb->strcasecmp(ext, ".bmp")) r = rb->read_bmp_file(img, &bm, decode_size, fmt, NULL);
        else r = rb->read_jpeg_file(img, &bm, decode_size, fmt, NULL);
    }
    if (r <= 0 && id3.has_embedded_albumart && (id3.albumart.type & AA_CLEAR_FLAGS_MASK) == AA_TYPE_JPG) {
        int fd = rb->open(path, O_RDONLY);
        if (fd >= 0) {
            rb->lseek(fd, id3.albumart.pos, SEEK_SET);
            bm = (struct bitmap){ .width = ART, .height = ART, .format = FORMAT_NATIVE, .data = decode_buf };
            r = rb->clip_jpeg_fd(fd, id3.albumart.type, id3.albumart.size, &bm, decode_size, fmt, NULL);
            rb->close(fd);
        }
    }
    if (r <= 0 || bm.width <= 0 || bm.height <= 0) return false;
    const uint16_t *src = (const uint16_t *)decode_buf;
    int ox = (ART - bm.width) / 2, oy = (ART - bm.height) / 2;
    for (int i = 0; i < ART * ART; i++) out[i] = 0;
    for (int y = 0; y < bm.height && y + oy < ART; y++)
        for (int x = 0; x < bm.width && x + ox < ART; x++)
            out[(y + oy) * ART + x + ox] = src[y * bm.width + x];
    return true;
}

/* Load one pending cover: from the disk cache if it's there, otherwise decode
 * it and write the cache so the next time is a single 8 KB read. */
static void art_work(void)
{
    if (!nwant) return;
    int al = want[--nwant];
    if (al >= nalb || art_state[al] != 1) return;
    int slot = 0;
    for (int i = 1; i < ART_SLOTS; i++) if (art_use[i] < art_use[slot]) slot = i;
    static char name[64];
    cache_name(al, name, sizeof name);
    bool ok = false;
    int fd = rb->open(name, O_RDONLY);
    if (fd >= 0) { ok = rb->read(fd, art_px[slot], ART_BYTES) == ART_BYTES; rb->close(fd); }
    if (!ok) {
        art_al[slot] = -1;
        ok = decode_cover(al, art_px[slot]);
        if (ok) {
            rb->mkdir(CACHE_DIR);
            fd = rb->open(name, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (fd >= 0) { rb->write(fd, art_px[slot], ART_BYTES); rb->close(fd); }
        }
    }
    if (!ok) { art_state[al] = 2; return; }
    art_state[al] = 0;
    art_al[slot] = al; art_use[slot] = ++art_clock;
    orbit_art_ready(al);
}

/* ------------------------------------------------------------------ main */

static bool boosted;
static void boost(bool on)
{
#ifdef HAVE_ADJUSTABLE_CPU_FREQ
    if (on != boosted) rb->cpu_boost(on);
#endif
    boosted = on;
}

/* The real wheel reports where your thumb is (0-95); ORBIT turns that into
 * motion itself, with its own acceleration and detents. Rockbox's simulator
 * has no such thing and only sends scroll clicks. */
static void wheel_events(bool on)
{
#ifdef HAVE_WHEEL_POSITION
    rb->wheel_send_events(on);
#else
    (void)on;
#endif
}

static void cleanup(void)
{
    boost(false);
    path_done();
    wheel_events(true);
    rb->lcd_clear_display();
    rb->lcd_update();
}

static const struct { int rb, orbit; } keymap[] = {
    { BUTTON_MENU, BTN_MENU }, { BUTTON_PLAY, BTN_PLAY }, { BUTTON_LEFT, BTN_PREV },
    { BUTTON_RIGHT, BTN_NEXT }, { BUTTON_SELECT, BTN_SELECT },
};

enum plugin_status plugin_start(const void *parameter)
{
    (void)parameter;
    size_t size;
    pool = rb->plugin_get_buffer(&size);
#ifdef SIMULATOR
    /* The simulator loads ORBIT's code outside the plugin buffer; on the iPod
     * code and statics come out of it first. Test with what the iPod has. */
    if (size > PLUGIN_BUFFER_SIZE - 236 * 1024) size = PLUGIN_BUFFER_SIZE - 236 * 1024;
#endif
    pool_left = size;

    /* fixed needs first, then the library gets what's left */
    decode_size = 56 * 1024 + ART_BYTES;
    decode_buf = take(decode_size);
    for (int i = 0; i < ART_SLOTS; i++) { art_px[i] = take(ART_BYTES); art_al[i] = -1; }
    maxart = MAX_ARTISTS; maxalb = ORBIT_MAX_ALBUMS;
    art_name = take(maxart * sizeof *art_name);
    alb = take(maxalb * sizeof *alb);
    art_state = take(maxalb);
    if (!decode_buf || !art_px[ART_SLOTS - 1] || !art_state) { rb->splash(HZ * 2, "ORBIT: not enough memory"); return PLUGIN_ERROR; }
    /* split the rest: per track a 16 B record, 4 B of queue, ~36 B of title */
    maxtrk = MIN(ORBIT_MAX_TRACKS, (int)(pool_left / 56));
    trk = take(maxtrk * sizeof *trk);
    qbuf = take(maxtrk * sizeof(int) + maxalb * sizeof(struct alb));
    str_max = pool_left > 16 ? pool_left - 16 : 0;
    str = take(str_max);
    if (!trk || !qbuf || !str) { rb->splash(HZ * 2, "ORBIT: not enough memory"); return PLUGIN_ERROR; }
    rb->memset(art_state, 0, maxalb);

    /* Right after power-on (ORBIT as the start screen) the database is still
     * being checked in the background: wait for its verdict. */
    struct tagcache_stat *st = rb->tagcache_get_stat();
    long t0 = *rb->current_tick;
    bool said = false;
    while (!st->ready && !st->readyvalid && *rb->current_tick - t0 < 20 * HZ) {
        if (!said && *rb->current_tick - t0 > HZ / 2) { rb->splash(0, "Opening your library…"); said = true; }
        if (rb->default_event_handler(rb->button_get_w_tmo(HZ / 10)) == SYS_USB_CONNECTED)
            return PLUGIN_USB_CONNECTED;
    }
    if (!st->ready)
        rb->splash(HZ * 4, "No music database yet. Hold MENU to leave, then Settings > "
                           "General Settings > Database > Initialize Now");
    else
        build_library();

    int lo, hi;
    vol_range(&lo, &hi);
    vol_pct = hi > lo ? (rb->global_status->volume - lo) * 100 / (hi - lo) : 50;
    vol_pct = vol_pct < 0 ? 0 : vol_pct > 100 ? 100 : vol_pct;
    shuffle_on = rb->global_settings->playlist_shuffle;
    rb->srand(*rb->current_tick);

    wheel_events(false);
    rb->lcd_set_viewport(NULL);
    orbit_init();
    orbit_hint(lib_truncated ? "Library too big: showing the first part" : "Hold MENU to leave Orbit");

    int prev_keys = 0, prev_hold = -1, last_wheel = -1;
    long menu_at = -1, active_at = *rb->current_tick, next = *rb->current_tick;
    for (;;) {
        long now = *rb->current_tick;

        long ev;
        while ((ev = rb->button_get(false)) != BUTTON_NONE) {
            if (rb->default_event_handler(ev) == SYS_USB_CONNECTED) { cleanup(); return PLUGIN_USB_CONNECTED; }
#ifndef HAVE_WHEEL_POSITION
            if (!(ev & BUTTON_REL) && (ev & (BUTTON_SCROLL_FWD | BUTTON_SCROLL_BACK))) {
                orbit_wheel_step(ev & BUTTON_SCROLL_FWD ? 4 : -4);
                active_at = now;
            }
#endif
        }

        int hold = rb->button_hold() ? 1 : 0;
        if (hold != prev_hold) { if (prev_hold >= 0) orbit_button(BTN_HOLD, hold); prev_hold = hold; }

        int keys = hold ? 0 : rb->button_status();
        for (unsigned k = 0; k < sizeof keymap / sizeof *keymap; k++) {
            int was = prev_keys & keymap[k].rb, is = keys & keymap[k].rb;
            if (was != is) {
                orbit_button(keymap[k].orbit, is ? 1 : 0);
                active_at = now;
                rb->reset_poweroff_timer();
            }
        }
        if ((keys & BUTTON_MENU) && !(prev_keys & BUTTON_MENU)) menu_at = now;
        if (!(keys & BUTTON_MENU)) menu_at = -1;
        if (menu_at >= 0 && now - menu_at > HZ) break;      /* hold MENU: leave */
        prev_keys = keys;

#ifdef HAVE_WHEEL_POSITION
        int w = hold ? -1 : rb->wheel_status();
        orbit_wheel_touch(w);
        if (w >= 0 && w != last_wheel) {
            active_at = now;
            rb->backlight_on();
            rb->reset_poweroff_timer();
        }
        last_wheel = w;
#else
        (void)last_wheel;
#endif

        struct tm *tm = rb->get_time();
        orbit_set_clock(tm->tm_hour % 12 ? tm->tm_hour % 12 : 12, tm->tm_min);
        orbit_set_battery(rb->battery_level(), rb->charging_state());

        /* full speed while you're touching it, then settle down */
        bool active = now - active_at < HZ * 2;
        boost(now - active_at < HZ);

        orbit_frame(MS(now));
        if (rb->is_backlight_on(true)) {
            rb->lcd_bitmap((const fb_data *)fb, 0, 0, LCD_WIDTH, LCD_HEIGHT);
            rb->lcd_update();
        }

        if (!active || now - active_at > HZ / 5) art_work();

        next += active ? 3 : (rb->is_backlight_on(true) ? 8 : 50);
        now = *rb->current_tick;
        if (next > now) rb->sleep(next - now);
        else { next = now; rb->yield(); }
    }
    cleanup();
    return PLUGIN_OK;
}
