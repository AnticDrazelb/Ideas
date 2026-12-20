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
#if PLUGIN_API_VERSION >= 273
#include "open_plugin.h"                          /* the start screen's plugin entry */
#endif

#include "orbit.h"
#include "lib.h"
#include "player.h"
#include "smart.h"
#include "plat.h"

/* ORBIT draws each frame whole, straight into Rockbox's own frame buffer
 * (orbit.make sets ORBIT_FB_POINTER): no copy of the screen in the plugin's
 * memory, and no copying it across each frame */
extern uint16_t *fb;
static bool fb_is_lcd;

#define MS(t) ((uint32_t)(t) * (1000 / HZ))
#ifndef CLAMP
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#endif

/* the core's tables are sized by these too (see orbit.make) */
#ifndef ORBIT_MAX_TRACKS
#define ORBIT_MAX_TRACKS 4000
#endif
#ifndef ORBIT_MAX_ALBUMS
#define ORBIT_MAX_ALBUMS 1024
#endif
#define MAX_ARTISTS ORBIT_MAX_ALBUMS

/* ---------------------------------------------------------- Rockbox versions
 * Rockbox loads only plugins built for its exact plugin API, so orbit.rock is
 * built once per Rockbox version. The source covers 3.15 (API 237), 4.0 (273)
 * and current development (287+); these shims paper over what changed. */
#if PLUGIN_API_VERSION < 273                      /* Rockbox 3.15 */
#define OLD_API 1
#ifndef TAGCACHE_BUFSZ
#define TAGCACHE_BUFSZ MAX_PATH
#endif
static bool tc_next(struct tagcache_search *t, char *buf, long len)
{
    if (!rb->tagcache_get_next(t)) return false;
    rb->strlcpy(buf, t->result, len);
    return true;
}
#define VOLUME (rb->global_settings->volume)
#else
#define OLD_API 0
#define tc_next(t, b, l) rb->tagcache_get_next(t, b, l)
#define VOLUME (rb->global_status->volume)
#endif

#define CACHE_DIR ROCKBOX_DIR "/orbit"                  /* ORBIT's own files */
static bool sc_on; static int sc_off;                   /* Sound Check (see "listening") */
static int st_track;
static bool film_on;                      /* a film's open (it has the covers' memory) */
static void sc_apply(int t, bool force);
static void cats_forget(void);

/* ------------------------------------------------------------------ tracing
 * In Rockbox's simulator ORBIT logs what it does to orbit/trace.log, so the
 * automated tests can check behaviour on every Rockbox version. Never on
 * the iPod. */
#ifdef SIMULATOR
static int trace_fd = -1;
#define TRACE(fmt, ...) do { if (trace_fd >= 0) \
    rb->fdprintf(trace_fd, "%ld " fmt "\n", *rb->current_tick, ##__VA_ARGS__); } while (0)
static void trace_open(void)
{
    rb->mkdir(CACHE_DIR);
    trace_fd = rb->open(CACHE_DIR "/trace.log", O_WRONLY | O_CREAT | O_APPEND, 0666);
}
static void trace_close(void) { if (trace_fd >= 0) rb->close(trace_fd); trace_fd = -1; }
#else
#define TRACE(fmt, ...) do { } while (0)
static void trace_open(void) {}
static void trace_close(void) {}
#endif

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

/* a song: its title, its file (the path, hashed: see path_hash), its place
 * in Rockbox's database, album, disc and track number, length in seconds */
struct trk { uint32_t title, path; uint16_t idx, album, no, secs; };
struct alb { uint32_t title; uint16_t artist; uint16_t year; int32_t first; };

static struct trk *trk;  static int ntrk, maxtrk;
static struct alb *alb;  static int nalb, maxalb;
static uint32_t *art_name; static int nart, maxart;      /* artist name offsets */
static char *str; static uint32_t str_used, str_max;
static int *qbuf;                                         /* scratch for building queues */
static uint16_t *by_path;                                 /* tracks in order of trk[].path */
static bool lib_truncated;

static uint32_t path_hash(const char *p);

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

/* songs ORBIT deleted that Rockbox's database still lists (see "deleting") */
static void dead_load(void);
static bool dead_skip(const char *path);
static void dead_prune(void);

/* Sort helpers: the UI lists artists and albums in id order, so ids are
 * assigned alphabetically once the whole library is read. */
static unsigned char *scratch; static size_t scratch_size;   /* see "deleting" */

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
    dead_load();
    long shown = 0;
    while (tc_next(&tcs, buf, sizeof buf)) {
        if (ntrk >= maxtrk || str_used + 3 * TAGCACHE_BUFSZ > str_max) { lib_truncated = true; break; }
        if (dead_skip(buf)) continue;
        int idx = tcs.idx_id;
        if (idx < 0 || idx > 0xffff) { lib_truncated = true; break; }
        uint32_t path = path_hash(buf);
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
        long secs = len > 0 ? (len + 500) / 1000 : 0;
        trk[ntrk] = (struct trk){ intern(title), path, (uint16_t)idx, (uint16_t)al,
                                  (uint16_t)((disc > 1 ? disc * 100 : 0) + (no > 0 ? no : 0)),
                                  (uint16_t)MIN(secs, 0xffff) };
        ntrk++;
        if (*rb->current_tick - shown > HZ / 4) {
            rb->splashf(0, "Reading your library… %d", ntrk);
            shown = *rb->current_tick;
        }
    }
    rb->tagcache_search_finish(&tcs);
    if (!lib_truncated) dead_prune();

    /* alphabetical ids for artists and albums */
    int *order = qbuf;
    int *remap = (int *)scratch;                          /* free again by now */
    uint32_t *tmp_name = (uint32_t *)(remap + MAX(maxart, maxalb));
    sort_ids(nart, cmp_artist, order);
    for (int i = 0; i < nart; i++) { tmp_name[i] = art_name[order[i]]; remap[order[i]] = i; }
    for (int i = 0; i < nart; i++) art_name[i] = tmp_name[i];
    for (int i = 0; i < nalb; i++) alb[i].artist = (uint16_t)remap[alb[i].artist];

    sort_ids(nalb, cmp_album, order);
    struct alb *sorted = (struct alb *)(tmp_name + MAX(maxart, maxalb));   /* the cover buffers have room */
    for (int i = 0; i < nalb; i++) { sorted[i] = alb[order[i]]; remap[order[i]] = i; }
    rb->memcpy(alb, sorted, nalb * sizeof *alb);
    for (int t = 0; t < ntrk; t++) {
        trk[t].album = (uint16_t)remap[trk[t].album];
        if (alb[trk[t].album].first < 0) alb[trk[t].album].first = t;
    }
}

/* Finding a song by its file: the tracks sorted by path hash, searched by
 * halving. (Two paths could share a hash; it's one in a billion or so for
 * a library this size, and the first match is taken.) */
static void paths_index(void)
{
    for (int t = 0; t < ntrk; t++) by_path[t] = (uint16_t)t;
    for (int gap = ntrk / 2; gap > 0; gap /= 2)
        for (int i = gap; i < ntrk; i++)
            for (int j = i - gap; j >= 0 && trk[by_path[j]].path > trk[by_path[j + gap]].path; j -= gap) {
                uint16_t x = by_path[j]; by_path[j] = by_path[j + gap]; by_path[j + gap] = x;
            }
}

static int track_of_hash(uint32_t h)
{
    int lo = 0, hi = ntrk;
    while (lo < hi) { int m = (lo + hi) / 2; if (trk[by_path[m]].path < h) lo = m + 1; else hi = m; }
    return lo < ntrk && trk[by_path[lo]].path == h ? by_path[lo] : -1;
}
static int track_of_path(const char *p) { return p && *p ? track_of_hash(path_hash(p)) : -1; }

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
uint32_t lib_track_ms(int t)   { return t >= 0 && t < ntrk ? trk[t].secs * 1000u : 0; }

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

/* ------------------------------------------------------------------ playback
 *
 * The rules are the simulator's (src/player.c):
 *   - Toggling shuffle never interrupts the song that's playing. On, it
 *     moves to the front and the rest is shuffled. Off, the queue goes back
 *     to its original order, still on that song.
 *   - Previous restarts the song after 3 s, or on the first song.
 *   - At the end of the queue playback stops (unless repeating).
 *
 * Rockbox 4.0 and later: ORBIT's Shuffle and Repeat *are* Rockbox's settings,
 * applied through the settings' own callbacks, the same code Rockbox's
 * Settings screen runs. Queues start the way Rockbox's database browser starts
 * them: inserted in order, then playlist_shuffle(), then playlist_start().
 *
 * Rockbox 3.15 gives plugins no way to ask where in the playlist it is, or to
 * unshuffle. So ORBIT owns its queue there: it keeps the order it handed
 * Rockbox and the original order, rebuilds the playlist when shuffle is
 * toggled (resuming mid-song), and saves both so they outlive the plugin. */

static int shuffle_on;
static unsigned uq_epoch;                 /* counts ORBIT's changes to the queue */
static char cur_path[MAX_PATH];
static int cur_track = -1;
static long resolved_at = -1;

/* a song's tags, read for a moment (one at a time: the resume card, a
 * cover, ranking duplicates) */
static struct mp3entry tag_id3;

static struct mp3entry *current(void)
{
    if (!(rb->audio_status() & AUDIO_STATUS_PLAY)) return NULL;
    return rb->audio_current_track();
}

#if OLD_API
static int *q_orig, *q_order, q_n;        /* library track ids */
static bool q_owned;                       /* Rockbox's playlist is q_order */
static int q_pos = -1;                     /* where in q_order the playing song is */
static int q_expect = -1;                  /* where the next song to start will be */
static int q_ins = -1;                     /* just after the songs added last */
static void queue_save(void);

/* The playing song changed to t: find its place in the queue. A song can be
 * in it twice (added with Play Next), so take the place nearest the last:
 * the one after it (the usual case), the one before, then any. */
static void q_follow(int t)
{
    int want = q_expect;
    q_expect = -1;
    if (!q_owned || t < 0) { q_pos = -1; return; }
    if (want >= 0 && want < q_n && q_order[want] == t) { q_pos = want; return; }
    if (q_pos >= 0 && q_pos + 1 < q_n && q_order[q_pos + 1] == t) { q_pos++; return; }
    if (q_pos > 0 && q_pos - 1 < q_n && q_order[q_pos - 1] == t) { q_pos--; return; }
    if (q_pos >= 0 && q_pos < q_n && q_order[q_pos] == t) return;
    int from = q_pos < 0 ? 0 : q_pos + 1;
    for (int k = 0; k < q_n; k++) {
        int i = (from + k) % q_n;
        if (q_order[i] == t) { q_pos = i; return; }
    }
    q_pos = -1;
}
#endif

int player_pos(void);

/* A song, as Now Playing shows it: from the library when it's in it, else
 * from the file's own tags, so anything Rockbox plays can be shown (files
 * the database hasn't caught up with, or played from Rockbox's file
 * browser). */
struct song { char title[128], artist[128], album[128]; int track, album_id; uint32_t len; };
static struct song now_song, res_song;

static int match_track(const struct mp3entry *id3)
{
    int byp = track_of_path(id3->path);
    if (byp >= 0) return byp;
    if (id3->tagcache_idx > 0)
        for (int t = 0; t < ntrk; t++) if (trk[t].idx == id3->tagcache_idx - 1) return t;
    if (id3->title)
        for (int t = 0; t < ntrk; t++)
            if (!rb->strcmp(str + trk[t].title, id3->title) &&
                (!id3->album || !rb->strcmp(str + alb[trk[t].album].title, id3->album)))
                return t;
    return -1;
}

static void song_set(struct song *sg, const struct mp3entry *id3, const char *path, int t)
{
    sg->track = t;
    if (t >= 0) {
        sg->album_id = trk[t].album;
        rb->strlcpy(sg->title, str + trk[t].title, sizeof sg->title);
        rb->strlcpy(sg->album, str + alb[sg->album_id].title, sizeof sg->album);
        rb->strlcpy(sg->artist, str + art_name[alb[sg->album_id].artist], sizeof sg->artist);
        sg->len = trk[t].secs * 1000u;
        return;
    }
    const char *base = path ? rb->strrchr(path, '/') : NULL;
    if (id3 && id3->title && *id3->title) rb->strlcpy(sg->title, id3->title, sizeof sg->title);
    else {
        rb->strlcpy(sg->title, base ? base + 1 : path ? path : "", sizeof sg->title);
        char *dot = rb->strrchr(sg->title, '.');
        if (dot && dot != sg->title) *dot = 0;
    }
    const char *ar = id3 && id3->albumartist && *id3->albumartist ? id3->albumartist
                   : id3 && id3->artist && *id3->artist ? id3->artist : "Unknown Artist";
    rb->strlcpy(sg->artist, ar, sizeof sg->artist);
    rb->strlcpy(sg->album, id3 && id3->album && *id3->album ? id3->album : "Unknown Album", sizeof sg->album);
    sg->album_id = -1;                    /* its album may still be in the library */
    for (int al = 0; al < nalb; al++)
        if (!rb->strcmp(str + alb[al].title, sg->album) && !rb->strcmp(str + art_name[alb[al].artist], sg->artist)) {
            sg->album_id = al; break;
        }
    sg->len = id3 ? id3->length : 0;
}

#if !OLD_API
/* Where the playing song is in the queue. While a skip is under way Rockbox
 * already reports the song it's skipping to, but its playlist hasn't moved
 * yet: the index is a song or more behind (or ahead, going back). So look
 * for the file around the index rather than trust it. */
static int cur_pos = -1, cur_disp = -1;
static int ins_last = -1;           /* queue position of the song ORBIT added last (player_insert) */
static int locate_pos(const struct mp3entry *id3)
{
    int n = rb->playlist_amount(), disp = rb->playlist_get_display_index();
    cur_disp = disp;
    if (n <= 0 || disp <= 0) return -1;
    int first = rb->playlist_get_first_index(NULL);
    struct playlist_track_info info;
    for (int k = 0; k <= 4; k++)
        for (int sg = 1; sg >= -1; sg -= 2) {
            int d = disp - 1 + sg * k;
            if ((!k && sg < 0) || d < 0 || d >= n) continue;
            if (rb->playlist_get_track_info(NULL, (first + d) % n, &info) >= 0 &&
                !rb->strcmp(info.filename, id3->path))
                return d;
        }
    return disp - 1;
}
#endif

/* Which song is Rockbox playing? Asked once per frame at most, and only
 * looked up when the file changes, which also covers playback that was
 * started outside ORBIT. */
int player_track(void)
{
    if (resolved_at == *rb->current_tick) return cur_track;
    resolved_at = *rb->current_tick;
    struct mp3entry *id3 = current();
    if (!id3) {
        if (cur_path[0]) TRACE("stopped");
        cur_track = -1; cur_path[0] = 0; now_song.title[0] = 0;
        return -1;
    }
    if (!rb->strcmp(id3->path, cur_path)) return cur_track;
    rb->strlcpy(cur_path, id3->path, sizeof cur_path);
    if (!cur_path[0]) { cur_track = -1; now_song.title[0] = 0; return -1; }   /* still loading */
    cur_track = match_track(id3);
    song_set(&now_song, id3, id3->path, cur_track);
#if !OLD_API
    cur_pos = locate_pos(id3);
#else
    q_follow(cur_track);
#endif
    TRACE("now track=%d pos=%d count=%d title=%s", cur_track, player_pos(),
          rb->playlist_amount(), now_song.title);
    return cur_track;
}

/* ------------------------------------------------- carrying on after a stop
 * Rockbox remembers where the music stopped, even across a power-off, and
 * its own Resume Playback picks it up: reload the playlist from its control
 * file, then start it at the saved song and place. ORBIT does the same, and
 * shows that song (paused) on its home screen until then. */
static bool res_ok, res_loaded;          /* resumable; the playlist is loaded */
static int res_index = -2;
static uint32_t res_crc;

static bool res_check(void)
{
    struct system_status *g = rb->global_status;
    if (g->resume_index < 0) { res_index = -2; return res_ok = false; }
    if (g->resume_index == res_index && g->resume_crc32 == res_crc) return res_ok;
    res_index = g->resume_index; res_crc = g->resume_crc32; res_ok = false;
    if (!res_loaded && rb->playlist_resume() == -1) { TRACE("resume none"); return false; }
    res_loaded = true;
    static char path[MAX_PATH];
    path[0] = 0;
    int t = -1;
#if OLD_API
    /* 3.15 can't say which file a playlist entry is; ORBIT's own queue can */
    if (q_owned && res_index < q_n) t = q_order[res_index];
#else
    struct playlist_track_info info;
    if (rb->playlist_get_track_info(NULL, res_index, &info) >= 0)
        rb->strlcpy(path, info.filename, sizeof path);
#endif
    if (t >= 0) song_set(&res_song, NULL, NULL, t);
    else if (path[0]) {
        struct mp3entry *id3 = &tag_id3;
        int fd = rb->open(path, O_RDONLY);
        bool meta = fd >= 0 && rb->get_metadata(id3, fd, path);
        if (fd >= 0) rb->close(fd);
        song_set(&res_song, meta ? id3 : NULL, path, meta ? match_track(id3) : -1);
    } else {
        rb->strlcpy(res_song.title, "Resume", sizeof res_song.title);
        rb->strlcpy(res_song.artist, "where the music stopped", sizeof res_song.artist);
        res_song.album[0] = 0; res_song.album_id = -1; res_song.track = -1; res_song.len = 0;
    }
    res_ok = true;
    TRACE("resumable index=%d elapsed=%lu title=%s", res_index,
          (unsigned long)g->resume_elapsed, res_song.title);
    return true;
}

int player_state(void)
{
    int s = rb->audio_status();
    if (s & AUDIO_STATUS_PLAY) { res_loaded = false; return (s & AUDIO_STATUS_PAUSE) ? PS_PAUSED : PS_PLAYING; }
    return res_check() ? PS_RESUME : PS_NONE;
}

int player_resume(void)
{
    if (current() || !res_check()) return 0;
    struct system_status *g = rb->global_status;
    if (!res_loaded && rb->playlist_resume() == -1) return 0;
#if OLD_API
    q_expect = q_owned ? g->resume_index : -1;
#endif
    rb->playlist_resume_track(g->resume_index, g->resume_crc32, g->resume_elapsed, g->resume_offset);
    res_loaded = false;
    cur_path[0] = 0; resolved_at = -1;
    TRACE("resume index=%d elapsed=%lu", g->resume_index, (unsigned long)g->resume_elapsed);
    return 1;
}

static const struct song *song_now(void)
{
    if (player_state() == PS_RESUME) return &res_song;
    player_track();
    return &now_song;
}
const char *player_title(void)      { return song_now()->title; }
const char *player_artist(void)     { return song_now()->artist; }
const char *player_album_name(void) { return song_now()->album; }
int player_album(void)              { const struct song *sg = song_now(); return sg->title[0] ? sg->album_id : -1; }

int player_playing(void) { int s = rb->audio_status(); return (s & AUDIO_STATUS_PLAY) && !(s & AUDIO_STATUS_PAUSE); }
int player_count(void)   { return rb->playlist_amount(); }

/* 0-based position in the queue as it plays, or -1 if it can't be known */
int player_pos(void)
{
    if (!current()) return -1;
#if OLD_API
    if (!q_owned) return -1;
    int t = player_track();
    if (q_pos >= 0 && q_pos < q_n && q_order[q_pos] == t) return q_pos;
    for (int i = 0; i < q_n; i++) if (q_order[i] == t) return i;
    return -1;
#else
    player_track();
    if (rb->playlist_get_display_index() != cur_disp) cur_pos = locate_pos(current());
    return cur_pos;
#endif
}

uint32_t player_elapsed(void)
{
    struct mp3entry *i = current();
    return i ? i->elapsed : player_state() == PS_RESUME ? rb->global_status->resume_elapsed : 0;
}
uint32_t player_length(void)
{
    struct mp3entry *i = current();
    return i ? i->length : player_state() == PS_RESUME ? res_song.len : 0;
}
void player_seek(uint32_t ms) { if (current()) { rb->audio_ff_rewind(ms); TRACE("seek ms=%lu", (unsigned long)ms); } }
void player_tick(void) {}
int  player_shuffle(void) { return shuffle_on; }

int player_repeat(void)
{
    int m = rb->global_settings->repeat_mode;
    return m == REPEAT_ONE ? PL_REPEAT_ONE : m == REPEAT_ALL ? PL_REPEAT_ALL : PL_REPEAT_OFF;
}

#if !OLD_API
/* Change a Rockbox setting the way its Settings screen does: store it, then
 * run the setting's own callback (which reshuffles, reloads tracks, tells
 * accessories, whatever that setting needs). */
static void apply_bool(bool *var, bool v)
{
    const struct settings_list *s = rb->find_setting(var);
    *var = v;
    if (s && (s->flags & F_BOOL_SETTING) == F_BOOL_SETTING && s->bool_setting->option_callback)
        s->bool_setting->option_callback(v);
}
static void apply_choice(int *var, int v)
{
    const struct settings_list *s = rb->find_setting(var);
    *var = v;
    if (s && (s->flags & F_CHOICE_SETTING) && s->choice_setting->option_callback)
        s->choice_setting->option_callback(v);
}
#endif

void player_set_repeat(int mode)
{
    int m = mode == PL_REPEAT_ONE ? REPEAT_ONE : mode == PL_REPEAT_ALL ? REPEAT_ALL : REPEAT_OFF;
#if OLD_API
    rb->global_settings->repeat_mode = m;     /* 3.15 does exactly this, plus the reload */
    if (current()) rb->audio_flush_and_reload_tracks();
#else
    apply_choice(&rb->global_settings->repeat_mode, m);
#endif
    rb->settings_save();
    TRACE("repeat mode=%d", mode);
}

/* ORBIT's 0-100 % spans the player's range in dB, up to your volume limit */
static void vol_range(int *lo, int *hi)
{
    *lo = rb->sound_min(SOUND_VOLUME);
    *hi = rb->sound_max(SOUND_VOLUME);
    int lim = rb->global_settings->volume_limit;
    if (lim > *lo && lim < *hi) *hi = lim;
}

/* Rockbox's own volume, read fresh each time so a change made elsewhere
 * shows; the bar is the share of the range up to your volume limit */
int player_volume(void)
{
    int lo, hi;
    vol_range(&lo, &hi);
    return hi > lo ? CLAMP((VOLUME - lo) * 100 / (hi - lo), 0, 100) : 0;
}

/* A notch of the wheel is 1/40 of the range: 2 dB on the nano 2G */
void player_volume_step(int notches)
{
    int lo, hi;
    vol_range(&lo, &hi);
    int step = MAX(1, (hi - lo) / 40), v = CLAMP(VOLUME + notches * step, lo, hi);
    if (v == VOLUME) return;
    VOLUME = v;
    rb->sound_set(SOUND_VOLUME, CLAMP(v + sc_off, rb->sound_min(SOUND_VOLUME), MAX(hi, v)));
    rb->settings_save();               /* as Rockbox does on every volume step */
    TRACE("volume pct=%d db=%d", player_volume(), v);
}

void player_toggle(void)
{
    int s = rb->audio_status();
    if (!(s & AUDIO_STATUS_PLAY)) return;          /* nothing to pause: the UI starts music itself */
    if (s & AUDIO_STATUS_PAUSE) rb->audio_resume(); else rb->audio_pause();
    TRACE("toggle playing=%d", (s & AUDIO_STATUS_PAUSE) ? 1 : 0);
}

/* Past the last song this does nothing unless repeating (Rockbox's rule) */
void player_next(void)
{
    if (!current()) return;
    TRACE("next");
    rb->audio_next();
}

void player_prev(void)
{
    struct mp3entry *i = current();
    if (!i) return;
    TRACE("prev elapsed=%lu", (unsigned long)i->elapsed);
    if (i->elapsed > 3000 || player_pos() == 0) { rb->audio_ff_rewind(0); TRACE("prev restart"); }
    else rb->audio_prev();
}

/* Hand Rockbox a fresh playlist of ids[0..n). Returns how many went in: ids
 * is compacted to them, and *start moved to match, if some couldn't be found
 * (a database that's out of date with the disk). */
static int build_playlist(int *ids, int n, int *start)
{
    if (rb->playlist_create(NULL, NULL) != 0) return 0;
    static char path[MAX_PATH];
    long shown = *rb->current_tick;
    int in = 0, st = -1;
    for (int i = 0; i < n; i++) {
        if (i == *start) st = in;
        if (track_path(ids[i], path, sizeof path) &&
            rb->playlist_insert_track(NULL, path, PLAYLIST_INSERT_LAST, false, false) >= 0)
            ids[in++] = ids[i];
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
    *start = st < 0 || st >= in ? 0 : st;
    return in;
}

#if OLD_API
/* The Fisher-Yates the simulator uses: ids[0] stays, the rest are shuffled */
static void shuffle_tail(int *ids, int n)
{
    for (int i = n - 1; i > 1; i--) {
        int j = 1 + rb->rand() % i;
        int t = ids[i]; ids[i] = ids[j]; ids[j] = t;
    }
}

static uint8_t in_queue[(ORBIT_MAX_TRACKS + 7) / 8];     /* which tracks made it in */
#endif

void player_play(const int *ids, int n, int first)
{
    if (n <= 0) return;
    n = MIN(n, maxtrk);
    if (first < 0 || first >= n) first = shuffle_on ? rb->rand() % n : 0;
    int start = first;
#if OLD_API
    /* the order to play: the chosen song first and the rest shuffled, or
     * simply the order given */
    for (int i = 0; i < n; i++) q_order[i] = ids[i];
    if (shuffle_on) {
        int t = q_order[0]; q_order[0] = q_order[first]; q_order[first] = t;
        shuffle_tail(q_order, n);
        start = 0;
    }
    int got = build_playlist(q_order, n, &start);
    if (!got) { q_owned = false; return; }
    /* the original order, less any songs that couldn't be found */
    rb->memset(in_queue, 0, sizeof in_queue);
    for (int i = 0; i < got; i++) in_queue[q_order[i] >> 3] |= 1 << (q_order[i] & 7);
    q_n = 0;
    for (int i = 0; i < n; i++) if (in_queue[ids[i] >> 3] & (1 << (ids[i] & 7))) q_orig[q_n++] = ids[i];
    n = got;
    q_owned = true;
    q_expect = start; q_ins = -1;
    bool was_paused = (rb->audio_status() & AUDIO_STATUS_PAUSE) != 0;
    rb->playlist_start(start, 0, 0);
    if (was_paused) rb->audio_resume();    /* 3.15 starts a new queue paused if the music was */
    queue_save();
#else
    for (int i = 0; i < n; i++) qbuf[i] = ids[i];
    n = build_playlist(qbuf, n, &start);
    if (!n) return;
    if (shuffle_on) {
        /* exactly what Rockbox's own database browser does; "play selected
         * first" makes the chosen song lead */
        bool sel = rb->global_settings->play_selected;
        rb->global_settings->play_selected = true;
        start = rb->playlist_shuffle(*rb->current_tick, start);
        rb->global_settings->play_selected = sel;
    }
    rb->playlist_start(start, 0, 0);
    ins_last = -1;
#endif
    cur_path[0] = 0; resolved_at = -1; uq_epoch++;
    TRACE("play n=%d first=%d start=%d shuffle=%d", n, first, start, shuffle_on);
}

/* Shuffle on for a fresh queue. Rockbox's setting is changed without its
 * callback, which would only reshuffle the queue that's being replaced. */
void player_play_shuffled(const int *ids, int n)
{
    shuffle_on = 1;
    rb->global_settings->playlist_shuffle = true;
    rb->settings_save();
    player_play(ids, n, -1);
}

/* Play Next and Add to Up Next, as on an iPhone: Play Next goes right
 * after the playing song, ahead of anything queued; Up Next goes after
 * everything queued (by either) that's still to come, else right after the
 * playing song too. A batch keeps its order. With nothing playing, the
 * songs simply play.
 *
 * Rockbox's own "insert" goes after the last song *it* inserted, and that
 * can't be relied on: building a queue inserts every song, so it's the end
 * of the album, and a Play Next moves it to the song played next. So ORBIT
 * keeps the end of what's queued itself (ins_last) and, for Up Next, points
 * Rockbox's insert at it first. Rockbox then places the songs relative to
 * the playing one, which it keeps straight however a shuffled queue wraps
 * round (positions given outright don't: one past the wrap would put the
 * song behind the playing one). 3.15, where ORBIT owns the queue and it
 * never wraps, gets exact positions instead. */
int player_insert(const int *ids, int n, int next)
{
    if (n <= 0) return 0;
    if (!current()) { player_play(ids, n, 0); return player_count(); }
    static char path[MAX_PATH];
    int in = 0;
    uq_epoch++;
#if OLD_API
    if (q_owned) {
        /* 3.15: ORBIT knows the order, so it says exactly where each goes,
         * and keeps its own copy in step */
        int pos = player_pos();
        if (pos < 0) pos = 0;
        n = MIN(n, maxtrk - q_n);
        bool queued = q_ins > pos + 1 && q_ins <= q_n;   /* songs queued earlier, still to come */
        int p = next || !queued ? pos + 1 : q_ins;
        for (int i = 0; i < n; i++) {
            if (!track_path(ids[i], path, sizeof path) ||
                rb->playlist_insert_track(NULL, path, p + in, false, false) < 0) continue;
            rb->memmove(q_order + p + in + 1, q_order + p + in, (q_n + in - p - in) * sizeof *q_order);
            q_order[p + in] = ids[i];
            q_orig[q_n + in] = ids[i];        /* shuffle off: added songs come last */
            in++;
            if ((i & 31) == 31) rb->yield();
        }
        q_n += in;
        q_ins = (queued ? q_ins : pos + 1) + in;          /* Play Next moves the queued ones on */
        path_done();
        rb->playlist_sync(NULL);
        queue_save();
        TRACE("insert n=%d next=%d at=%d count=%d end=%d", in, next, p, rb->playlist_amount(), q_ins - 1);
        return in;
    }
#endif
    int pos = player_pos();
#if OLD_API
    /* a queue started outside ORBIT: 3.15 can't say where it is, so this
     * is Rockbox's own rule (after the song it inserted last) */
    bool after = !next;
#else
    int amount = rb->playlist_amount();
    bool queued = pos >= 0 && ins_last > pos && ins_last < amount;
    bool after = !next && queued;
    if (after)
        rb->playlist_get_current()->last_insert_pos = (rb->playlist_get_first_index(NULL) + ins_last) % amount;
#endif
    for (int i = 0; i < n; i++) {
        int where = !in && !after ? PLAYLIST_INSERT_FIRST : PLAYLIST_INSERT;
        if (track_path(ids[i], path, sizeof path) &&
            rb->playlist_insert_track(NULL, path, where, false, false) >= 0)
            in++;
        if ((i & 31) == 31) rb->yield();
    }
#if !OLD_API
    if (in) ins_last = pos < 0 ? -1 : (queued ? ins_last : pos) + in;
#endif
    (void)pos;
    path_done();
    rb->playlist_sync(NULL);           /* and reload what's buffered, so they play next */
    #if OLD_API
    TRACE("insert n=%d next=%d count=%d", in, next, rb->playlist_amount());
#else
    TRACE("insert n=%d next=%d count=%d end=%d", in, next, rb->playlist_amount(), ins_last);
#endif
    return in;
}

void player_set_shuffle(int on)
{
    on = !!on;
    if (on == shuffle_on) return;
    shuffle_on = on;
    uq_epoch++;
#if OLD_API
    rb->global_settings->playlist_shuffle = on;     /* 3.15's setting has no callback */
    rb->settings_save();
    struct mp3entry *id3 = current();
    int t = player_track();
    if (!id3 || t < 0) { TRACE("shuffle on=%d idle", on); return; }
    if (!q_owned) {
        /* a playlist started outside ORBIT: 3.15 can't reorder it for us */
        orbit_hint("Shuffle applies to the next songs you pick");
        TRACE("shuffle on=%d external", on);
        return;
    }
    int start = 0;
    if (on) {
        int k = 0;
        q_order[k++] = t;
        for (int i = 0; i < q_n; i++) if (q_orig[i] != t) q_order[k++] = q_orig[i];
        shuffle_tail(q_order, q_n);
    } else {
        for (int i = 0; i < q_n; i++) { q_order[i] = q_orig[i]; if (q_orig[i] == t) start = i; }
    }
    /* carry on mid-song in the new order */
    unsigned long elapsed = id3->elapsed, offset = id3->offset;
    bool paused = rb->audio_status() & AUDIO_STATUS_PAUSE;
    int got = build_playlist(q_order, q_n, &start);
    if (got != q_n) {                                 /* a song went missing meanwhile */
        rb->memset(in_queue, 0, sizeof in_queue);
        for (int i = 0; i < got; i++) in_queue[q_order[i] >> 3] |= 1 << (q_order[i] & 7);
        int k = 0;
        for (int i = 0; i < q_n; i++) if (in_queue[q_orig[i] >> 3] & (1 << (q_orig[i] & 7))) q_orig[k++] = q_orig[i];
        q_n = got;
    }
    if (!got) { q_owned = false; return; }
    q_expect = start; q_ins = -1;
    rb->playlist_start(start, elapsed, offset);
    if (paused) rb->audio_pause();
    queue_save();
#else
    apply_bool(&rb->global_settings->playlist_shuffle, on);
    rb->settings_save();
    ins_last = -1;                     /* Rockbox forgets its insert point too */
#endif
    cur_path[0] = 0; resolved_at = -1;
    TRACE("shuffle on=%d", on);
}

#if OLD_API
/* The queue outlives the plugin (and a power-off: Rockbox resumes the same
 * playlist). Next time ORBIT opens it believes the saved queue only if
 * Rockbox's playlist control file is still the one ORBIT wrote, give or take
 * the "R" lines Rockbox appends as it plays. Songs are saved as database
 * indexes, which outlive ORBIT's own numbering. */
#define QUEUE_FILE CACHE_DIR "/queue.dat"
#define QUEUE_MAGIC 0x3251424fUL                     /* "OBQ2" */

/* size and FNV-1a hash of the first len bytes of the control file (all of it
 * if len < 0); the rest must be nothing but "R" lines */
static bool control_print(long len, uint32_t *size, uint32_t *hash)
{
    int fd = rb->open(PLAYLIST_CONTROL_FILE, O_RDONLY);
    if (fd < 0) return false;
    static unsigned char buf[512];
    uint32_t h = 2166136261u, n = 0;
    bool ok = true, line_start = true;
    int r;
    while ((r = rb->read(fd, buf, sizeof buf)) > 0) {
        for (int i = 0; i < r; i++) {
            if (len < 0 || n < (uint32_t)len) { h = (h ^ buf[i]) * 16777619u; n++; continue; }
            /* past the saved part */
            if (line_start) ok &= buf[i] == 'R' || buf[i] == '\n';
            line_start = buf[i] == '\n';
        }
    }
    rb->close(fd);
    if (len >= 0 && n != (uint32_t)len) ok = false;
    *size = n; *hash = h;
    return ok;
}

static void queue_save(void)
{
    uint32_t size, hash;
    rb->playlist_sync(NULL);
    if (!control_print(-1, &size, &hash)) { rb->remove(QUEUE_FILE); return; }
    rb->mkdir(CACHE_DIR);
    int fd = rb->open(QUEUE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    uint32_t h[4] = { QUEUE_MAGIC, (uint32_t)q_n, size, hash };
    rb->write(fd, h, sizeof h);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < q_n; i++) {
            int32_t idx = trk[(pass ? q_order : q_orig)[i]].idx;
            rb->write(fd, &idx, sizeof idx);
        }
    rb->close(fd);
}

static int track_of_idx(int32_t idx)
{
    for (int t = 0; t < ntrk; t++) if (trk[t].idx == idx) return t;
    return -1;
}

static void queue_load(void)
{
    q_owned = false;
    int fd = rb->open(QUEUE_FILE, O_RDONLY);
    if (fd < 0) return;
    uint32_t h[4], size, hash;
    bool ok = rb->read(fd, h, sizeof h) == sizeof h && h[0] == QUEUE_MAGIC &&
              h[1] > 0 && (int)h[1] <= maxtrk && (int)h[1] == rb->playlist_amount() &&
              control_print(h[2], &size, &hash) && hash == h[3];
    for (int pass = 0; ok && pass < 2; pass++)
        for (int i = 0; ok && i < (int)h[1]; i++) {
            int32_t idx;
            int t = rb->read(fd, &idx, sizeof idx) == sizeof idx ? track_of_idx(idx) : -1;
            if (t < 0) ok = false; else (pass ? q_order : q_orig)[i] = t;
        }
    rb->close(fd);
    if (ok) { q_n = h[1]; q_owned = true; }
    TRACE("queue restored=%d n=%d", ok, ok ? q_n : 0);
}
#endif

/* ------------------------------------------------------------ the clicker as a speaker
 * The nano's clicker is a small piezo driven by timer D, which Rockbox uses
 * for its key clicks. Here it plays the music: timer D runs as a PWM output
 * at 47 kHz (beyond hearing, and beyond what the piezo can follow), and the
 * width of each pulse follows the music, set ~15,000 times a second by
 * timer C, the timer Rockbox lends to plugins. The music comes from the
 * mixer's buffer hook (each block of Rockbox's output as it starts to play),
 * averaged down to mono at a third of its rate into a ring that timer C
 * empties. On the way the bass the clicker can't play is taken out, and the
 * music is squeezed to the clicker's full swing whatever its level (quiet
 * passages brought up, peaks clipped as the volume goes up): the clicker
 * is quiet, so it needs all of it. Gramophone mode, as it sounds.
 *
 * Only while ORBIT is open, and only while music plays. */
#define SPK_RING   2048                 /* ~140 ms: three of Rockbox's 46 ms blocks */
#define SPK_PERIOD 512                  /* PWM period in 24 MHz ticks: 47 kHz, 9 bits */
#define SPK_MID    (SPK_PERIOD / 2)

static int spk_mode = SPK_OFF;          /* what you chose */
static bool spk_on;                     /* playing on the clicker now */
static uint16_t spk_ring[SPK_RING];     /* pulse widths */
static volatile unsigned spk_w, spk_r;  /* written by the hook, read by the timer */
static volatile bool spk_primed;        /* half full before playing (again) */
static volatile int spk_click;          /* a key click, mixed in: samples left */
static int spk_div = 3, spk_n, spk_acc; /* frames per sample; the sample being summed */
static volatile int spk_target;         /* how far the music's peaks swing the pulse width */
static int spk_xp, spk_hp, spk_env = 1 << 14;   /* the bass filter, and the music's level */
static unsigned spk_freq, spk_rate;     /* the mixer's rate, and the clicker's */
static bool spk_timer;                  /* timer C is ours */
static volatile bool spk_lost;          /* ... and someone else took it */
static long spk_fed, click_at = -100;   /* samples the hook made; when ORBIT last clicked */
static long spk_since;                  /* when it went on */
static long spk_away = -HZ;             /* when Rockbox last took the clicker back */

/* Rockbox's next block of output: stereo, 16 bits, at the mixer's rate */
static void spk_buffer(const void *start, size_t size)
{
    const int16_t *x = start;
    int frames = size / 4, n = spk_n, acc = spk_acc, div = spk_div, made = 0;
    int xp = spk_xp, hp = spk_hp, env = spk_env;
    /* this block's gain: the music's recent peaks (env, in acc's units) to
     * spk_target, in 1/65536ths (the floor: quieter than -36 dB is hiss, not music) */
    int floor = 1024 * div, g = (spk_target << 16) / (env > floor ? env : floor);
    unsigned w = spk_w;
    for (int i = 0; i < frames; i++, x += 2) {
        acc += x[0] + x[1];                      /* 2*div samples: up to 65536*div */
        if (++n < div) continue;
        hp = acc - xp + ((hp * 27) >> 5);        /* the bass out: one pole, ~370 Hz */
        xp = acc;
        int a = hp < 0 ? -hp : hp;               /* the level: peaks, let go over ~0.3 s */
        env = a > env ? a : env - (env >> 12);
        int v = ((hp >> 4) * g) >> 12;
        v = v > SPK_MID - 4 ? SPK_MID - 4 : v < 4 - SPK_MID ? 4 - SPK_MID : v;
        if (w - spk_r < SPK_RING) spk_ring[w++ % SPK_RING] = (uint16_t)(SPK_MID + v);
        acc = 0; n = 0; made++;
    }
    spk_fed += made;
    spk_w = w; spk_n = n; spk_acc = acc;
    spk_xp = xp; spk_hp = hp; spk_env = env;
}

#if PLUGIN_API_VERSION >= 287
static void spk_sampr(uint32_t sampr) { (void)sampr; }   /* picked up by spk_update */
static const struct mixer_buffer_cbs spk_cbs = { spk_buffer, spk_sampr };
#define SPK_HOOK(on) rb->mixer_channel_set_buffer_hook(PCM_MIXER_CHAN_PLAYBACK, (on) ? &spk_cbs : NULL)
#else
#define SPK_HOOK(on) rb->mixer_channel_set_buffer_hook(PCM_MIXER_CHAN_PLAYBACK, (on) ? spk_buffer : NULL)
#endif

#ifndef SIMULATOR
/* timer C: the next pulse width (or a click's), into timer D */
static void spk_tick(void)
{
    static int last = SPK_MID;
    unsigned r = spk_r, have = spk_w - r;
    if (!have) spk_primed = false;                 /* ran dry: wait for half a ring */
    else if (!spk_primed && have >= SPK_RING / 2) spk_primed = true;
    if (spk_primed) { last = spk_ring[r % SPK_RING]; spk_r = r + 1; }
    int d = last;
    if (spk_click > 0) {                            /* 1.25 kHz for 3 ms, as Rockbox clicks */
        spk_click--;
        d = (spk_click / 6) & 1 ? SPK_PERIOD - SPK_PERIOD / 8 : SPK_PERIOD / 8;
    }
    TDDATA0 = d;
}

static void spk_timer_gone(void) { spk_lost = true; TDCMD = 1 << 1; }   /* someone else took timer C */
/* timer D as spk_start sets it: PWM from PCLK/2, no interrupts */
#define SPK_TDCON 0x0010
static bool spk_timer_d_ours(void) { return (TDCON & 0x3f70) == SPK_TDCON; }
static bool spk_headphones(void) { return (PDAT14 & (1 << 5)) != 0; }
#else
static bool spk_headphones(void) { return true; }   /* the simulator: always in */
#endif

#ifdef SIMULATOR
/* for the tests: how much music played while it was on (the simulator's
 * audio needn't keep to the clock), from the song's position, sampled as
 * spk_update goes: a song that's changed counts the rest of the last one */
static long spk_played;
static unsigned long spk_el, spk_len;
static void spk_measure(bool start)
{
    struct mp3entry *id3 = rb->audio_current_track();
    if (!id3) return;
    if (start) spk_played = 0;
    else if (id3->length == spk_len && id3->elapsed >= spk_el) spk_played += id3->elapsed - spk_el;
    else spk_played += (spk_len > spk_el ? spk_len - spk_el : 0) + id3->elapsed;
    spk_el = id3->elapsed; spk_len = id3->length;
}
#else
#define spk_measure(start) do { } while (0)
#endif

static void spk_volume(void)
{
    /* the peaks reach the clicker's full swing at 40% volume, and are
     * clipped further above it: 2.5 times over at 100% */
    int pct = player_volume();
    spk_target = SPK_MID * pct / 40;
}

static void spk_stop(void)
{
    if (!spk_on) return;
    spk_on = false;
    SPK_HOOK(false);
#ifndef SIMULATOR
    if (spk_timer && !spk_lost) rb->timer_unregister();
    if (spk_timer_d_ours()) TDCMD = 1 << 1;        /* timer D stopped: the clicker's free */
#endif
    spk_timer = false;
    spk_measure(false);
    TRACE("speaker on=0 fed=%ld ticks=%ld played=%ld", spk_fed, *rb->current_tick - spk_since, spk_played);
}

static bool spk_start(void)
{
    spk_freq = rb->mixer_get_frequency();
    spk_div = MAX(1, (int)(spk_freq + 8000) / 16000);   /* 44.1 kHz: 3, 14.7 kHz on the clicker */
    spk_rate = spk_freq / spk_div;
    spk_w = spk_r = 0; spk_n = spk_acc = 0; spk_primed = false; spk_click = 0; spk_fed = 0; spk_lost = false;
    spk_xp = spk_hp = 0; spk_env = 1 << 14;
    spk_volume();
#ifndef SIMULATOR
    /* timer D: PWM, PCLK/2 (24 MHz), no interrupts (Rockbox's beeper counts
     * them down and stops the timer) */
    TDCMD = 1 << 1;
    TDCON = TDCON;
    TDPRE = 0;
    TDCON = SPK_TDCON;                             /* (no interrupts, start, PCLK/2, PWM) */
    TDDATA0 = SPK_MID;
    TDDATA1 = SPK_PERIOD;
    TDCMD = 1 << 0;
    if (!rb->timer_register(1, spk_timer_gone, TIMER_FREQ / spk_rate, spk_tick)) {
        TDCMD = 1 << 1;
        TRACE("speaker no timer");
        return false;
    }
    spk_timer = true;
#endif
    spk_on = true;
    spk_since = *rb->current_tick;
    spk_measure(true);
    SPK_HOOK(true);
    TRACE("speaker on=1 rate=%u", spk_rate);
    return true;
}

/* each frame: on while music plays and the mode says so */
static void spk_update(void)
{
    static long checked;
    long now = *rb->current_tick;
    if (now - checked < HZ / 5) return;
    checked = now;
    int st = rb->audio_status();
    bool want = (spk_mode == SPK_ALWAYS || (spk_mode == SPK_AUTO && !spk_headphones()))
                && (st & AUDIO_STATUS_PLAY) && !(st & AUDIO_STATUS_PAUSE);
    if (spk_on && (spk_lost || rb->mixer_get_frequency() != spk_freq)) spk_stop();   /* timer gone, or the rate changed */
#ifndef SIMULATOR
    /* Rockbox beeping on the clicker itself (its interrupt counts the beep
     * down, so it's left alone): give way, and come back once it's done
     * (its longest beep is 0.2 s) */
    if (spk_on && !spk_timer_d_ours()) { spk_away = now; spk_stop(); }
#endif
    if (want && !spk_on && !spk_lost && now - click_at > 2 && now - spk_away > HZ / 2)
        spk_start();                                 /* (after any click has finished) */
    else if (!want) spk_stop();
    if (spk_on) { spk_volume(); spk_measure(false); }
}

/* The wheel's tick comes from the nano's own clicker (a piezo), as with
 * Apple's firmware, not the headphones. Rockbox's keyclick_click() drives
 * the piezo when its "hardware keyclick" setting is on (off by default), so
 * that's switched on for just this call, with Rockbox's headphone click off.
 * Nothing in between yields, so nothing else sees the change. */
void plat_click(void)
{
    click_at = *rb->current_tick;
    if (spk_on) { spk_click = 48; TRACE("click speaker"); return; }   /* the clicker's playing: mixed in */
#ifdef HAVE_HARDWARE_CLICK
    struct user_settings *gs = rb->global_settings;
    bool hw = gs->keyclick_hardware;
    int vol = gs->keyclick;
    gs->keyclick_hardware = true;
    gs->keyclick = 0;
    rb->keyclick_click(true, BUTTON_SCROLL_FWD);
    gs->keyclick_hardware = hw;
    gs->keyclick = vol;
#else
    rb->beep_play(4000, 2, 1200);
#endif
    TRACE("click");
}

/* ------------------------------------------------------- the rest of the iPod */

/* Rockbox's own sleep timer, the one in its Sleep Timer menu: when it runs
 * out Rockbox fades the music and switches the iPod off */
int plat_sleep(int minutes)
{
    if (minutes >= 0) rb->set_sleeptimer_duration(minutes);
    int left = rb->get_sleep_timer();
    if (minutes >= 0) TRACE("sleep minutes=%d left=%d", minutes, left);
    return left;
}

/* Switch off as holding ⏯ does in Rockbox: it saves where the music is (to
 * carry on from) and its settings first. It can refuse, while the database
 * is busy being written, and says so itself. */
void plat_power_off(void)
{
    spk_stop();
    if (film_on) plat_movie_close();          /* the music to carry on with, not the film's sound */
    TRACE("power off");
    path_done();
    rb->default_event_handler(SYS_POWEROFF);
    TRACE("power off refused");
}

/* ORBIT's own settings, and what the start screen was before ORBIT took it */
#define PREFS_FILE CACHE_DIR "/prefs.dat"
#define PREFS_MAGIC 0x3150424fUL                     /* "OBP1" */
static struct { uint32_t magic, prefs; int32_t prev_start; } prefs = { PREFS_MAGIC, 0, -1 };

static void prefs_write(void)
{
    rb->mkdir(CACHE_DIR);
    int fd = rb->open(PREFS_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) { rb->write(fd, &prefs, sizeof prefs); rb->close(fd); }
}

/* (the clicker speaker's mode rides along, in bits 12-13) */
void plat_save_prefs(uint32_t p)
{
    prefs.prefs = (p & ~0x7000u) | (uint32_t)spk_mode << 12 | (uint32_t)sc_on << 14;
    prefs_write();
    TRACE("prefs %lx", (unsigned long)prefs.prefs);
}

int plat_speaker(int mode)
{
    if (mode >= SPK_OFF && mode <= SPK_ALWAYS && mode != spk_mode) {
        spk_mode = mode;
        plat_save_prefs(prefs.prefs);
        TRACE("speaker mode=%d", mode);
    }
    return spk_mode;
}

static bool prefs_read(void)
{
    int fd = rb->open(PREFS_FILE, O_RDONLY);
    if (fd < 0) return false;
    bool ok = rb->read(fd, &prefs, sizeof prefs) == sizeof prefs && prefs.magic == PREFS_MAGIC;
    rb->close(fd);
    if (!ok) { prefs.magic = PREFS_MAGIC; prefs.prefs = 0; prefs.prev_start = -1; }
    return ok;
}

/* Open at power-on: Rockbox's own Start Screen setting set to "Plugin", with
 * ORBIT as the plugin, exactly as Settings > General Settings >
 * Startup/Shutdown > Start Screen leaves it: the setting, plus ORBIT's entry
 * first in rocks/plugin.dat under the Start Screen key. Turning it off puts
 * back the start screen there was before. Rockbox 4.0 and later; 3.15 can
 * only start in its own screens. */
#if !OLD_API
#define START_PLUGIN (GO_TO_PLUGIN + 2)                 /* start_in_screen's value for it */

static uint32_t start_key(void)
{
    uint32_t h;
    open_plugin_get_hash(rb->str(LANG_START_SCREEN), &h);
    return h;
}
static uint32_t entry_csum(int32_t lang_id)
{
    return OPEN_PLUGIN_CHECKSUM + (lang_id <= OPEN_PLUGIN_LANG_INVALID ? 0 : LANG_LAST_INDEX_IN_ARRAY);
}

/* the start screen's plugin, as Rockbox finds it: the first entry under the key */
static bool start_is_orbit(void)
{
    static struct open_plugin_entry_t e;
    int fd = rb->open(OPEN_PLUGIN_DAT, O_RDONLY);
    if (fd < 0) return false;
    uint32_t key = start_key();
    bool orbit = false;
    while (rb->read(fd, &e, sizeof e) == sizeof e)
        if (e.lang_id == LANG_START_SCREEN || e.hash == key) {
            e.path[OPEN_PLUGIN_BUFSZ] = 0;
            orbit = e.checksum == entry_csum(e.lang_id) &&
                    !rb->strcasecmp(e.path, rb->plugin_get_current_filename());
            break;
        }
    rb->close(fd);
    return orbit;
}

/* ORBIT's entry first, then every other entry as it was (as Rockbox's own
 * update does, through a new file swapped in) */
static bool start_set_orbit(void)
{
    static struct open_plugin_entry_t e;
    const char *me = rb->plugin_get_current_filename(), *base = rb->strrchr(me, '/');
    rb->memset(&e, 0, sizeof e);
    e.hash = start_key();
    e.lang_id = LANG_START_SCREEN;
    e.checksum = entry_csum(LANG_START_SCREEN);
    rb->strlcpy(e.name, base ? base + 1 : me, sizeof e.name);
    rb->strlcpy(e.path, me, sizeof e.path);
    int out = rb->open(OPEN_PLUGIN_DAT ".orbit", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (out < 0) return false;
    bool ok = rb->write(out, &e, sizeof e) == sizeof e;
    uint32_t key = e.hash;
    int in = rb->open(OPEN_PLUGIN_DAT, O_RDONLY);
    if (in >= 0) {
        while (ok && rb->read(in, &e, sizeof e) == sizeof e)
            if (e.lang_id != LANG_START_SCREEN && e.hash != key)
                ok = rb->write(out, &e, sizeof e) == sizeof e;
        rb->close(in);
    }
    rb->close(out);
    if (ok) {
        rb->remove(OPEN_PLUGIN_DAT);
        ok = rb->rename(OPEN_PLUGIN_DAT ".orbit", OPEN_PLUGIN_DAT) >= 0;
    }
    if (!ok) rb->remove(OPEN_PLUGIN_DAT ".orbit");
    return ok;
}
#endif

int plat_autostart(int on)
{
#if OLD_API
    (void)on;
    return -1;
#else
    struct user_settings *gs = rb->global_settings;
    bool now = gs->start_in_screen == START_PLUGIN && start_is_orbit();
    if (on < 0 || on == now) return now;
    if (on) {
        if (!start_set_orbit()) { TRACE("autostart failed"); return now; }
        if (gs->start_in_screen != START_PLUGIN) prefs.prev_start = gs->start_in_screen;
        gs->start_in_screen = START_PLUGIN;
    } else {
        /* what it was before; the main menu if that was ORBIT too */
        int was = prefs.prev_start;
        gs->start_in_screen = was >= 0 && was != START_PLUGIN ? was : GO_TO_ROOT + 2;
    }
    rb->settings_save();
    prefs_write();
    TRACE("autostart on=%d screen=%d", on, gs->start_in_screen);
    return on;
#endif
}

/* ------------------------------------------------------------ the sound
 * ORBIT's EQ presets are settings for Rockbox's own ten-band equaliser
 * (eqpresets.h, made by tools/eqfit.py): picking one sets its bands and
 * precut and switches the equaliser on, as Rockbox's EQ menu would, and
 * Rockbox's EQ menu shows them. Rockbox 4.0 and later apply them at once,
 * through the setting's own callback; 3.15 gives plugins no way to, so
 * they're saved and heard from its next start (Off is heard at once). */
#define ORBIT_EQ_SETTINGS
#include "eqpresets.h"

#if PLUGIN_API_VERSION >= 287
#define EQ_TYPE(b) ((b) == 0 ? EQ_FILTER_LOW_SHELF : (b) == EQ_NUM_BANDS - 1 ? EQ_FILTER_HIGH_SHELF : EQ_FILTER_PEAK)
#endif

static bool eq_is(int k)
{
    const struct user_settings *gs = rb->global_settings;
    if ((int)gs->eq_precut != eq_settings[k].precut) return false;
    for (int b = 0; b < EQ_NUM_BANDS; b++) {
        const struct eq_band_setting *e = &gs->eq_band_settings[b];
        if (e->cutoff != eq_settings[k].band[b][0] || e->q != eq_settings[k].band[b][1] ||
            e->gain != eq_settings[k].band[b][2]) return false;
#if PLUGIN_API_VERSION >= 287
        if (e->type != EQ_TYPE(b)) return false;
#endif
    }
    return true;
}

int plat_eq(int preset)
{
    struct user_settings *gs = rb->global_settings;
    if (preset >= 0 && preset <= EQ_PRESETS) {
        if (preset) {
            int k = preset - 1;
            gs->eq_precut = eq_settings[k].precut;
            for (int b = 0; b < EQ_NUM_BANDS; b++) {
                struct eq_band_setting *e = &gs->eq_band_settings[b];
#if PLUGIN_API_VERSION >= 287
                e->type = EQ_TYPE(b);
#endif
                e->cutoff = eq_settings[k].band[b][0];
                e->q = eq_settings[k].band[b][1];
                e->gain = eq_settings[k].band[b][2];
            }
        }
#if OLD_API
        gs->eq_enabled = preset > 0;
        if (!preset) rb->dsp_eq_enable(false);
#else
        apply_bool(&gs->eq_enabled, preset > 0);
#endif
        rb->settings_save();
        TRACE("eq preset=%d enabled=%d precut=%u band0=%d/%d/%d band9=%d/%d/%d", preset, gs->eq_enabled,
              gs->eq_precut, gs->eq_band_settings[0].cutoff, gs->eq_band_settings[0].q, gs->eq_band_settings[0].gain,
              gs->eq_band_settings[9].cutoff, gs->eq_band_settings[9].q, gs->eq_band_settings[9].gain);
    }
    if (!gs->eq_enabled) return 0;
    for (int k = 0; k < EQ_PRESETS; k++) if (eq_is(k)) return k + 1;
    return -1;
}

int plat_eq_live(void) { return !OLD_API; }

/* Crossfade: Rockbox's own, as its Sound Settings set it (when a song ends
 * by itself). Before Rockbox's development builds it's heard from the next
 * start: there's no way for a plugin to apply it. */
int plat_crossfade(int on)
{
    struct user_settings *gs = rb->global_settings;
    if ((on == 0 || on == 1) && (gs->crossfade != 0) != on) {
        gs->crossfade = on;                                 /* 1: "auto track change" */
#if PLUGIN_API_VERSION >= 287
        rb->settings_apply(false);
        sc_apply(st_track, true);                           /* that put the volume back */
#endif
        rb->settings_save();
        TRACE("crossfade on=%d live=%d", on, plat_crossfade_live());
    }
    return gs->crossfade != 0;
}
int plat_crossfade_live(void) { return PLUGIN_API_VERSION >= 287; }

int plat_soundcheck(int on)
{
    if ((on == 0 || on == 1) && sc_on != on) {
        sc_on = on;
        plat_save_prefs(prefs.prefs);
        sc_apply(st_track, false);
        TRACE("soundcheck on=%d", on);
    }
    return sc_on;
}

/* the core's sim-only transport hooks, unused here */
void plat_audio_start(int t) { (void)t; }
void plat_audio_pause(int p) { (void)p; }
uint32_t plat_audio_elapsed(void) { return 0; }
void plat_audio_seek(uint32_t ms) { (void)ms; }
int plat_audio_ended(void) { return 0; }
void plat_audio_volume(int pct) { (void)pct; }

/* ------------------------------------------------------------------ cover art */

#define ART_SLOTS 6
#define ART_BYTES (ART * ART * 2)

static uint16_t *art_px[ART_SLOTS];
static int art_al[ART_SLOTS];
static unsigned art_use[ART_SLOTS], art_clock;
static unsigned char *art_state;          /* per album: 0 unknown, 1 wanted, 2 none */
static unsigned char *decode_buf; static size_t decode_size;
static int want[8], nwant;

const uint16_t *lib_album_art(int al)
{
    if (al < 0 || al >= nalb || film_on) return NULL;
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

/* ---------------------------------------------------- covers inside files
 * Rockbox tells plugins where a cover sits inside a track, but only a plain
 * one, and older Rockbox misses many: it can't follow ID3 unsynchronisation
 * (3.15/4.0), puts covers with UTF-16 descriptions one byte off (3.15/4.0),
 * stops at the first picture even when that's a PNG it can't draw, and 3.15
 * doesn't look inside Ogg files at all. When Rockbox comes up empty ORBIT
 * reads the tag itself and takes the first JPEG picture in an ID3v2.2/2.3/2.4
 * tag (APIC/PIC), a FLAC PICTURE block, or an Ogg Vorbis/Opus comment
 * (METADATA_BLOCK_PICTURE, or the older COVERART), copying it to a scratch
 * file for Rockbox's JPEG decoder. Same covers on every Rockbox version. */

#define UNWRAP_FILE CACHE_DIR "/unwrap.jpg"
#define BIG 0x7fffffffL

/* A buffered reader over a file, optionally undoing ID3 unsynchronisation
 * (a 0x00 that follows a 0xFF is dropped). */
static struct {
    int fd; long fpos;               /* file offset of buf[0] */
    int len, pos;
    long left;                       /* raw bytes the reader may still use */
    long taken;                      /* bytes handed out (after de-unsyncing) */
    bool unsync; int last;
    unsigned char buf[1024];
} R;

static void rd_open(int fd, long at, long left)
{
    rb->lseek(fd, at, SEEK_SET);
    R.fd = fd; R.fpos = at; R.len = R.pos = 0; R.left = left; R.taken = 0;
    R.unsync = false; R.last = -1;
}

static int rd_raw(void)
{
    if (R.left <= 0) return -1;
    if (R.pos == R.len) {
        R.fpos += R.len;
        R.len = rb->read(R.fd, R.buf, sizeof R.buf);
        R.pos = 0;
        if (R.len <= 0) { R.len = 0; R.left = 0; return -1; }
    }
    R.left--;
    return R.buf[R.pos++];
}

static int rd_byte(void)
{
    int c = rd_raw();
    if (R.unsync && c == 0 && R.last == 0xff) c = rd_raw();
    R.last = c == 0xff ? 0xff : 0;     /* FF 00 00: only the first 00 goes */
    if (c >= 0) R.taken++;
    return c;
}

static void rd_skip_raw(long n)        /* by seeking where it can */
{
    if (n > R.left) n = R.left;
    if (n <= 0) return;
    R.left -= n;
    if (n <= R.len - R.pos) { R.pos += n; return; }
    long to = R.fpos + R.pos + n;
    rb->lseek(R.fd, to, SEEK_SET);
    R.fpos = to; R.len = R.pos = 0;
}

static void rd_skip(long n)            /* n bytes as read (de-unsynced) */
{
    if (!R.unsync) rd_skip_raw(n);
    else while (n-- > 0 && rd_byte() >= 0) ;
}

static uint32_t rd_be(int n)
{
    uint32_t v = 0;
    for (int i = 0; i < n; i++) { int c = rd_byte(); v = v << 8 | (c < 0 ? 0 : c); }
    return v;
}

static uint32_t syncsafe(uint32_t v)
{
    return (v & 0x7f) | (v >> 1 & 0x3f80) | (v >> 2 & 0x1fc000) | (v >> 3 & 0xfe00000);
}

/* the extracted JPEG */
static int out_fd, out_n;
static unsigned char out_buf[1024];
static bool out_open(void)
{
    rb->mkdir(CACHE_DIR);
    out_fd = rb->open(UNWRAP_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    out_n = 0;
    return out_fd >= 0;
}
static void out_byte(int c)
{
    out_buf[out_n++] = c;
    if (out_n == (int)sizeof out_buf) { rb->write(out_fd, out_buf, out_n); out_n = 0; }
}
static void out_close(void) { if (out_n) rb->write(out_fd, out_buf, out_n); rb->close(out_fd); }

/* Copy a picture whose first bytes are a and b, then up to n more from
 * next(), if it's a JPEG. */
static bool copy_jpeg(int a, int b, long n, int (*next)(void))
{
    if (a != 0xff || b != 0xd8 || !out_open()) return false;
    out_byte(a); out_byte(b);
    int c;
    while (n-- > 0 && (c = next()) >= 0) out_byte(c);
    out_close();
    return true;
}

/* ID3v2: the body of an APIC (or v2.2 PIC) frame, n bytes as read */
static bool id3_picture(int ver, long n)
{
    long start = R.taken;
    int enc = rd_byte(), c;
    if (ver == 2) rd_skip(3);                                /* "JPG"/"PNG" */
    else while ((c = rd_byte()) > 0) ;                       /* MIME type */
    rd_byte();                                               /* picture type */
    if (enc == 1 || enc == 2) {                              /* UTF-16: ends 00 00 */
        for (;;) {
            int a = rd_byte(), b = rd_byte();
            if (a < 0 || b < 0 || R.taken - start > n) return false;
            if (!a && !b) break;
        }
    } else
        while ((c = rd_byte()) > 0) ;
    if (R.taken - start + 2 > n) return false;
    int a = rd_byte(), b = rd_byte();
    return copy_jpeg(a, b, n - (R.taken - start), rd_byte);
}

/* The same readers find a song's words (see plat_lyrics) */
static int ext_mode;                   /* 0: its cover; 1: its words */
#define LYR_BYTES 4096
static char lyr_text[LYR_BYTES];
static int lyr_put;
static void lyr_ucs(uint32_t u)        /* a character, as UTF-8 */
{
    if (lyr_put > LYR_BYTES - 5 || !u) return;
    if (u < 0x80) lyr_text[lyr_put++] = (char)u;
    else if (u < 0x800) { lyr_text[lyr_put++] = (char)(0xc0 | u >> 6); lyr_text[lyr_put++] = (char)(0x80 | (u & 63)); }
    else if (u < 0x10000) {
        lyr_text[lyr_put++] = (char)(0xe0 | u >> 12); lyr_text[lyr_put++] = (char)(0x80 | (u >> 6 & 63));
        lyr_text[lyr_put++] = (char)(0x80 | (u & 63));
    } else {
        lyr_text[lyr_put++] = (char)(0xf0 | u >> 18); lyr_text[lyr_put++] = (char)(0x80 | (u >> 12 & 63));
        lyr_text[lyr_put++] = (char)(0x80 | (u >> 6 & 63)); lyr_text[lyr_put++] = (char)(0x80 | (u & 63));
    }
}
/* ID3's unsynchronised lyrics (USLT, ULT in 2.2): encoding, language, a
 * description, then the words, in that encoding */
static bool id3_lyrics(long n)
{
    long start = R.taken;
    int enc = rd_byte();
    rd_skip(3);
    bool wide = enc == 1 || enc == 2, little = enc == 1;
    for (bool desc = true; R.taken - start < n;) {
        uint32_t u;
        if (!wide) {
            int c = rd_byte();
            if (c < 0) break;
            if (desc) { if (!c) desc = false; continue; }
            if (!c) break;
            if (enc == 3 || c < 0x80) { if (lyr_put < LYR_BYTES - 1) lyr_text[lyr_put++] = (char)c; }
            else lyr_ucs((uint32_t)c);
            continue;
        }
        int a = rd_byte(), b = rd_byte();
        if (a < 0 || b < 0) break;
        if (enc == 1 && a == 0xff && b == 0xfe) { little = true; continue; }      /* each string's BOM */
        if (enc == 1 && a == 0xfe && b == 0xff) { little = false; continue; }
        u = little ? (uint32_t)(a | b << 8) : (uint32_t)(a << 8 | b);
        if (desc) { if (!u) desc = false; continue; }
        if (!u) break;
        if (u >= 0xd800 && u < 0xdc00 && R.taken - start + 2 <= n) {
            int c = rd_byte(), d = rd_byte();
            uint32_t lo = little ? (uint32_t)(c | d << 8) : (uint32_t)(c << 8 | d);
            u = 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00);
        }
        lyr_ucs(u);
    }
    return lyr_put > 0;
}
static bool id3_want(int ver, long n) { return ext_mode ? id3_lyrics(n) : id3_picture(ver, n); }

static bool id3_extract(int fd)
{
    unsigned char h[10];
    if (rb->read(fd, h, 10) != 10 || rb->memcmp(h, "ID3", 3)) return false;
    int ver = h[3], flags = h[5];
    if (ver < 2 || ver > 4 || (ver == 2 && (flags & 0x40))) return false;   /* 2.2 compressed */
    long size = syncsafe((uint32_t)h[6] << 24 | h[7] << 16 | h[8] << 8 | h[9]);
    bool all_unsync = flags & 0x80;
    rd_open(fd, 10, size);
    /* in 2.2 and 2.3 unsynchronisation covers the whole tag, frame headers
     * and sizes included; in 2.4 it's per frame */
    R.unsync = ver < 4 && all_unsync;
    if (ver >= 3 && (flags & 0x40)) {                        /* extended header */
        uint32_t n = rd_be(4);
        if (ver == 3) rd_skip(n);
        else rd_skip_raw((long)syncsafe(n) - 4);
    }
    int idlen = ver == 2 ? 3 : 4;
    while (R.left > 2 * idlen) {
        char id[4] = { 0 };
        for (int i = 0; i < idlen; i++) { int c = rd_byte(); id[i] = c < 0 ? 0 : c; }
        if (!id[0]) break;                                   /* padding */
        long fsize; int fl = 0;
        if (ver == 2) fsize = rd_be(3);
        else {
            uint32_t v = rd_be(4);
            fsize = ver == 4 ? (long)syncsafe(v) : (long)v;
            fl = rd_be(2);
        }
        if (fsize <= 0 || fsize > size) break;
        bool pic = ext_mode ? !rb->memcmp(id, ver == 2 ? "ULT" : "USLT", idlen)
                            : !rb->memcmp(id, ver == 2 ? "PIC" : "APIC", idlen);
        if (ver == 4) {
            /* the size is of the bytes on disk */
            long after = R.left - fsize;
            R.left = fsize;
            if (pic && !(fl & 0x0c)) {                       /* not compressed or encrypted */
                R.unsync = (fl & 0x02) || all_unsync;
                R.last = 0;
                if (fl & 0x40) rd_byte();                    /* group id */
                if (fl & 0x01) rd_be(4);                     /* data length */
                if (id3_want(4, R.left)) return true;      /* R.left bounds it */
                R.unsync = false;
            }
            rd_skip_raw(R.left);
            R.left = after;
        } else {
            /* the size is as read, after de-unsyncing */
            long start = R.taken;
            if (pic && !(ver == 3 && (fl & 0xc0))) {         /* not compressed or encrypted */
                long n = fsize;
                if (ver == 3 && (fl & 0x20)) { rd_byte(); n--; }   /* group id */
                if (id3_want(ver, n)) return true;
            }
            rd_skip(fsize - (R.taken - start));
        }
    }
    return false;
}

/* FLAC: metadata blocks after "fLaC"; type 6 is a picture */
static bool flac_picture(long n)       /* the PICTURE block body, n bytes */
{
    long start = R.taken;
    rd_be(4);                                                /* picture type */
    rd_skip(rd_be(4));                                       /* MIME type */
    rd_skip(rd_be(4));                                       /* description */
    rd_skip(16);                                             /* size, depth, colours */
    long len = rd_be(4);
    if (R.taken - start + len > n || len < 2) return false;
    int a = rd_byte(), b = rd_byte();
    return copy_jpeg(a, b, len - 2, rd_byte);
}

static uint32_t le_from(int (*next)(void))
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) { int c = next(); v |= (uint32_t)(c < 0 ? 0 : c) << (8 * i); }
    return v;
}
/* a Vorbis comment block's words, after its vendor string */
static bool vc_lyrics(int (*next)(void), uint32_t count)
{
    for (uint32_t k = 0; k < count; k++) {
        long len = le_from(next), used = 0;
        char key[24]; int kl = 0, c = 0;
        while (used < len && (c = next()) >= 0) {
            used++;
            if (c == '=') break;
            if (kl < (int)sizeof key - 1) key[kl++] = (char)c;
        }
        if (c < 0) return false;
        key[kl] = 0;
        if (c == '=' && (!rb->strcasecmp(key, "LYRICS") || !rb->strcasecmp(key, "UNSYNCEDLYRICS"))) {
            for (; used < len && (c = next()) >= 0; used++) if (lyr_put < LYR_BYTES - 1) lyr_text[lyr_put++] = (char)c;
            return lyr_put > 0;
        }
        for (; used < len; used++) if (next() < 0) return false;
    }
    return false;
}

static bool flac_extract(int fd)
{
    rd_open(fd, 4, BIG);
    for (;;) {
        int h = rd_byte();
        if (h < 0) return false;
        long len = rd_be(3), start = R.taken;
        if (ext_mode && (h & 0x7f) == 4) {
            for (uint32_t n = le_from(rd_byte); n > 0 && rd_byte() >= 0; n--) ;   /* vendor */
            return vc_lyrics(rd_byte, le_from(rd_byte));
        }
        if (!ext_mode && (h & 0x7f) == 6 && flac_picture(len)) return true;
        rd_skip(len - (R.taken - start));
        if (h & 0x80) return false;                          /* that was the last block */
    }
}

/* Ogg: the comment header is the second packet of the stream; it starts on
 * the second page and may run across several. */
static unsigned char og_lace[255];
static int og_nseg, og_iseg;
static long og_seg;                    /* bytes left in this run of segments */
static bool og_last;                   /* the packet ends with this run */
static uint32_t og_serial;

static bool og_page(void)
{
    unsigned char h[27];
    for (int i = 0; i < 27; i++) { int c = rd_byte(); if (c < 0) return false; h[i] = c; }
    if (rb->memcmp(h, "OggS", 4)) return false;
    uint32_t serial = h[14] | h[15] << 8 | h[16] << 16 | (uint32_t)h[17] << 24;
    if (og_nseg >= 0 && serial != og_serial) return false;   /* another stream: give up */
    og_serial = serial;
    og_nseg = h[26]; og_iseg = 0;
    for (int i = 0; i < og_nseg; i++) { int c = rd_byte(); if (c < 0) return false; og_lace[i] = c; }
    return true;
}

static int og_byte(void)               /* the next byte of the packet, or -1 */
{
    while (og_seg == 0) {
        if (og_last) return -1;
        if (og_iseg == og_nseg) { if (!og_page()) return -1; continue; }
        int l = og_lace[og_iseg++];
        og_seg = l;
        if (l < 255) og_last = true;
    }
    og_seg--;
    return rd_byte();
}

static uint32_t og_le(void)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) { int c = og_byte(); v |= (uint32_t)(c < 0 ? 0 : c) << (8 * i); }
    return v;
}

/* base64, read from the comment */
static long b64_left;                  /* encoded characters left */
static uint32_t b64_acc; static int b64_bits; static bool b64_end;
static int b64_byte(void)
{
    while (b64_bits < 8) {
        if (b64_left <= 0 || b64_end) return -1;
        b64_left--;
        int c = og_byte(), v;
        if (c < 0 || c == '=') { b64_end = true; return -1; }
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else continue;                                       /* line breaks */
        b64_acc = b64_acc << 6 | v; b64_bits += 6;
    }
    b64_bits -= 8;
    return (b64_acc >> b64_bits) & 0xff;
}
static uint32_t b64_be(void)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) { int c = b64_byte(); v = v << 8 | (c < 0 ? 0 : c); }
    return v;
}
static void b64_skip(uint32_t n) { while (n-- > 0 && b64_byte() >= 0) ; }

static bool ogg_extract(int fd)
{
    rd_open(fd, 0, BIG);
    og_nseg = -1;
    if (!og_page()) return false;
    long first = 0;                                          /* the first page: identification */
    for (int i = 0; i < og_nseg; i++) first += og_lace[i];
    rd_skip_raw(first);
    og_iseg = og_nseg; og_seg = 0; og_last = false;
    static const char vorbis[] = "\x03vorbis", opus[] = "OpusTags";
    char magic[8];
    for (int i = 0; i < 7; i++) { int c = og_byte(); magic[i] = c < 0 ? 0 : c; }
    if (rb->memcmp(magic, vorbis, 7)) {
        int c = og_byte(); magic[7] = c < 0 ? 0 : c;
        if (rb->memcmp(magic, opus, 8)) return false;
    }
    for (uint32_t n = og_le(); n > 0 && og_byte() >= 0; n--) ;   /* vendor */
    uint32_t count = og_le();
    if (ext_mode) return vc_lyrics(og_byte, count);
    for (uint32_t k = 0; k < count; k++) {
        long len = og_le(), used = 0;
        if (len <= 0) continue;
        char key[24]; int kl = 0, c = 0;
        while (used < len && kl < (int)sizeof key - 1 && (c = og_byte()) >= 0) {
            used++;
            if (c == '=') break;
            key[kl++] = c;
        }
        if (c < 0) return false;
        key[kl] = 0;
        bool block = !rb->strcasecmp(key, "METADATA_BLOCK_PICTURE"), raw = !rb->strcasecmp(key, "COVERART");
        if (c == '=' && (block || raw)) {
            b64_left = len - used; b64_acc = 0; b64_bits = 0; b64_end = false;
            if (block) {
                b64_be();                                    /* picture type */
                b64_skip(b64_be());                          /* MIME type */
                b64_skip(b64_be());                          /* description */
                b64_skip(16);                                /* size, depth, colours */
                uint32_t n = b64_be();
                int a = b64_byte(), b = b64_byte();
                if (n >= 2 && copy_jpeg(a, b, n - 2, b64_byte)) return true;
            } else {
                int a = b64_byte(), b = b64_byte();
                if (copy_jpeg(a, b, BIG, b64_byte)) return true;
            }
            used = len - b64_left;
        }
        for (; used < len; used++) if (og_byte() < 0) return false;
    }
    return false;
}

/* MP4 (.m4a, .m4b, .mp4): covers are 'data' atoms in moov/udta/meta/ilst/covr.
 * Rockbox only takes one whose JPEG opens with a JFIF header (FF D8 FF E0),
 * so a JPEG that opens with Exif (as phones and many web images do), or with
 * no header block at all, comes up empty, as does a PNG listed before the
 * JPEG. The picture sits in the file as plain bytes: ORBIT finds the first
 * JPEG and decodes it where it is. */
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* the body of the first atom called name in [at, end), or -1 */
static long mp4_atom(int fd, long at, long end, const char *name, long *size)
{
    while (at + 8 <= end) {
        unsigned char h[16];
        rb->lseek(fd, at, SEEK_SET);
        if (rb->read(fd, h, 8) != 8) return -1;
        long len = be32(h), hdr = 8;
        if (len == 1) {                                      /* 64-bit size */
            if (rb->read(fd, h + 8, 8) != 8 || be32(h + 8)) return -1;
            len = be32(h + 12); hdr = 16;
        } else if (len == 0) len = end - at;                 /* to the end */
        if (len < hdr || len > end - at) return -1;
        if (!rb->memcmp(h + 4, name, 4)) { *size = len - hdr; return at + hdr; }
        at += len;
    }
    return -1;
}

static long mp4_ilst(int fd, long *n)
{
    long end = rb->lseek(fd, 0, SEEK_END), moov, ilst = -1;
    if ((moov = mp4_atom(fd, 0, end, "moov", n)) < 0) return -1;
    long moov_end = moov + *n, a, an;
    /* iTunes puts meta in udta; a few taggers put it straight in moov.
     * meta is a "full" atom: 4 bytes of version and flags first. */
    if ((a = mp4_atom(fd, moov, moov_end, "udta", &an)) >= 0 &&
        (a = mp4_atom(fd, a, a + an, "meta", &an)) >= 0)
        ilst = mp4_atom(fd, a + 4, a + an, "ilst", n);
    if (ilst < 0 && (a = mp4_atom(fd, moov, moov_end, "meta", &an)) >= 0)
        ilst = mp4_atom(fd, a + 4, a + an, "ilst", n);
    return ilst;
}
/* the words: \xa9lyr's data atom, type and locale, then UTF-8 */
static bool mp4_lyrics(int fd)
{
    long n, a, an, dn, ilst = mp4_ilst(fd, &n);
    if (ilst < 0 || (a = mp4_atom(fd, ilst, ilst + n, "\xa9lyr", &an)) < 0 ||
        (a = mp4_atom(fd, a, a + an, "data", &dn)) < 0 || dn <= 8) return false;
    rb->lseek(fd, a + 8, SEEK_SET);
    int len = (int)MIN(dn - 8, (long)LYR_BYTES - 1);
    lyr_put = rb->read(fd, lyr_text, len);
    if (lyr_put < 0) lyr_put = 0;
    return lyr_put > 0;
}
static bool mp4_cover(int fd, long *pos)
{
    long n, a, an, ilst = mp4_ilst(fd, &n);
    if (ilst < 0 || (a = mp4_atom(fd, ilst, ilst + n, "covr", &an)) < 0) return false;
    /* each picture: a 'data' atom of type (4 bytes), locale (4), then the bytes */
    for (long at = a, cend = a + an, dn; (at = mp4_atom(fd, at, cend, "data", &dn)) >= 0; at += dn) {
        unsigned char m[10];
        if (dn < 10 || rb->read(fd, m, 10) != 10) return false;
        if (m[8] == 0xff && m[9] == 0xd8) { *pos = at + 8; return true; }
    }
    return false;
}

/* The first JPEG cover inside the file at path: either copied to
 * UNWRAP_FILE (returns 1) or, where it's stored plainly, at *pos in the
 * file itself (returns 2). 0: none. */
static int extract_cover(const char *path, long *pos)
{
    int fd = rb->open(path, O_RDONLY);
    if (fd < 0) return 0;
    unsigned char m[8];
    int got = 0;
    if (rb->read(fd, m, 8) == 8) {
        rb->lseek(fd, 0, SEEK_SET);
        if (!rb->memcmp(m, "ID3", 3)) got = id3_extract(fd);
        else if (!rb->memcmp(m, "fLaC", 4)) got = flac_extract(fd);
        else if (!rb->memcmp(m, "OggS", 4)) got = ogg_extract(fd);
        else if (!rb->memcmp(m + 4, "ftyp", 4)) got = mp4_cover(fd, pos) ? 2 : 0;
    }
    rb->close(fd);
    return got;
}

/* A song's words: from a .lrc file beside it (lines timed, [mm:ss.xx]),
 * or from its tags (ID3 USLT, MP4 \xa9lyr, Vorbis LYRICS). The last song
 * asked about is remembered. */
static int lyr_track = -1;
static bool lyr_have;
const char *plat_lyrics(int t)
{
    if (t == lyr_track) return lyr_have ? lyr_text : NULL;
    static char path[MAX_PATH];
    lyr_track = t; lyr_have = false; lyr_put = 0;
    if (t < 0 || t >= ntrk || !track_path(t, path, sizeof path)) { path_done(); return NULL; }
    path_done();
    const char *from = "none";
    char *dot = rb->strrchr(path, '.'), ext[8] = "";
    if (dot && rb->strlen(dot) < sizeof ext && dot - path + 5 < (int)sizeof path) {
        rb->strlcpy(ext, dot, sizeof ext);
        rb->strcpy(dot, ".lrc");
        int fd = rb->open(path, O_RDONLY);
        if (fd >= 0) {
            int n = rb->read(fd, lyr_text, LYR_BYTES - 1);
            rb->close(fd);
            lyr_put = n > 0 ? n : 0;
            if (lyr_put >= 3 && !rb->memcmp(lyr_text, "\xef\xbb\xbf", 3)) {    /* a UTF-8 BOM */
                rb->memmove(lyr_text, lyr_text + 3, lyr_put - 3); lyr_put -= 3;
            }
            from = "lrc";
        }
        rb->strcpy(dot, ext);
    }
    if (!lyr_put) {
        int fd = rb->open(path, O_RDONLY);
        unsigned char m[8];
        if (fd >= 0 && rb->read(fd, m, 8) == 8) {
            rb->lseek(fd, 0, SEEK_SET);
            ext_mode = 1;
            if (!rb->memcmp(m, "ID3", 3)) id3_extract(fd);
            else if (!rb->memcmp(m, "fLaC", 4)) flac_extract(fd);
            else if (!rb->memcmp(m, "OggS", 4)) ogg_extract(fd);
            else if (!rb->memcmp(m + 4, "ftyp", 4)) mp4_lyrics(fd);
            ext_mode = 0;
            if (lyr_put) from = "tags";
        }
        if (fd >= 0) rb->close(fd);
    }
    lyr_text[lyr_put] = 0;
    for (int i = 0; i < lyr_put; i++) if (lyr_text[i] && lyr_text[i] != ' ' && lyr_text[i] != '\n' && lyr_text[i] != '\r') { lyr_have = true; break; }
    (void)from;
    TRACE("lyrics track=%d from=%s bytes=%d", t, lyr_have ? from : "none", lyr_put);
    return lyr_have ? lyr_text : NULL;
}

/* --------------------------------------------- the iPod's own copies
 * When iTunes (or the Finder) syncs an iPod it also gives it small copies of
 * every cover, made for its screen: 100x100 pixels on the nano 2G, already
 * in the LCD's own RGB565, in iPod_Control/Artwork. They're there for songs
 * whose files hold no cover at all (covers iTunes fetched itself, or that
 * were added to its library rather than the file) and for ones Rockbox can't
 * decode (PNG; progressive JPEG before 2025). The iTunes database says which
 * song each belongs to: ORBIT reads it once at the start and, for each album,
 * remembers where its picture is. Albums are matched by name and artist, the
 * way ORBIT groups them, or failing that (iTunes' names differ from the
 * tags) by the path of one of their songs. */
#define ITDB_DIR  "/iPod_Control"
#define ITDB_FILE ITDB_DIR "/iTunes/iTunesDB"
#define ARTDB_FILE ITDB_DIR "/Artwork/ArtworkDB"

struct ipa {
    uint32_t key;                     /* the album's name and artist, hashed */
    uint32_t link, dbid_lo, dbid_hi;  /* its picture's id, and the song's */
    uint32_t off;                     /* where the picture is in its file */
    uint16_t fmt, fileno;             /* the file: F<fmt>_<fileno>.ithmb */
    uint16_t side, w, h;              /* side x side stored; w x h of it is the picture */
    int16_t  hpad, vpad;
    uint8_t  linked, found;
};
static struct ipa *ipa;               /* per album, or NULL */
static int ipa_pictures;

/* Songs with artwork whose album wasn't found by name (iTunes' names for it
 * differ from the file's tags): kept by path, to be matched when their
 * album's cover is wanted, as the song's file is known then. */
struct ipu { uint32_t path, link, dbid_lo, dbid_hi; };
static struct ipu *ipu;
static int n_ipu;

/* iTunes' id for each song (0: iTunes doesn't know it), for its playlists,
 * which list songs by id. Looked up one by one: a playlist is read once. */
static uint32_t *tid_of; static int n_it;

static int track_of_tid(uint32_t tid)
{
    if (tid && n_it)
        for (int t = 0; t < ntrk; t++) if (tid_of[t] == tid) return t;
    return -1;
}

/* a path, as the iTunesDB (":iPod_Control:Music:F00:X.mp3") or Rockbox
 * ("/iPod_Control/Music/F00/X.mp3") has it, hashed; FAT ignores case */
static uint32_t path_hash(const char *p)
{
    uint32_t h = 2166136261u;
    for (; *p; p++) {
        unsigned char c = *p == ':' ? '/' : (unsigned char)*p;
        if (c >= 'A' && c <= 'Z') c += 32;
        h = (h ^ c) * 16777619u;
    }
    return h;
}

static uint32_t rd_le(int n)
{
    uint32_t v = 0;
    for (int i = 0; i < n; i++) { int c = rd_byte(); v |= (uint32_t)(c < 0 ? 0 : c) << (8 * i); }
    return v;
}
static long rd_tell(void) { return R.fpos + R.pos; }
static void rd_at(long pos)                 /* move to an offset in the file */
{
    long d = pos - rd_tell();
    if (d >= 0) { R.left = BIG; rd_skip_raw(d); }
    else if (pos >= R.fpos) { R.pos = pos - R.fpos; R.left = BIG; }   /* still in the buffer */
    else rd_open(R.fd, pos, BIG);
}
static bool rd_tag(const char *t)
{
    for (int i = 0; i < 4; i++) if (rd_byte() != (unsigned char)t[i]) return false;
    return true;
}

/* a string record (mhod) of the iTunes database, as UTF-8 */
static void itdb_string(long at, char *out, int max)
{
    rd_at(at + 24);
    uint32_t enc = rd_le(4), len = rd_le(4);
    rd_at(at + 40);
    static unsigned char raw[512];
    if (len > sizeof raw) len = sizeof raw;
    for (uint32_t i = 0; i < len; i++) { int c = rd_byte(); raw[i] = c < 0 ? 0 : c; }
    if (enc == 2) {                                          /* UTF-8 */
        int n = MIN((int)len, max - 1);
        rb->memcpy(out, raw, n); out[n] = 0;
    } else {                                                 /* UTF-16LE */
        int units = MIN((int)len / 2, (max - 1) / 3);
        *rb->utf16LEdecode(raw, (unsigned char *)out, units) = 0;
    }
}

/* The ArtworkDB: find the pictures of the songs in list (by the picture id
 * the song gave, or the song's own id). Returns how many it found. */
static int artdb_match(struct ipa *list, int n)
{
    int fd = rb->open(ARTDB_FILE, O_RDONLY), found = 0;
    if (fd >= 0) {
        rd_open(fd, 0, BIG);
        if (rd_tag("mhfd")) {
            uint32_t hl = rd_le(4); rd_skip(12); uint32_t nch = rd_le(4);
            long pos = hl;
            for (uint32_t c = 0; c < nch; c++) {
                rd_at(pos);
                if (!rd_tag("mhsd")) break;
                uint32_t shl = rd_le(4), stotal = rd_le(4), index = rd_le(2);
                if (index == 1) {
                    rd_at(pos + shl);
                    if (!rd_tag("mhli")) break;
                    uint32_t lhl = rd_le(4), nimg = rd_le(4);
                    long p = pos + shl + lhl;
                    for (uint32_t i = 0; i < nimg; i++) {
                        rd_at(p);
                        if (!rd_tag("mhii")) break;
                        uint32_t ihl = rd_le(4), itotal = rd_le(4), nkids = rd_le(4);
                        uint32_t id = rd_le(4), slo = rd_le(4), shi = rd_le(4);
                        bool any = false;
                        for (int al = 0; al < n && !any; al++)
                            any = list[al].linked && ((list[al].link && list[al].link == id) ||
                                  (!list[al].link && list[al].dbid_lo == slo && list[al].dbid_hi == shi));
                        long q = p + ihl;
                        for (uint32_t k = 0; any && k < nkids; k++) {
                            rd_at(q);
                            if (!rd_tag("mhod")) break;
                            uint32_t mhl = rd_le(4), mtotal = rd_le(4), mtype = rd_le(2);
                            if (mtype == 2) {                            /* a thumbnail */
                                long ni = q + mhl;
                                rd_at(ni);
                                if (!rd_tag("mhni")) break;
                                uint32_t nhl = rd_le(4); rd_skip(8);
                                uint32_t fmt = rd_le(4), off = rd_le(4), size = rd_le(4);
                                int16_t vpad = (int16_t)rd_le(2), hpad = (int16_t)rd_le(2);
                                uint16_t h = rd_le(2), w = rd_le(2);
                                /* its file's name, ":F1027_1.ithmb", from the string record */
                                rd_at(ni + nhl);
                                char name[40] = { 0 };
                                if (rd_tag("mhod")) {
                                    rd_at(ni + nhl + 24);
                                    uint32_t len = rd_le(4), enc = rd_byte();
                                    rd_at(ni + nhl + 36);
                                    for (uint32_t j = 0, o = 0; j < len && o < sizeof name - 1; j++) {
                                        int ch = rd_byte();
                                        if (enc == 2 && (j & 1)) continue;   /* UTF-16LE: ASCII here */
                                        name[o++] = ch < 0 ? 0 : ch;
                                    }
                                }
                                const char *f = rb->strrchr(name, 'F');
                                unsigned ffmt = 0, fno = 0;
                                if (f) { f++; while (*f >= '0' && *f <= '9') ffmt = ffmt * 10 + *f++ - '0';
                                         if (*f == '_') { f++; while (*f >= '0' && *f <= '9') fno = fno * 10 + *f++ - '0'; } }
                                unsigned side = 0;
                                while ((side + 1) * (side + 1) * 2 <= size) side++;
                                bool usable = ffmt == fmt && side >= 16 && side * side * 2 == size;
                                /* the smallest picture at least as big as ORBIT draws, else the biggest */
                                for (int al = 0; usable && al < n; al++) {
                                    struct ipa *a = &list[al];
                                    if (!a->linked || !((a->link && a->link == id) ||
                                        (!a->link && a->dbid_lo == slo && a->dbid_hi == shi))) continue;
                                    bool better = !a->found || (a->side < ART ? side > a->side
                                                                              : side >= ART && side < a->side);
                                    if (!better) continue;
                                    if (!a->found) found++;
                                    a->found = 1; a->fmt = fmt; a->fileno = fno; a->off = off;
                                    a->side = side; a->w = w; a->h = h; a->hpad = hpad; a->vpad = vpad;
                                }
                            }
                            if (mtotal < 12) break;
                            q += mtotal;
                        }
                        if (itotal < ihl || !itotal) break;
                        p += itotal;
                    }
                }
                if (!stotal) break;
                pos += stotal;
            }
        }
        rb->close(fd);
    }
    return found;
}

static void ipod_scan(void)
{
    ipa = NULL; ipa_pictures = 0; ipu = NULL; n_ipu = 0; n_it = 0;
    rb->memset(tid_of, 0, ntrk * sizeof *tid_of);
    if (!nalb) return;
    int fd = rb->open(ITDB_FILE, O_RDONLY);
    if (fd < 0) return;
    /* room for the table: what the library left of the string space */
    size_t used = (str_used + 3) & ~3u, need = nalb * sizeof *ipa;
    if (used + need <= str_max) {
        ipa = (struct ipa *)(str + used);
        str_used = used + need;
        rb->memset(ipa, 0, need);
        for (int al = 0; al < nalb; al++)
            ipa[al].key = fnv(str + alb[al].title, fnv(str + art_name[alb[al].artist], 2166136261u));
    } else TRACE("ipod art no room");

    /* 1. the songs: mhbd > mhsd (type 1) > mhlt > mhit > mhod */
    static char album[256], artist[256], aartist[256], fpath[256];
    int linked = 0;
    ipu = (struct ipu *)(str + str_used);
    rd_open(fd, 0, BIG);
    if (rd_tag("mhbd")) {
        uint32_t hl = rd_le(4); rd_skip(12); uint32_t nch = rd_le(4);
        long pos = hl;
        for (uint32_t c = 0; c < nch; c++) {
            rd_at(pos);
            if (!rd_tag("mhsd")) break;
            uint32_t shl = rd_le(4), stotal = rd_le(4), type = rd_le(4);
            if (type == 1) {
                rd_at(pos + shl);
                if (!rd_tag("mhlt")) break;
                uint32_t lhl = rd_le(4), ntr = rd_le(4);
                long p = pos + shl + lhl;
                for (uint32_t i = 0; i < ntr; i++) {
                    rd_at(p);
                    if (!rd_tag("mhit")) break;
                    uint32_t thl = rd_le(4), ttotal = rd_le(4), nmhod = rd_le(4), tid = rd_le(4);
                    rd_at(p + 112);
                    uint32_t lo = rd_le(4), hi = rd_le(4);
                    rd_at(p + 124); int count = rd_le(2);
                    rd_at(p + 164); int has = rd_byte();
                    uint32_t link = 0;
                    if (thl >= 0x184) { rd_at(p + 352); link = rd_le(4); }
                    bool art = ipa && (count > 0 || has == 1 || link);
                    album[0] = artist[0] = aartist[0] = fpath[0] = 0;
                    long q = p + thl;
                    for (uint32_t k = 0; k < nmhod && q < p + (long)ttotal; k++) {
                        rd_at(q);
                        if (!rd_tag("mhod")) break;
                        rd_le(4); uint32_t mtotal = rd_le(4), mtype = rd_le(4);
                        if (mtype == 2) itdb_string(q, fpath, sizeof fpath);
                        else if (!art) ;
                        else if (mtype == 3) itdb_string(q, album, sizeof album);
                        else if (mtype == 4) itdb_string(q, artist, sizeof artist);
                        else if (mtype == 22) itdb_string(q, aartist, sizeof aartist);
                        if (mtotal < 12) break;
                        q += mtotal;
                    }
                    int t = fpath[0] ? track_of_path(fpath) : -1;
                    if (t >= 0 && !tid_of[t]) { tid_of[t] = tid; n_it++; }
                    if (art) {
                        const char *ar = *aartist ? aartist : *artist ? artist : "Unknown Artist";
                        uint32_t key = fnv(*album ? album : "Unknown Album", fnv(ar, 2166136261u));
                        bool known = false;
                        for (int al = 0; al < nalb && !known; al++)
                            if (ipa[al].key == key) {
                                known = true;
                                if (ipa[al].linked) break;
                                ipa[al] = (struct ipa){ .key = key, .link = link, .dbid_lo = lo,
                                                        .dbid_hi = hi, .linked = 1 };
                                linked++;
                            }
                        if (!known && fpath[0] && str_used + sizeof *ipu <= str_max) {
                            ipu[n_ipu++] = (struct ipu){ path_hash(fpath), link, lo, hi };
                            str_used += sizeof *ipu;
                        }
                    }
                    if ((i & 63) == 63) rb->yield();
                    if (ttotal < thl || !ttotal) break;
                    p += ttotal;
                }
            }
            if (!stotal) break;
            pos += stotal;
        }
    }
    rb->close(fd);

    ipa_pictures = linked ? artdb_match(ipa, nalb) : 0;
    TRACE("ipod art albums=%d pictures=%d by_path=%d ids=%d", linked, ipa_pictures, n_ipu, n_it);
}

/* An album's picture from iPod_Control/Artwork, fitted into ART x ART */
static bool ipod_cover(int al, uint16_t *out, int *ow, int *oh)
{
    if (!ipa || al >= nalb || !ipa[al].found) return false;
    struct ipa *a = &ipa[al];
    size_t bytes = (size_t)a->side * a->side * 2;
    if (bytes > decode_size) return false;
    static char name[64];
    rb->snprintf(name, sizeof name, ITDB_DIR "/Artwork/F%u_%u.ithmb", a->fmt, a->fileno);
    int fd = rb->open(name, O_RDONLY);
    if (fd < 0) return false;
    bool ok = rb->lseek(fd, a->off, SEEK_SET) == (off_t)a->off &&
              rb->read(fd, decode_buf, bytes) == (ssize_t)bytes;
    rb->close(fd);
    if (!ok) return false;
    /* the picture inside the stored square, as libgpod reads it: positive
     * padding is a border, negative means the picture was cropped */
    int x0 = MAX(a->hpad, 0), y0 = MAX(a->vpad, 0);
    int cw = a->w - (a->hpad < 0 ? -a->hpad : a->hpad), ch = a->h - (a->vpad < 0 ? -a->vpad : a->vpad);
    if (cw <= 0 || ch <= 0 || cw > a->side || ch > a->side) { x0 = y0 = 0; cw = ch = a->side; }
    if (x0 + cw > a->side) cw = a->side - x0;
    if (y0 + ch > a->side) ch = a->side - y0;
    /* fit, keeping its shape, centred on black; each pixel the average of
     * the ones it covers (stored little-endian RGB565, as the LCD wants) */
    const unsigned char *px = decode_buf;
    int dw = cw >= ch ? ART : MAX(1, ART * cw / ch), dh = ch >= cw ? ART : MAX(1, ART * ch / cw);
    int ox = (ART - dw) / 2, oy = (ART - dh) / 2;
    for (int i = 0; i < ART * ART; i++) out[i] = 0;
    for (int y = 0; y < dh; y++) {
        int sy0 = y0 + y * ch / dh, sy1 = MAX(sy0 + 1, y0 + (y + 1) * ch / dh);
        for (int x = 0; x < dw; x++) {
            int sx0 = x0 + x * cw / dw, sx1 = MAX(sx0 + 1, x0 + (x + 1) * cw / dw);
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (int sy = sy0; sy < sy1; sy++)
                for (int sx = sx0; sx < sx1; sx++) {
                    const unsigned char *s = px + (sy * a->side + sx) * 2;
                    unsigned v = s[0] | s[1] << 8;
                    r += v >> 11; g += (v >> 5) & 63; b += v & 31; n++;
                }
            out[(y + oy) * ART + x + ox] = (uint16_t)((r / n) << 11 | (g / n) << 5 | (b / n));
        }
    }
    *ow = dw; *oh = dh;
    return true;
}

/* Decode a cover to ART x ART (centred if it isn't square). */
/* An album iTunes knows by other names than the file's tags give: one of
 * its songs' files finds its picture. Looked for once, when the cover is
 * first wanted (then it's cached like any other). */
static bool ipod_cover_by_path(int al, const char *path, uint16_t *out, int *ow, int *oh)
{
    if (!ipa || !n_ipu || al >= nalb || ipa[al].linked) return false;
    if (rb->strncasecmp(path, ITDB_DIR "/", sizeof ITDB_DIR)) return false;
    uint32_t h = path_hash(path);
    for (int i = 0; i < n_ipu; i++)
        if (ipu[i].path == h) {
            struct ipa t = { .key = ipa[al].key, .link = ipu[i].link, .dbid_lo = ipu[i].dbid_lo,
                             .dbid_hi = ipu[i].dbid_hi, .linked = 1 };
            if (!artdb_match(&t, 1)) return false;
            ipa[al] = t;
            return ipod_cover(al, out, ow, oh);
        }
    return false;
}

static bool decode_cover(int al, uint16_t *out)
{
    static char path[MAX_PATH], img[MAX_PATH + 16];
    int iw, ih;
    if (ipod_cover(al, out, &iw, &ih)) {           /* ready-made, and the quickest */
        TRACE("art album=%d src=ipod size=%dx%d", al, iw, ih);
        return true;
    }
    if (alb[al].first < 0 || !track_path(alb[al].first, path, sizeof path)) {
        path_done();
        TRACE("art album=%d src=nopath size=0x0", al);
        return false;
    }
    path_done();
    if (ipod_cover_by_path(al, path, out, &iw, &ih)) {
        TRACE("art album=%d src=ipod size=%dx%d", al, iw, ih);
        return true;
    }
    /* an open file: 3.15 can't open one by name here */
    int mfd = rb->open(path, O_RDONLY);
    bool meta = mfd >= 0 && rb->get_metadata(&tag_id3, mfd, path);
    if (mfd >= 0) rb->close(mfd);
    if (!meta) { TRACE("art album=%d src=nometadata size=0x0", al); return false; }
    struct bitmap bm = { .width = ART, .height = ART, .format = FORMAT_NATIVE, .data = decode_buf };
    int fmt = FORMAT_NATIVE | FORMAT_RESIZE | FORMAT_KEEP_ASPECT, r = -1;
    if (rb->search_albumart_files(&tag_id3, ":", img, sizeof img)) {
        const char *ext = rb->strrchr(img, '.');
        if (ext && !rb->strcasecmp(ext, ".bmp")) r = rb->read_bmp_file(img, &bm, decode_size, fmt, NULL);
        else r = rb->read_jpeg_file(img, &bm, decode_size, fmt, NULL);
    }
    const char *how = r > 0 ? "folder" : "none";
    /* A JPEG inside the file, where Rockbox says it is. Plain ones decode
     * straight from the file on any Rockbox; ones stored unsynchronised or in
     * base64 need clip_jpeg_fd, which plugins get from API 287 on. */
    int aa = tag_id3.albumart.type;
    bool plain = aa == AA_TYPE_JPG;
#if PLUGIN_API_VERSION >= 287
    bool wrapped = (aa & AA_CLEAR_FLAGS_MASK) == AA_TYPE_JPG;
#else
    bool wrapped = false;
#endif
    if (r <= 0 && tag_id3.has_embedded_albumart && (plain || wrapped)) {
        int fd = rb->open(path, O_RDONLY);
        if (fd >= 0) {
            unsigned char m[2] = { 0, 0 };
            rb->lseek(fd, tag_id3.albumart.pos, SEEK_SET);
            if (!plain || (rb->read(fd, m, 2) == 2 && m[0] == 0xff && m[1] == 0xd8)) {
                rb->lseek(fd, tag_id3.albumart.pos, SEEK_SET);
                bm = (struct bitmap){ .width = ART, .height = ART, .format = FORMAT_NATIVE, .data = decode_buf };
#if PLUGIN_API_VERSION >= 287
                if (!plain)
                    r = rb->clip_jpeg_fd(fd, aa, tag_id3.albumart.size, &bm, decode_size, fmt, NULL);
                else
#endif
                    r = rb->read_jpeg_fd(fd, &bm, decode_size, fmt, NULL);
                if (r > 0) how = "embedded";
            }
            rb->close(fd);
        }
    }
    /* otherwise dig it out of the tag ourselves */
    long at = 0;
    int ex = r <= 0 ? extract_cover(path, &at) : 0;
    if (ex) {
        bm = (struct bitmap){ .width = ART, .height = ART, .format = FORMAT_NATIVE, .data = decode_buf };
        if (ex == 1) {
            r = rb->read_jpeg_file(UNWRAP_FILE, &bm, decode_size, fmt, NULL);
            rb->remove(UNWRAP_FILE);
        } else {
            int fd = rb->open(path, O_RDONLY);
            if (fd >= 0) {
                rb->lseek(fd, at, SEEK_SET);
                r = rb->read_jpeg_fd(fd, &bm, decode_size, fmt, NULL);
                rb->close(fd);
            }
        }
        how = r > 0 ? "extracted" : "undecodable";
    }
    TRACE("art album=%d src=%s size=%dx%d", al, how, r > 0 ? bm.width : 0, r > 0 ? bm.height : 0);
    (void)how;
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
    if (!nwant || film_on) return;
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

/* ------------------------------------------------------------------ deleting
 * Delete Song, Delete Album and Remove Duplicates delete for good:
 *   - the files;
 *   - their places in iTunes' list of the iPod's songs (iTunesDB): the song
 *     records, their entries in every playlist, and the master list's sorted
 *     indexes and letter tables, along with the files Apple's firmware keeps
 *     per song for iTunes (Play Counts, On-The-Go playlists), so iTunes and
 *     Apple's firmware find a consistent iPod. The list as it was before the
 *     latest change is kept beside it, as iTunesDB.orbit-backup;
 *   - ORBIT's library, at once. Rockbox's database lists the files until it's
 *     next updated, so ORBIT remembers what it deleted (by path) and leaves
 *     those out meanwhile.
 * Each new file is written in full and checked before any is swapped in, and
 * the swap is noted first, so if the iPod goes off half-way it's finished at
 * the next start. ORBIT changes only what it understands: if iTunes' list
 * isn't laid out as expected, nothing is deleted. */

#define NEW_SUFFIX ".orbit-new"
#define BAK_SUFFIX ".orbit-backup"
#define COMMIT_FILE CACHE_DIR "/commit.dat"
#define COMMIT_MAGIC 0x3143424fUL                      /* "OBC1" */
#define DEAD_FILE CACHE_DIR "/deleted.dat"
#define DEAD_MAGIC 0x3144424fUL                        /* "OBD1" */
#define REQUEUE_FILE CACHE_DIR "/requeue.txt"
#define DEL_BATCH 512                                  /* songs per pass over iTunes' list */
#define MAX_SORTS 8                                    /* sorted indexes per playlist */

static void boost(bool on);

/* Cover decoding's buffers, one block of memory: free for this while no
 * cover is being decoded (at the start, and while deleting) */

static void scratch_claim(void)
{
    for (int i = 0; i < ART_SLOTS; i++) art_al[i] = -1;
    for (int i = 0; i < nwant; i++) if (art_state[want[i]] == 1) art_state[want[i]] = 0;
    nwant = 0;
}

static uint32_t path_hash2(const char *p)              /* a second, unrelated hash */
{
    uint32_t h = 5381;
    for (; *p; p++) {
        unsigned char c = *p == ':' ? '/' : (unsigned char)*p;
        if (c >= 'A' && c <= 'Z') c += 32;
        h = (h * 33) ^ c;
    }
    return h;
}

static bool in_itunes(const char *path) { return !rb->strncasecmp(path, ITDB_DIR "/", sizeof ITDB_DIR); }

/* (Rockbox renamed its filesize() for plugins in 2025) */
static long file_size(int fd) { long n = rb->lseek(fd, 0, SEEK_END); rb->lseek(fd, 0, SEEK_SET); return n; }

static uint32_t le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* sorted arrays of numbers: how many are below v, and is v there */
static int lower32(const uint32_t *a, int n, uint32_t v)
{
    int lo = 0, hi = n;
    while (lo < hi) { int m = (lo + hi) / 2; if (a[m] < v) lo = m + 1; else hi = m; }
    return lo;
}
static bool has32(const uint32_t *a, int n, uint32_t v) { int i = lower32(a, n, v); return i < n && a[i] == v; }
static void sort32(uint32_t *a, int n)
{
    for (int gap = n / 2; gap > 0; gap /= 2)
        for (int i = gap; i < n; i++)
            for (int j = i - gap; j >= 0 && a[j] > a[j + gap]; j -= gap) {
                uint32_t t = a[j]; a[j] = a[j + gap]; a[j + gap] = t;
            }
}

/* a path, as two hashes */
struct dead { uint32_t h1, h2; };
static int dead_cmp(const struct dead *a, const struct dead *b)
{
    return a->h1 != b->h1 ? (a->h1 < b->h1 ? -1 : 1) : a->h2 != b->h2 ? (a->h2 < b->h2 ? -1 : 1) : 0;
}
static void dead_sort(struct dead *a, int n)
{
    for (int gap = n / 2; gap > 0; gap /= 2)
        for (int i = gap; i < n; i++)
            for (int j = i - gap; j >= 0 && dead_cmp(&a[j], &a[j + gap]) > 0; j -= gap) {
                struct dead t = a[j]; a[j] = a[j + gap]; a[j + gap] = t;
            }
}
static int dead_find(const struct dead *a, int n, const char *path)
{
    struct dead k = { path_hash(path), path_hash2(path) };
    int lo = 0, hi = n;
    while (lo < hi) { int m = (lo + hi) / 2; if (dead_cmp(&a[m], &k) < 0) lo = m + 1; else hi = m; }
    return lo < n && !dead_cmp(&a[lo], &k) ? lo : -1;
}

/* a deleted file, and the copy of the song still here (or -1) */
struct redir { struct dead h; int32_t to; };
static void redir_sort(struct redir *a, int n)
{
    for (int gap = n / 2; gap > 0; gap /= 2)
        for (int i = gap; i < n; i++)
            for (int j = i - gap; j >= 0 && dead_cmp(&a[j].h, &a[j + gap].h) > 0; j -= gap) {
                struct redir t = a[j]; a[j] = a[j + gap]; a[j + gap] = t;
            }
}
static int redir_find(const struct redir *a, int n, const char *path)
{
    struct dead k = { path_hash(path), path_hash2(path) };
    int lo = 0, hi = n;
    while (lo < hi) { int m = (lo + hi) / 2; if (dead_cmp(&a[m].h, &k) < 0) lo = m + 1; else hi = m; }
    return lo < n && !dead_cmp(&a[lo].h, &k) ? lo : -1;
}

/* ---- what ORBIT deleted and Rockbox's database may still list */
static struct dead *dead; static uint8_t *dead_seen; static int ndead;

static int dead_read(struct dead *to, int max)
{
    int fd = rb->open(DEAD_FILE, O_RDONLY), n = 0;
    if (fd < 0) return 0;
    uint32_t h[2];
    if (rb->read(fd, h, sizeof h) == sizeof h && h[0] == DEAD_MAGIC) {
        n = MIN((int)h[1], max);
        if (n < 0 || rb->read(fd, to, n * sizeof *to) != (ssize_t)(n * sizeof *to)) n = 0;
    }
    rb->close(fd);
    return n;
}

static void dead_write(const struct dead *list, int n)
{
    if (!n) { rb->remove(DEAD_FILE); return; }
    rb->mkdir(CACHE_DIR);
    int fd = rb->open(DEAD_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    uint32_t h[2] = { DEAD_MAGIC, (uint32_t)n };
    rb->write(fd, h, sizeof h);
    rb->write(fd, list, n * sizeof *list);
    rb->close(fd);
}

static void dead_load(void)               /* while the library is read */
{
    int max = scratch_size / (sizeof *dead + 1);
    dead = (struct dead *)scratch;
    ndead = dead_read(dead, max);
    dead_sort(dead, ndead);
    dead_seen = (uint8_t *)(dead + ndead);
    rb->memset(dead_seen, 0, ndead);
}

/* ---- the library as it was read, kept: the next start reads it back at
 * once, until Rockbox's database changes (a sync, a new song: its first
 * bytes, a commit count among them, and its size), or ORBIT deletes a song */
#define LIBC_FILE CACHE_DIR "/library.dat"
#define LIBC_MAGIC 0x314c424fUL                     /* "OBL1" */
struct libc_head {
    uint32_t magic, ver;
    unsigned char db[32]; int32_t db_size, dead_size, maxtrk, maxalb, maxart;   /* the key */
    int32_t ntrk, nalb, nart, truncated; uint32_t str_used;
};
static void libc_key(const char *dbfile, struct libc_head *h)
{
    rb->memset(h, 0, sizeof *h);
    h->magic = LIBC_MAGIC;
    h->ver = (uint32_t)PLUGIN_API_VERSION << 16 | (uint32_t)sizeof(struct trk) << 8 | (uint32_t)sizeof(struct alb);
    int fd = rb->open(dbfile, O_RDONLY);
    h->db_size = -1;
    if (fd >= 0) { h->db_size = file_size(fd); rb->read(fd, h->db, sizeof h->db); rb->close(fd); }
    fd = rb->open(DEAD_FILE, O_RDONLY);
    h->dead_size = fd >= 0 ? file_size(fd) : -1;
    if (fd >= 0) rb->close(fd);
    h->maxtrk = maxtrk; h->maxalb = maxalb; h->maxart = maxart;
}
#define LIBC_KEY_LEN ((size_t)((char *)&((struct libc_head *)0)->ntrk - (char *)0))
static bool lib_cache_load(const char *dbfile)
{
    struct libc_head want, h;
    libc_key(dbfile, &want);
    int fd = rb->open(LIBC_FILE, O_RDONLY);
    if (fd < 0) return false;
    bool ok = rb->read(fd, &h, sizeof h) == sizeof h && want.db_size > 0 && !rb->memcmp(&h, &want, LIBC_KEY_LEN)
              && h.ntrk >= 0 && h.ntrk <= maxtrk && h.nalb >= 0 && h.nalb <= maxalb && h.nart >= 0 && h.nart <= maxart
              && h.str_used >= 1 && h.str_used <= str_max;
    ok = ok && rb->read(fd, trk, h.ntrk * sizeof *trk) == (ssize_t)(h.ntrk * sizeof *trk)
            && rb->read(fd, alb, h.nalb * sizeof *alb) == (ssize_t)(h.nalb * sizeof *alb)
            && rb->read(fd, art_name, h.nart * sizeof *art_name) == (ssize_t)(h.nart * sizeof *art_name)
            && rb->read(fd, str, h.str_used) == (ssize_t)h.str_used;
    rb->close(fd);
    if (!ok) { TRACE("library cache stale"); return false; }
    ntrk = h.ntrk; nalb = h.nalb; nart = h.nart; str_used = h.str_used; lib_truncated = h.truncated != 0;
    TRACE("library cached songs=%d albums=%d", ntrk, nalb);
    return true;
}
static void lib_cache_save(const char *dbfile)
{
    struct libc_head h;
    libc_key(dbfile, &h);
    h.ntrk = ntrk; h.nalb = nalb; h.nart = nart; h.truncated = lib_truncated; h.str_used = str_used;
    rb->mkdir(CACHE_DIR);
    int fd = rb->open(LIBC_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    bool ok = rb->write(fd, &h, sizeof h) == sizeof h
              && rb->write(fd, trk, ntrk * sizeof *trk) == (ssize_t)(ntrk * sizeof *trk)
              && rb->write(fd, alb, nalb * sizeof *alb) == (ssize_t)(nalb * sizeof *alb)
              && rb->write(fd, art_name, nart * sizeof *art_name) == (ssize_t)(nart * sizeof *art_name)
              && rb->write(fd, str, str_used) == (ssize_t)str_used;
    rb->close(fd);
    if (!ok) rb->remove(LIBC_FILE);
    TRACE("library saved songs=%d ok=%d", ntrk, ok);
}

/* Leave this file out? Only if it's really gone: a song copied back to the
 * same place is in the library again. */
static bool dead_skip(const char *path)
{
    if (!ndead) return false;
    int i = dead_find(dead, ndead, path);
    if (i < 0) return false;
    bool gone = !rb->file_exists(path);
    dead_seen[i] = gone ? 1 : 2;
    return gone;
}

/* forget what Rockbox's database no longer lists, or is back */
static void dead_prune(void)
{
    int k = 0;
    for (int i = 0; i < ndead; i++) if (dead_seen[i] == 1) dead[k++] = dead[i];
    if (k != ndead) dead_write(dead, k);
    TRACE("deleted known=%d still_listed=%d", ndead, k);
    ndead = 0;
}

static void dead_add(const struct dead *add, int n, struct dead *room, int max)
{
    int m = dead_read(room, max - n);
    rb->memcpy(room + m, add, n * sizeof *add);
    m += n;
    dead_sort(room, m);
    int k = 0;
    for (int i = 0; i < m; i++) if (!k || dead_cmp(&room[k - 1], &room[i])) room[k++] = room[i];
    dead_write(room, k);
}

/* ---- the files ORBIT may rewrite: 0 iTunesDB, 1 Play Counts, 2... the
 * On-The-Go playlists (OTGPlaylistInfo, then _1, _2...) */
static void itfile(int k, char *buf, int len, const char *suffix)
{
    if (k == 0) rb->snprintf(buf, len, ITDB_FILE "%s", suffix);
    else if (k == 1) rb->snprintf(buf, len, ITDB_DIR "/iTunes/Play Counts%s", suffix);
    else if (k == 2) rb->snprintf(buf, len, ITDB_DIR "/iTunes/OTGPlaylistInfo%s", suffix);
    else rb->snprintf(buf, len, ITDB_DIR "/iTunes/OTGPlaylistInfo_%d%s", k - 2, suffix);
}

/* ------------------------------------------------------------------ listening
 * Plays and ratings, for the smart playlists and for iTunes: iTunes' own
 * counts and stars (iTunesDB), plus what's happened on the iPod since the
 * last sync, kept where the iPod's own software keeps it: Play Counts, an
 * entry a song in iTunes' order. iTunes adds those to its library at the
 * next sync, then deletes the file; ORBIT makes a new one when it's gone. */
#define NO_IDX 0xffff
static uint16_t *it_idx, *it_pr;        /* per track: its place in iTunes' list; plays << 3 | stars */
/* per track: iTunes' Sound Check, as dB + 64 (bits 0-6), and whether the
 * iPod remembers where you were in it (audiobooks, podcasts, or as set in
 * iTunes), bit 7 */
static uint8_t *it_fx;
#define FX_REMEMBER 0x80
#define FX_DB(t) ((int)(it_fx[t] & 0x3f) - 32)
#define FX_BOOK 0x40
static bool pc_ok;                      /* Play Counts there, matching iTunes' list */
static uint32_t pc_hl, pc_el;           /* its header's and entries' lengths */
#define MAC_EPOCH 2082844800u           /* iTunes counts seconds (local time) from 1904 */
#define PC_TMP ".orbit-tmp"

static uint32_t mac_now(void) { return (uint32_t)rb->mktime(rb->get_time()) + MAC_EPOCH; }
static void put32(unsigned char *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }

static struct { int fd, len, pos; bool err; unsigned char b[1024]; } PB;
static bool pc_next(unsigned char *e)
{
    for (uint32_t j = 0; j < pc_el; j++) {
        if (PB.pos == PB.len) { PB.len = rb->read(PB.fd, PB.b, sizeof PB.b); PB.pos = 0; if (PB.len <= 0) { PB.len = 0; return false; } }
        e[j] = PB.b[PB.pos++];
    }
    return true;
}
static void pc_put(const unsigned char *e, int n)
{
    for (int j = 0; j < n; j++) {
        if (PB.len == (int)sizeof PB.b) { PB.err |= rb->write(PB.fd, PB.b, PB.len) != PB.len; PB.len = 0; }
        PB.b[PB.len++] = e[j];
    }
}

/* Sound Check's value, 1000 * 10^(-dB/10), to whole dB: the points halfway
 * between -15 and -14 dB, ..., 14 and 15 dB */
static const uint16_t sc_edge[] = { 28184, 22387, 17783, 14125, 11220, 8913, 7079, 5623, 4467, 3548, 2818, 2239,
    1778, 1413, 1122, 891, 708, 562, 447, 355, 282, 224, 178, 141, 112, 89, 71, 56, 45, 35 };
static int sc_db(uint32_t sc)
{
    if (!sc) return 0;
    int d = -15;
    for (unsigned k = 0; k < sizeof sc_edge / sizeof *sc_edge; k++) d += sc < sc_edge[k];
    return d;
}

/* one number in a song's Play Counts entry: read, or written */
static bool pc_rw(uint32_t i, int off, uint32_t *v, bool write)
{
    if (!pc_ok || off + 4 > (int)pc_el) return false;
    static char name[MAX_PATH];
    itfile(1, name, sizeof name, "");
    int fd = rb->open(name, write ? O_RDWR : O_RDONLY);
    if (fd < 0) return false;
    unsigned char b[4];
    off_t at = (off_t)(pc_hl + i * pc_el + (uint32_t)off);
    bool ok = rb->lseek(fd, at, SEEK_SET) == at;
    if (write) { put32(b, *v); ok = ok && rb->write(fd, b, 4) == 4; }
    else { ok = ok && rb->read(fd, b, 4) == 4; if (ok) *v = le32(b); }
    rb->close(fd);
    return ok;
}

/* every song's plays and stars, afresh: at the start, and after a delete */
static void stats_scan(void)
{
    smart_reset();
    pc_ok = false;
    for (int t = 0; t < ntrk; t++) { it_idx[t] = NO_IDX; it_pr[t] = 0; it_fx[t] = 32; }
    static struct { uint32_t i, ms; } seed[32];             /* places iTunes knows, for Play Counts */
    int nseed = 0, remembered = 0, books = 0;
    int fd = rb->open(ITDB_FILE, O_RDONLY);
    if (fd < 0) return;
    static char name[MAX_PATH], tmp[MAX_PATH], fpath[256];
    itfile(1, name, sizeof name, "");
    itfile(1, tmp, sizeof tmp, PC_TMP);
    /* Play Counts read alongside the list; or, if there's none, a new one
     * written alongside, with iTunes' stars (an entry holds a song's stars) */
    int pc = rb->open(name, O_RDONLY), out = -1;
    uint32_t pc_n = 0;
    bool had = pc >= 0;
    PB.len = PB.pos = 0; PB.err = false;
    if (had) {
        unsigned char h[16];
        long size = file_size(pc);
        bool ok = rb->read(pc, h, 16) == 16 && !rb->memcmp(h, "mhdp", 4);
        pc_hl = le32(h + 4); pc_el = le32(h + 8); pc_n = le32(h + 12);
        ok = ok && pc_hl >= 16 && pc_el >= 8 && pc_el <= 256 && pc_n <= 100000 &&
             size >= (long)(pc_hl + pc_el * pc_n) && rb->lseek(pc, pc_hl, SEEK_SET) == (off_t)pc_hl;
        if (!ok) { rb->close(pc); pc = -1; TRACE("stats play counts unexpected"); }
        PB.fd = pc;
    } else {
        pc_hl = 0x60; pc_el = 0x1c;
        out = rb->open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        unsigned char hd[0x60];
        rb->memset(hd, 0, sizeof hd);
        rb->memcpy(hd, "mhdp", 4); put32(hd + 4, 0x60); put32(hd + 8, 0x1c);
        PB.fd = out;
        if (out >= 0) pc_put(hd, sizeof hd);
    }
    uint32_t ntr = 0, i = 0;
    int matched = 0;
    rd_open(fd, 0, BIG);
    if (rd_tag("mhbd")) {
        uint32_t hl = rd_le(4); rd_skip(12); uint32_t nch = rd_le(4);
        long pos = hl;
        for (uint32_t c = 0; c < nch; c++) {
            rd_at(pos);
            if (!rd_tag("mhsd")) break;
            uint32_t shl = rd_le(4), stotal = rd_le(4), type = rd_le(4);
            if (type == 1) {
                rd_at(pos + shl);
                if (!rd_tag("mhlt")) break;
                uint32_t lhl = rd_le(4);
                ntr = rd_le(4);
                long p = pos + shl + lhl;
                for (i = 0; i < ntr; i++) {
                    rd_at(p);
                    if (!rd_tag("mhit")) break;
                    uint32_t thl = rd_le(4), ttotal = rd_le(4), nmhod = rd_le(4);
                    rd_at(p + 31); int rating = rd_byte();
                    rd_at(p + 80); uint32_t plays = rd_le(4);
                    rd_at(p + 88); uint32_t played = rd_le(4);
                    rd_at(p + 104); uint32_t added = rd_le(4);
                    rd_at(p + 76); uint32_t sc = rd_le(4);
                    rd_at(p + 108); uint32_t bm = rd_le(4), pcbm = 0;
                    bool remember = false, book = false;
                    if (thl >= 0xD4) {
                        rd_at(p + 0xA6); remember = rd_byte() == 1;
                        rd_at(p + 0xD0); uint32_t mt = rd_le(4);
                        remember |= (mt & 0x0c) != 0;                         /* podcast, audiobook */
                        book = (mt & 0x08) != 0;
                    }
                    fpath[0] = 0;
                    long q = p + thl;
                    for (uint32_t k = 0; k < nmhod && q < p + (long)ttotal; k++) {
                        rd_at(q);
                        if (!rd_tag("mhod")) break;
                        rd_le(4); uint32_t mtotal = rd_le(4), mtype = rd_le(4);
                        if (mtype == 2) { itdb_string(q, fpath, sizeof fpath); break; }
                        if (mtotal < 12) break;
                        q += mtotal;
                    }
                    unsigned char e[256];
                    if (pc >= 0) {
                        if (!pc_next(e)) { rb->close(pc); pc = -1; }
                        else {
                            plays += le32(e);
                            if (le32(e + 4) > played) played = le32(e + 4);
                            if (pc_el >= 16) rating = (int)MIN(le32(e + 12), 100u);
                            if (pc_el >= 12) pcbm = le32(e + 8);
                        }
                    } else if (out >= 0) {
                        rb->memset(e, 0, 0x1c);
                        put32(e + 12, (uint32_t)rating);
                        if (remember) put32(e + 8, bm);
                        pc_put(e, 0x1c);
                    }
                    int t = fpath[0] ? track_of_path(fpath) : -1;
                    if (t >= 0 && it_idx[t] == NO_IDX && i < NO_IDX) {
                        int stars = MIN(rating / 20, 5);
                        it_idx[t] = (uint16_t)i;
                        it_pr[t] = (uint16_t)(MIN(plays, 8191u) << 3 | (unsigned)stars);
                        it_fx[t] = (uint8_t)((sc_db(sc) + 32) | (remember ? FX_REMEMBER : 0) | (book ? FX_BOOK : 0));
                        remembered += remember; books += book;
                        if (remember && pc >= 0 && !pcbm && bm && nseed < 32) { seed[nseed].i = i; seed[nseed++].ms = bm; }
                        smart_offer(t, added, played, (int)plays, stars);
                        matched++;
                    }
                    if ((i & 63) == 63) rb->yield();
                    if (ttotal < thl || !ttotal) break;
                    p += ttotal;
                }
                break;
            }
            if (!stotal) break;
            pos += stotal;
        }
    }
    rb->close(fd);
    bool whole = ntr && i == ntr;
    if (pc >= 0) { rb->close(pc); pc_ok = whole && pc_n == ntr; }
    else if (out >= 0) {
        if (PB.len) PB.err |= rb->write(out, PB.b, PB.len) != PB.len;
        unsigned char nb[4]; put32(nb, ntr);
        bool ok = whole && !PB.err && rb->lseek(out, 12, SEEK_SET) == 12 && rb->write(out, nb, 4) == 4;
        rb->close(out);
        if (ok && rb->rename(tmp, name) >= 0) pc_ok = true; else rb->remove(tmp);
    }
    for (int k = 0; k < nseed; k++) pc_rw(seed[k].i, 8, &seed[k].ms, true);
    TRACE("stats songs=%lu matched=%d play_counts=%d entry=%lu made=%d remembered=%d books=%d", (unsigned long)ntr,
          matched, pc_ok, (unsigned long)pc_el, !had && pc_ok, remembered, books);
    (void)books;
}

/* a song's entry in Play Counts: a play now, and/or its stars (-1 keep) */
static bool pc_update(int t, bool play, int stars, uint32_t now)
{
    if (!pc_ok || t < 0 || t >= ntrk || it_idx[t] == NO_IDX || (stars >= 0 && pc_el < 16)) return false;
    static char name[MAX_PATH];
    itfile(1, name, sizeof name, "");
    int fd = rb->open(name, O_RDWR);
    if (fd < 0) { pc_ok = false; return false; }
    unsigned char e[16];
    int len = pc_el < 16 ? 8 : 16;
    off_t at = (off_t)(pc_hl + (uint32_t)it_idx[t] * pc_el);
    bool ok = rb->lseek(fd, at, SEEK_SET) == at && rb->read(fd, e, len) == len;
    if (ok) {
        if (play) { put32(e, le32(e) + 1); put32(e + 4, now); }
        if (stars >= 0) put32(e + 12, (uint32_t)stars * 20);
        ok = rb->lseek(fd, at, SEEK_SET) == at && rb->write(fd, e, len) == len;
    }
    rb->close(fd);
    return ok;
}

int lib_track_stars(int t)
{
    return pc_ok && pc_el >= 16 && t >= 0 && t < ntrk && it_idx[t] != NO_IDX ? it_pr[t] & 7 : -1;
}

int lib_rate(int t, int stars)
{
    if (lib_track_stars(t) < 0 || stars < 0 || stars > 5) return -1;
    if (!pc_update(t, false, stars, 0)) { orbit_hint("Couldn't save the rating"); return -1; }
    it_pr[t] = (uint16_t)((it_pr[t] & ~7u) | (unsigned)stars);
    smart_rated(t, stars, it_pr[t] >> 3);
    TRACE("stats rated track=%d stars=%d", t, stars);
    return stars;
}

void lib_played(int t) { (void)t; }      /* counted as it plays: stats_tick() */

/* A play counts once the song's 90% heard, or it ends (once more if it
 * starts over). Only while ORBIT's open. */
static int st_track = -1;                 /* (renumbered with the library) */
static bool st_counted;
static unsigned long st_elapsed, st_len;
static void stats_count(int t);

/* Sound Check: each song turned up or down by what iTunes measured, by
 * setting the player's volume that much off yours (which stays as it is) */
static bool sc_on;
static int sc_off;                       /* dB in effect */
static void vol_range(int *lo, int *hi);
static void sc_apply(int t, bool force)
{
    int want = sc_on && t >= 0 && t < ntrk ? FX_DB(t) : 0;
    if (want == sc_off && !force) return;
    sc_off = want;
    int lo, hi;
    vol_range(&lo, &hi);
    rb->sound_set(SOUND_VOLUME, CLAMP(VOLUME + want, rb->sound_min(SOUND_VOLUME), MAX(hi, VOLUME)));
    TRACE("soundcheck track=%d db=%d", t, want);
}

/* Remembered places: where you left a song the iPod remembers, kept in
 * Play Counts (iTunes takes it from there at the next sync), and gone back
 * to when it plays again */
static bool bm_pending, bm_paused;
static long bm_saved_at, bm_try_at, bm_there_at;
static uint32_t bm_want;                /* the place to go back to, once it's started */
static int bm_tries;
static bool bm_remembers(int t) { return t >= 0 && t < ntrk && (it_fx[t] & FX_REMEMBER) && it_idx[t] != NO_IDX; }
static void bm_save(int t, unsigned long ms)
{
    uint32_t v = (uint32_t)ms;
    bool ok = pc_rw(it_idx[t], 8, &v, true);
    bm_saved_at = *rb->current_tick;
    (void)ok;
    TRACE("bookmark save track=%d at=%lu saved=%d", t, ms, ok);
}

static void stats_tick(void)
{
    struct mp3entry *id3 = (rb->audio_status() & AUDIO_STATUS_PLAY) ? rb->audio_current_track() : NULL;
    int t = id3 ? player_track() : -1;
    if (t != st_track) {
        if (bm_remembers(st_track) && st_len && !bm_pending)   /* left: where, or from the top if it ended */
            bm_save(st_track, st_elapsed + 10000 >= st_len ? 0 : st_elapsed);
        sc_apply(t, false);
        bm_pending = bm_remembers(t); bm_paused = false;
        bm_want = 0; bm_tries = 0; bm_there_at = 0; bm_saved_at = *rb->current_tick;
        /* the one before went on to the next, or stopped, at its very end */
        if (st_track >= 0 && st_track < ntrk && !st_counted && st_len && st_elapsed + 2000 >= st_len)
            stats_count(st_track);
        else if (st_track >= 0 && !st_counted)
            TRACE("stats left track=%d at=%lu of=%lu", st_track, st_elapsed, st_len);
        st_track = t; st_counted = false; st_elapsed = st_len = 0;
    }
    if (t < 0 || t >= ntrk || !id3->length) return;
    unsigned long e = id3->elapsed;
    if (bm_pending && !bm_want) {                           /* starting: back to where you were */
        uint32_t ms = 0;
        if (e < 3000 && pc_rw(it_idx[t], 8, &ms, false)) {
            TRACE("bookmark track=%d saved=%lu", t, (unsigned long)ms);
            if (ms > 3000 && ms + 5000 < id3->length) bm_want = ms;
#if OLD_API     /* 3.15 can't seek in an .m4a (it stops it): from the top, and iTunes' place left be */
            if (bm_want && (id3->codectype == AFMT_MP4_AAC || id3->codectype == AFMT_MP4_AAC_HE
                            || id3->codectype == AFMT_MP4_ALAC)) {
                bm_want = 0; it_fx[t] &= ~FX_REMEMBER;
                TRACE("bookmark kept track=%d", t);
            }
#endif
        }
        if (!bm_want) bm_pending = false;
    }
    if (bm_pending) {           /* until the seek has taken, and stayed (not undone as the song loads) */
        long now = *rb->current_tick;
        bool there = e + 500 >= bm_want;
        if (there && e >= bm_want + 10000) bm_pending = false;              /* moved on by hand */
        else if (there && bm_there_at && now - bm_there_at >= HZ) {
            bm_pending = false; TRACE("bookmark resume track=%d at=%lu", t, (unsigned long)bm_want);
        } else if (there) { if (!bm_there_at) bm_there_at = now; }
        else if (bm_tries >= 10 || now - bm_saved_at > 20 * HZ) { bm_pending = false; TRACE("bookmark resume failed track=%d", t); }
        else { bm_there_at = 0; if (e > 0 && now - bm_try_at > HZ / 2) { rb->audio_ff_rewind((long)bm_want); bm_tries++; bm_try_at = now; } }
        if (bm_pending) return;
    }
    if (bm_remembers(t)) {                                  /* paused, or every half minute */
        bool paused = (rb->audio_status() & AUDIO_STATUS_PAUSE) != 0;
        if ((paused && !bm_paused) || (!paused && *rb->current_tick - bm_saved_at > 30 * HZ)) bm_save(t, e);
        bm_paused = paused;
    }
    if (st_counted && e + 5000 < st_elapsed) st_counted = false;
    st_elapsed = e; st_len = id3->length;
    if (st_counted || e < id3->length / 10 * 9) return;
    st_counted = true;
    stats_count(t);
}

static void stats_count(int t)
{
    int plays = MIN((it_pr[t] >> 3) + 1, 8191);
    it_pr[t] = (uint16_t)(plays << 3 | (it_pr[t] & 7));
    uint32_t now = mac_now();
    bool saved = pc_update(t, true, -1, now);
    smart_played(t, now, plays);
    (void)saved;
    TRACE("stats played track=%d plays=%d saved=%d title=%s", t, plays, saved, lib_track(t));
}

/* swap the new files in, keeping the old ones as backups; safe to repeat */
static void commit_finish(uint32_t mask)
{
    static char name[MAX_PATH], nw[MAX_PATH], bak[MAX_PATH];
    for (int k = 0; k < 32; k++) {
        if (!(mask & (1u << k))) continue;
        itfile(k, nw, sizeof nw, NEW_SUFFIX);
        if (!rb->file_exists(nw)) continue;            /* swapped already */
        itfile(k, name, sizeof name, "");
        itfile(k, bak, sizeof bak, BAK_SUFFIX);
        if (rb->file_exists(name)) { rb->remove(bak); rb->rename(name, bak); }
        rb->rename(nw, name);
    }
}

static bool commit(uint32_t mask)
{
    rb->mkdir(CACHE_DIR);
    int fd = rb->open(COMMIT_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    uint32_t h[2] = { COMMIT_MAGIC, mask };
    bool ok = fd >= 0 && rb->write(fd, h, sizeof h) == sizeof h;
    if (fd >= 0) rb->close(fd);
    if (!ok) { rb->remove(COMMIT_FILE); return false; }
    commit_finish(mask);
    rb->remove(COMMIT_FILE);
    return true;
}

/* At the start: finish a swap the iPod went off in the middle of, and clear
 * away new files that never got that far. */
static void itdb_recover(void)
{
    static char nw[MAX_PATH];
    int fd = rb->open(COMMIT_FILE, O_RDONLY);
    if (fd >= 0) {
        uint32_t h[2];
        bool ok = rb->read(fd, h, sizeof h) == sizeof h && h[0] == COMMIT_MAGIC;
        rb->close(fd);
        if (ok) commit_finish(h[1]);
        rb->remove(COMMIT_FILE);
        TRACE("itdb recovered=%d", ok);
    }
    for (int k = 0; k < 32; k++) {
        itfile(k, nw, sizeof nw, NEW_SUFFIX);
        if (rb->file_exists(nw)) rb->remove(nw);
        else if (k >= 3) break;
    }
}

/* ---- writing: a buffer, and fields patched once a record's size is known.
 * With no file it only counts, to check a file without writing one. */
static struct { int fd; unsigned char *buf; int cap, n; long base; bool err; } W;

static void w_begin(int fd, unsigned char *buf, int cap) { W.fd = fd; W.buf = buf; W.cap = cap; W.n = 0; W.base = 0; W.err = false; }
static void w_flush(void)
{
    if (W.fd >= 0 && W.n) { if (rb->write(W.fd, W.buf, W.n) != W.n) W.err = true; rb->yield(); }
    W.base += W.n; W.n = 0;
}
static void w_put(const void *p, long n)
{
    if (W.fd < 0) { W.base += n; return; }
    const unsigned char *c = p;
    while (n > 0) {
        int k = MIN(n, (long)(W.cap - W.n));
        rb->memcpy(W.buf + W.n, c, k);
        W.n += k; c += k; n -= k;
        if (W.n == W.cap) w_flush();
    }
}
static void w_u32(uint32_t v) { unsigned char b[4] = { v, v >> 8, v >> 16, v >> 24 }; w_put(b, 4); }
static long w_tell(void) { return W.base + W.n; }
static void w_patch(long at, uint32_t v)
{
    if (W.fd < 0) return;
    unsigned char b[4] = { v, v >> 8, v >> 16, v >> 24 };
    if (at >= W.base) { rb->memcpy(W.buf + (at - W.base), b, 4); return; }
    w_flush();
    if (rb->lseek(W.fd, at, SEEK_SET) != at || rb->write(W.fd, b, 4) != 4) W.err = true;
    rb->lseek(W.fd, 0, SEEK_END);
}

/* copy n bytes from the reader (R) to the writer */
static bool rd_copy(long n)
{
    if (W.fd < 0) { R.left = BIG; rd_skip_raw(n); return true; }
    while (n > 0) {
        if (R.pos == R.len) {
            int c = rd_raw();
            if (c < 0) return false;
            unsigned char b = c;
            w_put(&b, 1); n--;
            continue;
        }
        long k = MIN(n, (long)(R.len - R.pos));
        w_put(R.buf + R.pos, k);
        R.pos += k; R.left -= k; n -= k;
    }
    return true;
}

/* ---- the batch being deleted */
struct dent { uint32_t h1, h2; int32_t t; uint32_t ipod; };
static struct dent *dl; static int ndl;
static uint32_t *dl_lt, *dl_tid; static int n_del, del_cap;   /* their records: place in the list, id */
static uint32_t *mpl_del; static int n_mpl_del;               /* their places in the master playlist */
static uint32_t *rm_pool;
static struct { uint32_t sort, n; uint32_t *pos; } rm52[MAX_SORTS];
static int n_rm52;
static long db_size;
static uint32_t db_ntr, db_tracks, db_kept;
static bool db_write;

static bool bad(const char *why, long at)
{
    TRACE("itdb unexpected %s at %ld", why, at);
    (void)why; (void)at;
    return false;
}

static int dent_find(const char *path)
{
    uint32_t h1 = path_hash(path), h2 = path_hash2(path);
    int lo = 0, hi = ndl;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (dl[m].h1 < h1 || (dl[m].h1 == h1 && dl[m].h2 < h2)) lo = m + 1; else hi = m;
    }
    return lo < ndl && dl[lo].h1 == h1 && dl[lo].h2 == h2 ? lo : -1;
}

/* Pass 1: which song records are the batch's, by their files' paths.
 * 1 some are, 0 none, -1 the list isn't as expected. */
static int itdb_match(int fd)
{
    static char fpath[256];
    rd_open(fd, 0, BIG);
    if (!rd_tag("mhbd")) return -1;
    uint32_t hl = rd_le(4), total = rd_le(4);
    rd_at(20);
    uint32_t nch = rd_le(4);
    if (hl < 24 || (long)total != db_size) return -1;
    long pos = hl;
    bool tracks = false;
    n_del = 0;
    for (uint32_t c = 0; c < nch; c++) {
        if (pos + 16 > db_size) return -1;
        rd_at(pos);
        if (!rd_tag("mhsd")) return -1;
        uint32_t shl = rd_le(4), stot = rd_le(4), type = rd_le(4);
        if (shl < 16 || stot < shl || pos + (long)stot > db_size) return -1;
        if (type == 1) {
            if (tracks) return -1;
            tracks = true;
            long p = pos + shl, end = pos + stot;
            rd_at(p);
            if (!rd_tag("mhlt")) return -1;
            uint32_t lhl = rd_le(4);
            db_ntr = rd_le(4);
            p += lhl;
            for (uint32_t i = 0; i < db_ntr; i++) {
                if (p + 20 > end) return -1;
                rd_at(p);
                if (!rd_tag("mhit")) return -1;
                uint32_t thl = rd_le(4), ttot = rd_le(4), nmhod = rd_le(4), id = rd_le(4);
                if (thl < 20 || ttot < thl || p + (long)ttot > end) return -1;
                long q = p + thl;
                for (uint32_t k = 0; k < nmhod; k++) {
                    if (q + 24 > p + (long)ttot) return -1;
                    rd_at(q);
                    if (!rd_tag("mhod")) return -1;
                    rd_le(4);
                    uint32_t mtot = rd_le(4), mtype = rd_le(4);
                    if (mtot < 24 || q + (long)mtot > p + (long)ttot) return -1;
                    if (mtype == 2) {
                        itdb_string(q, fpath, sizeof fpath);
                        int j = dent_find(fpath);
                        if (j >= 0) {
                            if (n_del == del_cap) return -1;
                            dl_lt[n_del] = i; dl_tid[n_del] = id; n_del++;
                        }
                    }
                    q += mtot;
                }
                p += ttot;
                if ((i & 63) == 63) rb->yield();
            }
            if (p != end) return -1;
        }
        pos += stot;
    }
    if (pos != db_size || !tracks) return -1;
    return n_del > 0;
}

/* how much room an entry of a playlist takes; older iTunes left its own
 * records out of its size */
static long mhip_span(long r, long limit, uint32_t *tid)
{
    if (r + 28 > limit) return -1;
    rd_at(r);
    if (!rd_tag("mhip")) return -1;
    uint32_t hl = rd_le(4), tot = rd_le(4), nm = rd_le(4);
    rd_at(r + 24);
    *tid = rd_le(4);
    if (hl < 36 || tot < hl) return -1;
    long span = tot;
    if (tot == hl && nm > 0) {
        long q = r + hl;
        for (uint32_t k = 0; k < nm; k++) {
            if (q + 12 > limit) return -1;
            rd_at(q);
            if (!rd_tag("mhod")) return -1;
            rd_le(4);
            uint32_t mt = rd_le(4);
            if (mt < 24) return -1;
            q += mt;
        }
        span = q - r;
    }
    return r + span <= limit ? span : -1;
}

/* the songs, less the deleted ones */
static bool walk_tracks(long p, long end)
{
    rd_at(p);
    if (!rd_tag("mhlt")) return bad("mhlt", p);
    uint32_t lhl = rd_le(4), ntr = rd_le(4);
    if (lhl < 12 || p + (long)lhl > end) return bad("mhlt size", p);
    long out = w_tell();
    rd_at(p); rd_copy(lhl);
    db_tracks = ntr; db_kept = 0;
    p += lhl;
    for (uint32_t i = 0; i < ntr; i++) {
        if (p + 20 > end) return bad("mhit", p);
        rd_at(p);
        if (!rd_tag("mhit")) return bad("mhit", p);
        uint32_t thl = rd_le(4), ttot = rd_le(4);
        rd_le(4);
        uint32_t id = rd_le(4);
        if (thl < 20 || ttot < thl || p + (long)ttot > end) return bad("mhit size", p);
        if (!db_write && has32(dl_tid, n_del, id)) return bad("deleted song", p);
        if (!db_write || !has32(dl_lt, n_del, i)) {
            rd_at(p);
            if (!rd_copy(ttot)) return bad("read", p);
            db_kept++;
        }
        p += ttot;
        if ((i & 63) == 63) rb->yield();
    }
    if (p != end) return bad("mhlt end", p);
    w_patch(out + 8, db_kept);
    return true;
}

/* A sorted index of the master playlist: places in it, in title (artist,
 * album...) order. The deleted songs' places go; later places close up. */
static bool walk_52(long q, uint32_t mtot, uint32_t nmhip)
{
    rd_at(q + 4);
    uint32_t mhl = rd_le(4);
    rd_at(q + 24);
    uint32_t sort = rd_le(4), cnt = rd_le(4);
    if (mhl != 24 || cnt != nmhip || mtot != 72 + 4 * cnt) return bad("index", q);
    if (n_rm52 == MAX_SORTS) return bad("indexes", q);
    uint32_t *rm = rm_pool + n_rm52 * (del_cap + 1), nrm = 0, kept = 0;
    long out = w_tell();
    rd_at(q); rd_copy(72);
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t v = rd_le(4);
        if (v >= nmhip) return bad("index entry", q);
        if (has32(mpl_del, n_mpl_del, v)) {
            if (nrm == (uint32_t)n_mpl_del) return bad("index twice", q);
            rm[nrm++] = i;
        } else {
            w_u32(v - lower32(mpl_del, n_mpl_del, v));
            kept++;
        }
        if ((i & 255) == 255) rb->yield();
    }
    if (nrm != (uint32_t)n_mpl_del) return bad("index missing", q);
    rm52[n_rm52].sort = sort; rm52[n_rm52].n = nrm; rm52[n_rm52].pos = rm; n_rm52++;
    w_patch(out + 8, 72 + 4 * kept);
    w_patch(out + 28, kept);
    return true;
}

/* An index's letter table (where each initial starts in it, and how many):
 * recounted, and letters with nothing left dropped. */
static bool walk_53(long q, uint32_t mtot, uint32_t nmhip)
{
    rd_at(q + 4);
    uint32_t mhl = rd_le(4);
    rd_at(q + 24);
    uint32_t sort = rd_le(4), n = rd_le(4);
    if (mhl != 24 || mtot != 40 + 12 * n) return bad("letters", q);
    int s = -1;
    for (int i = n_rm52 - 1; i >= 0 && s < 0; i--) if (rm52[i].sort == sort) s = i;
    if (s < 0) return bad("letters order", q);
    const uint32_t *rm = rm52[s].pos;
    int nrm = rm52[s].n;
    long out = w_tell();
    rd_at(q); rd_copy(40);
    uint32_t kept = 0, letter = 0, start = 0, count = 0;
    bool have = false;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t l = rd_le(4), st = rd_le(4), c = rd_le(4);    /* letter (16 bits, then 16 unused) */
        if (st > nmhip || c > nmhip - st) return bad("letter range", q);
        uint32_t before = lower32(rm, nrm, st), inside = lower32(rm, nrm, st + c) - before;
        if (c == inside) continue;
        if (have && (l & 0xffff) == (letter & 0xffff)) { count += c - inside; continue; }
        if (have) { w_u32(letter); w_u32(start); w_u32(count); kept++; }
        have = true; letter = l; start = st - before; count = c - inside;
    }
    if (have) { w_u32(letter); w_u32(start); w_u32(count); kept++; }
    w_patch(out + 8, 40 + 12 * kept);
    w_patch(out + 28, kept);
    return true;
}

/* a playlist, less the deleted songs (and, for the master playlist, its
 * indexes put right) */
static bool walk_playlist(long *at, long end)
{
    long p = *at;
    if (p + 24 > end) return bad("mhyp", p);
    rd_at(p);
    if (!rd_tag("mhyp")) return bad("mhyp", p);
    uint32_t yhl = rd_le(4), ytot = rd_le(4), nmhod = rd_le(4), nmhip = rd_le(4);
    int master = rd_byte();
    if (yhl < 24 || ytot < yhl || p + (long)ytot > end) return bad("mhyp size", p);
    long yend = p + ytot, q = p + yhl;
    bool lists = false;
    for (uint32_t k = 0; k < nmhod; k++) {
        if (q + 24 > yend) return bad("mhod", q);
        rd_at(q);
        if (!rd_tag("mhod")) return bad("mhod", q);
        rd_le(4);
        uint32_t mtot = rd_le(4), mtype = rd_le(4);
        if (mtot < 24 || q + (long)mtot > yend) return bad("mhod size", q);
        if (mtype == 52 || mtype == 53) lists = true;
        q += mtot;
    }
    long mhips = q;
    /* where the deleted songs are in it, for its indexes (which come first) */
    n_mpl_del = 0;
    if (lists) {
        if (master != 1) return bad("indexes outside the master playlist", p);
        long r = mhips;
        for (uint32_t i = 0; i < nmhip; i++) {
            uint32_t tid;
            long span = mhip_span(r, yend, &tid);
            if (span < 0) return bad("mhip", r);
            if (has32(dl_tid, n_del, tid)) {
                if (!db_write) return bad("deleted entry", r);
                if (n_mpl_del == del_cap + 1) return bad("entries", r);
                mpl_del[n_mpl_del++] = i;
            }
            r += span;
        }
    }
    long out = w_tell();
    rd_at(p); rd_copy(yhl);
    n_rm52 = 0;
    q = p + yhl;
    for (uint32_t k = 0; k < nmhod; k++) {
        rd_at(q + 8);
        uint32_t mtot = rd_le(4), mtype = rd_le(4);
        if (mtype == 52) { if (!walk_52(q, mtot, nmhip)) return false; }
        else if (mtype == 53) { if (!walk_53(q, mtot, nmhip)) return false; }
        else { rd_at(q); rd_copy(mtot); }
        q += mtot;
    }
    uint32_t kept = 0;
    long r = mhips;
    for (uint32_t i = 0; i < nmhip; i++) {
        uint32_t tid;
        long span = mhip_span(r, yend, &tid);
        if (span < 0) return bad("mhip", r);
        if (has32(dl_tid, n_del, tid)) { if (!db_write) return bad("deleted entry", r); }
        else { rd_at(r); rd_copy(span); kept++; }
        r += span;
        if ((i & 63) == 63) rb->yield();
    }
    if (r != yend) return bad("mhyp end", r);
    w_patch(out + 8, w_tell() - out);
    w_patch(out + 16, kept);
    *at = yend;
    return true;
}

/* Pass 2: the whole list, written without the batch (out >= 0), or just
 * checked (out < 0): laid out as expected, and none of the batch in it. */
static bool walk_db(int fd, int out, unsigned char *buf, int cap)
{
    db_write = out >= 0;
    w_begin(out, buf, cap);
    rd_open(fd, 0, BIG);
    if (!rd_tag("mhbd")) return bad("mhbd", 0);
    uint32_t hl = rd_le(4), total = rd_le(4);
    rd_at(20);
    uint32_t nch = rd_le(4);
    if (hl < 24 || (long)total != db_size) return bad("mhbd size", 0);
    rd_at(0); rd_copy(hl);
    long pos = hl;
    bool tracks = false;
    for (uint32_t c = 0; c < nch; c++) {
        if (pos + 16 > db_size) return bad("mhsd", pos);
        rd_at(pos);
        if (!rd_tag("mhsd")) return bad("mhsd", pos);
        uint32_t shl = rd_le(4), stot = rd_le(4), type = rd_le(4);
        if (shl < 16 || stot < shl || pos + (long)stot > db_size) return bad("mhsd size", pos);
        long sd = w_tell(), body = pos + shl, end = pos + stot;
        rd_at(pos); rd_copy(shl);
        if (type == 1) {
            if (tracks || !walk_tracks(body, end)) return false;
            tracks = true;
        } else if (type == 2 || type == 3 || type == 5) {   /* playlists, podcasts, smart playlists */
            rd_at(body);
            if (!rd_tag("mhlp")) return bad("mhlp", body);
            uint32_t lhl = rd_le(4), npl = rd_le(4);
            if (lhl < 12 || body + (long)lhl > end) return bad("mhlp size", body);
            rd_at(body); rd_copy(lhl);
            long p = body + lhl;
            for (uint32_t j = 0; j < npl; j++) if (!walk_playlist(&p, end)) return false;
            if (p != end) return bad("mhlp end", p);
        } else {                                              /* anything else as it is */
            rd_at(body); rd_copy(end - body);
        }
        w_patch(sd + 8, w_tell() - sd);
        pos = end;
    }
    if (pos != db_size || !tracks) return bad("mhbd end", pos);
    w_patch(8, w_tell());
    w_flush();
    return !W.err;
}

/* Play Counts (per song, in the list's order) and On-The-Go playlists
 * (places in the list), without the batch: 1 written, 0 there's none,
 * -1 it isn't as expected */
static int counts_rewrite(int k, unsigned char *buf, int cap)
{
    static char name[MAX_PATH], nw[MAX_PATH];
    itfile(k, name, sizeof name, "");
    int fd = rb->open(name, O_RDONLY);
    if (fd < 0) return 0;
    long size = file_size(fd);
    unsigned char h[16], e[256];
    bool otg = k >= 2;
    bool ok = rb->read(fd, h, sizeof h) == sizeof h;
    uint32_t hl = le32(h + 4), el = le32(h + 8), n = le32(h + 12);
    ok = ok && !rb->memcmp(h, otg ? "mhpo" : "mhdp", 4) && hl >= 16 && el >= 4 &&
         el <= sizeof e && n <= 1000000 && size >= 0 && hl <= (unsigned long)size &&
         el * n <= (unsigned long)size - hl;
    itfile(k, nw, sizeof nw, NEW_SUFFIX);
    int out = ok ? rb->open(nw, O_WRONLY | O_CREAT | O_TRUNC, 0666) : -1;
    if (out < 0) { rb->close(fd); TRACE("itdb %s unexpected", name); return -1; }
    w_begin(out, buf, cap);
    rd_open(fd, 0, BIG);
    rd_copy(hl);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < n && ok; i++) {
        for (uint32_t j = 0; j < el; j++) e[j] = rd_byte();
        if (otg) {
            uint32_t v = le32(e);
            if (v >= db_ntr) { ok = false; break; }
            if (has32(dl_lt, n_del, v)) continue;
            v -= lower32(dl_lt, n_del, v);
            e[0] = v; e[1] = v >> 8; e[2] = v >> 16; e[3] = v >> 24;
        } else if (has32(dl_lt, n_del, i)) continue;
        w_put(e, el);
        kept++;
    }
    if (ok) rd_copy(size - (hl + (long)el * n));
    w_patch(12, kept);
    w_flush();
    ok = ok && !W.err;
    rb->close(out);
    rb->close(fd);
    if (!ok) rb->remove(nw);
    TRACE("itdb %s entries=%lu kept=%lu ok=%d", name, (unsigned long)n, (unsigned long)kept, ok);
    return ok ? 1 : -1;
}

/* Take the batch out of iTunes' list, and its companions. 1 done (or none
 * of the batch is in it), 0 it can't be done: nothing has changed. */
static int itdb_delete(unsigned char *buf, int cap, bool *unreadable)
{
    static char nw[MAX_PATH];
    int fd = rb->open(ITDB_FILE, O_RDONLY);
    if (fd < 0) return 1;                     /* no list to keep in step */
    db_size = file_size(fd);
    int r = itdb_match(fd);
    if (r <= 0) {
        rb->close(fd);
        if (r == 0) return 1;
        bool any = false;                     /* unreadable: fine unless the batch has iTunes' songs */
        for (int j = 0; j < ndl; j++) any |= dl[j].ipod;
        TRACE("itdb unreadable needed=%d", any);
        *unreadable = any;
        return !any;
    }
    /* each song once, in order */
    sort32(dl_lt, n_del);
    sort32(dl_tid, n_del);
    uint32_t want = db_ntr - n_del;
    itfile(0, nw, sizeof nw, NEW_SUFFIX);
    int out = rb->open(nw, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = out >= 0 && walk_db(fd, out, buf, cap) && db_kept == want;
    if (out >= 0) rb->close(out);
    rb->close(fd);
    if (ok) {                                 /* read it back */
        fd = rb->open(nw, O_RDONLY);
        db_size = fd >= 0 ? file_size(fd) : 0;
        ok = fd >= 0 && walk_db(fd, -1, buf, cap) && db_tracks == want;
        if (fd >= 0) rb->close(fd);
        if (!ok) *unreadable = true;
    } else if (out >= 0 && !W.err) *unreadable = true;
    uint32_t mask = 1;
    for (int k = 1; ok && k < 32; k++) {
        int c = counts_rewrite(k, buf, cap);
        if (c > 0) mask |= 1u << k;
        else if (c < 0) { ok = false; *unreadable = true; }
        else if (k >= 3) break;               /* OTGPlaylistInfo_N: until one's missing */
    }
    if (ok) ok = commit(mask);
    if (!ok) {
        for (int k = 0; k < 32; k++) { itfile(k, nw, sizeof nw, NEW_SUFFIX); rb->remove(nw); if (k >= 3 && !(mask & (1u << k))) break; }
        TRACE("itdb delete failed");
        return 0;
    }
    TRACE("itdb deleted=%d tracks=%lu files=%lx", n_del, (unsigned long)want, (unsigned long)mask);
    return 1;
}

/* ---- the queue, less some of its songs: the deleted ones, one taken out
 * of Up Next, or all of Up Next.
 * The playing song, if it went, gives way to the next (or the music stops,
 * if it was the last); otherwise it carries on exactly where it is. Rockbox
 * gives plugins no way to take songs out of its queue, so it's built again
 * without them: from ORBIT's own copy on 3.15, otherwise read back from
 * Rockbox through a file (a queue can be longer than ORBIT's memory). The
 * same when stopped, for the song to carry on from. */
static uint8_t *gone;                     /* per track: deleted */
#define GONE(t) ((t) >= 0 && (gone[(t) >> 3] & (1 << ((t) & 7))))
static struct dead *gone_h; static int ngone;
static struct redir *redir;               /* the same, and where your playlists go instead */

enum { QR_GONE, QR_ONE, QR_AFTER };       /* the deleted songs; the one at `which`; all after the playing one */

static void resume_at(int index, const char *path, unsigned long elapsed, unsigned long offset)
{
    struct system_status *g = rb->global_status;
    g->resume_index = index;
    if (index >= 0) {
        g->resume_crc32 = rb->crc_32(path, rb->strlen(path), 0xffffffff);
        g->resume_elapsed = elapsed;
        g->resume_offset = offset;
    }
}

/* Returns how many songs went, or -1 if it couldn't be done. */
static int queue_rebuild(int how, int which)
{
    struct mp3entry *id3 = current();
    struct system_status *g = rb->global_status;
    bool playing = id3 != NULL, paused = rb->audio_status() & AUDIO_STATUS_PAUSE;
    unsigned long elapsed = playing ? id3->elapsed : g->resume_elapsed;
    unsigned long offset = playing ? id3->offset : g->resume_offset;
    bool wrap = rb->global_settings->repeat_mode == REPEAT_ALL;
    static char path[MAX_PATH];
    uq_epoch++;
    if (!playing) {
        if (g->resume_index < 0) return 0;
        if (!res_loaded && rb->playlist_resume() == -1) return 0;
        res_loaded = true;
    }
#if OLD_API
    if (!q_owned) {
        if (how != QR_GONE) return -1;    /* 3.15 can't say where it is in a queue it didn't start */
        /* a queue started outside ORBIT: Rockbox passes over missing files */
        if (playing && GONE(player_track())) rb->audio_next();
        else if (playing) rb->audio_flush_and_reload_tracks();
        return 0;
    }
    int cur = playing ? player_pos() : g->resume_index;
    if (cur < 0 || cur >= q_n) {
        if (how != QR_GONE) return -1;
        /* lost track of where it is: let Rockbox pass over the missing files */
        q_owned = false; q_n = 0;
        if (playing && GONE(player_track())) rb->audio_next();
        else if (playing) rb->audio_flush_and_reload_tracks();
        return 0;
    }
    int k = 0, at = -1, ins = -1;
    bool cur_gone = false;
    for (int i = 0; i < q_n; i++) {
        int t = q_order[i];
        if (i == q_ins) ins = k;                   /* where Up Next goes, moved up */
        bool drop = how == QR_GONE ? GONE(t) : how == QR_ONE ? i == which : i > cur;
        if (drop) { if (i == cur) cur_gone = true; continue; }
        if (at < 0 && i >= cur) at = k;
        q_order[k++] = t;
    }
    if (q_ins == q_n) ins = k;
    if (k == q_n) return 0;
    int dropped = q_n - k, m = 0;
    if (how == QR_GONE) {
        for (int i = 0; i < q_n; i++) if (!GONE(q_orig[i])) q_orig[m++] = q_orig[i];
    } else {
        /* the original order keeps the songs that stay, each as often as it's
         * still queued (counted in the cover buffers, free just now) */
        scratch_claim();
        uint8_t *cnt = scratch;
        rb->memset(cnt, 0, ntrk);
        for (int i = 0; i < k; i++) if (cnt[q_order[i]] < 255) cnt[q_order[i]]++;
        for (int i = 0; i < q_n; i++) if (cnt[q_orig[i]]) { cnt[q_orig[i]]--; q_orig[m++] = q_orig[i]; }
    }
    q_n = k;
    if (at < 0 && wrap) at = 0;
    if (cur_gone) elapsed = offset = 0;
    if (playing && at < 0) rb->audio_stop();
    int start = at < 0 ? 0 : at;
    int got = q_n ? build_playlist(q_order, q_n, &start) : 0;
    if (got != q_n) {                         /* a file went missing meanwhile */
        rb->memset(in_queue, 0, sizeof in_queue);
        for (int i = 0; i < got; i++) in_queue[q_order[i] >> 3] |= 1 << (q_order[i] & 7);
        m = 0;
        for (int i = 0; i < q_n; i++) if (in_queue[q_orig[i] >> 3] & (1 << (q_orig[i] & 7))) q_orig[m++] = q_orig[i];
        q_n = got;
    }
    q_ins = got == k && at >= 0 && ins > at + 1 ? ins : -1;   /* what was queued is still queued */
    if (!got) { q_owned = false; at = -1; }
    if (at >= 0 && playing) {
        q_expect = start;
        rb->playlist_start(start, elapsed, offset);
        if (paused) rb->audio_pause();
    } else if (at >= 0) {
        q_pos = -1;
        if (track_path(q_order[start], path, sizeof path)) resume_at(start, path, elapsed, offset);
        path_done();
    } else resume_at(-1, NULL, 0, 0);
    if (q_owned) queue_save();
    TRACE("queue without %s n=%d at=%d playing=%d", how == QR_GONE ? "deleted" : how == QR_ONE ? "one" : "upnext",
          q_n, at, playing);
#else
    int n = rb->playlist_amount();
    if (n <= 0) return 0;
    int first = rb->playlist_get_first_index(NULL);
    int cur = playing ? player_pos() : (g->resume_index - first + n) % n;
    if (cur < 0) {                            /* lost track of where it is */
        if (how != QR_GONE) return -1;
        if (playing) rb->audio_flush_and_reload_tracks();
        return 0;
    }
    static struct playlist_track_info info;
    static char at_path[MAX_PATH];
    rb->mkdir(CACHE_DIR);
    int fd = rb->open(REQUEUE_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return -1;
    int kept = 0, at = -1, dropped = 0, last = -1;
    bool cur_gone = false, ok = true;
    for (int d = 0; d < n && ok; d++) {
        if (rb->playlist_get_track_info(NULL, (first + d) % n, &info) < 0) { ok = false; break; }
        bool drop = how == QR_GONE ? ngone && dead_find(gone_h, ngone, info.filename) >= 0
                  : how == QR_ONE ? d == which : d > cur;
        if (drop) {
            dropped++;
            if (d == cur) cur_gone = true;
            continue;
        }
        if (d <= ins_last) last = kept;            /* the end of what's queued, moved up */
        if (at < 0 && d >= cur) { at = kept; rb->strlcpy(at_path, info.filename, sizeof at_path); }
        if (!kept) rb->strlcpy(path, info.filename, sizeof path);
        ok = rb->fdprintf(fd, "%c%s\n", info.attr & PLAYLIST_ATTR_QUEUED ? 'Q' : 'A', info.filename) > 0;
        kept++;
        if ((d & 31) == 31) rb->yield();
    }
    rb->close(fd);
    if (!ok || !dropped) {
        rb->remove(REQUEUE_FILE);
        TRACE("queue without %s none ok=%d", how == QR_GONE ? "deleted" : "upnext", ok);
        return ok ? 0 : -1;
    }
    if (at < 0 && wrap && kept) { at = 0; rb->strlcpy(at_path, path, sizeof at_path); }
    if (cur_gone) elapsed = offset = 0;
    if (playing && at < 0) rb->audio_stop();
    if (rb->playlist_create(NULL, NULL) != 0) { rb->remove(REQUEUE_FILE); return -1; }
    fd = rb->open(REQUEUE_FILE, O_RDONLY);
    int in = 0;
    while (fd >= 0 && rb->read_line(fd, path, sizeof path) > 0) {
        if (path[0] && rb->playlist_insert_track(NULL, path + 1, PLAYLIST_INSERT_LAST, path[0] == 'Q', false) >= 0) in++;
        if ((in & 31) == 31) rb->yield();
    }
    if (fd >= 0) rb->close(fd);
    rb->remove(REQUEUE_FILE);
    rb->playlist_sync(NULL);
    if (at >= in) at = -1;
    if (at >= 0 && playing) {
        rb->playlist_start(at, elapsed, offset);
        if (paused) rb->audio_pause();
    } else if (at >= 0) resume_at(at, at_path, elapsed, offset);
    else resume_at(-1, NULL, 0, 0);
    ins_last = in == kept && at >= 0 && ins_last > cur && last > at ? last : -1;
    TRACE("queue without %s n=%d at=%d playing=%d", how == QR_GONE ? "deleted" : how == QR_ONE ? "one" : "upnext",
          in, at, playing);
#endif
    cur_path[0] = 0; resolved_at = -1; res_index = -2;
    return dropped;
}

static void queue_drop_gone(void) { queue_rebuild(QR_GONE, 0); }

/* ------------------------------------------------------------------ films
 * Films are in /Movies: Name.orbf, the picture (src/movie.h, made by
 * film.html on a Mac), and beside it Name.m4a (or .mp3), its sound, which
 * Rockbox plays as it would a song; the picture follows it. While a film's
 * open its sound is the queue: the music's queue is kept in a file first
 * and put back, where it was, when the film closes. /Movies has a
 * database.ignore (the installer puts it there) so Rockbox's database, and
 * so ORBIT's library, leaves the sound files out. */
#define MOVIE_DIR "/Movies"
#define FILMS_FILE CACHE_DIR "/films.txt"           /* where you stopped watching each */
#define FILM_QUEUE CACHE_DIR "/film-queue.txt"
#define MAX_FILMS 40
static char film_file[MAX_FILMS][56];
static uint32_t film_at_ms[MAX_FILMS];
static int n_films = -1, film_i = -1, film_fd = -1;
static char film_sound[MAX_PATH];
static bool film_has_sound, film_seen, film_paused, film_started;
static uint32_t film_want, film_clock, film_last_el;
static long film_since, film_want_at, film_want_t0, film_there_at, film_el_tick;
static int film_tries, film_repeat;
/* the music, kept */
static bool fq_kept;
static int fq_at;
static unsigned long fq_el, fq_off;

static void films_scan(void)
{
    n_films = 0;
    DIR *d = rb->opendir(MOVIE_DIR);
    if (!d) return;
    struct dirent *e;
    while ((e = rb->readdir(d)) != NULL && n_films < MAX_FILMS) {
        const char *nm = (const char *)e->d_name;
        int len = rb->strlen(nm);
        if (nm[0] == '.' || len < 6 || len - 5 >= (int)sizeof film_file[0] || rb->strcasecmp(nm + len - 5, ".orbf")) continue;
        /* in order by name */
        int k = n_films++;
        while (k > 0 && rb->strcasecmp(film_file[k - 1], nm) > 0) { rb->strcpy(film_file[k], film_file[k - 1]); k--; }
        rb->strlcpy(film_file[k], nm, len - 4);
    }
    rb->closedir(d);
    rb->memset(film_at_ms, 0, sizeof film_at_ms);
    int fd = rb->open(FILMS_FILE, O_RDONLY);
    static char line[96];
    while (fd >= 0 && rb->read_line(fd, line, sizeof line) > 0) {
        char *sp = rb->strchr(line, ' ');
        if (!sp) continue;
        for (int i = 0; i < n_films; i++) if (!rb->strcmp(sp + 1, film_file[i])) film_at_ms[i] = rb->atoi(line);
    }
    if (fd >= 0) rb->close(fd);
    TRACE("films n=%d", n_films);
}

int plat_movies(void) { if (n_films < 0) films_scan(); return n_films; }
const char *plat_movie_name(int i) { return i >= 0 && i < plat_movies() ? film_file[i] : ""; }
uint32_t plat_movie_saved(int i) { return i >= 0 && i < plat_movies() && !OLD_API ? film_at_ms[i] : 0; }

void plat_movie_save(int i, uint32_t ms)
{
    if (i < 0 || i >= plat_movies() || film_at_ms[i] == ms) return;
    film_at_ms[i] = ms;
    rb->mkdir(CACHE_DIR);
    int fd = rb->open(FILMS_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    for (int k = 0; k < n_films; k++) if (film_at_ms[k]) rb->fdprintf(fd, "%lu %s\n", (unsigned long)film_at_ms[k], film_file[k]);
    rb->close(fd);
}

int plat_movie_read(uint32_t off, void *buf, int len)
{
    if (film_fd < 0 || rb->lseek(film_fd, off, SEEK_SET) != (off_t)off) return -1;
    return rb->read(film_fd, buf, len);
}

/* the picture and a frame's data, in the covers' memory: they wait meanwhile */
void *plat_movie_mem(int *size)
{
    scratch_claim();
    *size = (int)scratch_size;
    return scratch;
}

int plat_movie_open(int i)
{
    static char path[MAX_PATH];
    if (i < 0 || i >= plat_movies()) return -1;
    rb->snprintf(path, sizeof path, MOVIE_DIR "/%s.orbf", film_file[i]);
    film_fd = rb->open(path, O_RDONLY);
    if (film_fd < 0) return -1;
    film_i = i; film_on = true;
    film_has_sound = film_started = false;
    static const char *const exts[] = { ".m4a", ".mp3", ".aac", ".m4b" };
    for (unsigned k = 0; k < sizeof exts / sizeof *exts && !film_has_sound; k++) {
        rb->snprintf(film_sound, sizeof film_sound, MOVIE_DIR "/%s%s", film_file[i], exts[k]);
        film_has_sound = rb->file_exists(film_sound);
    }
    TRACE("film open %s sound=%d", film_file[i], film_has_sound);
    return 0;
}

/* the music's queue to a file, and where in it */
static void film_keep_music_(void);
static void film_keep_music(void)
{
    film_keep_music_();
    TRACE("film music kept=%d at=%d el=%lu", fq_kept, fq_at, fq_el);
}
static void film_keep_music_(void)
{
    struct mp3entry *id3 = current();
    struct system_status *g = rb->global_status;
    fq_kept = false;
    if (bm_remembers(st_track) && id3) bm_save(st_track, id3->elapsed);   /* an audiobook's place */
    fq_el = id3 ? id3->elapsed : g->resume_elapsed;
    fq_off = id3 ? id3->offset : g->resume_offset;
    if (!id3) {
        if (g->resume_index < 0) return;
        if (!res_loaded && rb->playlist_resume() == -1) return;
        res_loaded = true;
    }
#if OLD_API
    int cur = id3 ? player_pos() : g->resume_index;
    fq_kept = q_owned && cur >= 0 && cur < q_n;
    fq_at = cur;
#else
    int n = rb->playlist_amount();
    if (n <= 0) return;
    int first = rb->playlist_get_first_index(NULL);
    int cur = id3 ? player_pos() : (g->resume_index - first + n) % n;
    if (cur < 0) return;
    static struct playlist_track_info info;
    rb->mkdir(CACHE_DIR);
    int fd = rb->open(FILM_QUEUE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0) return;
    bool ok = true;
    for (int d = 0; d < n && ok; d++) {
        ok = rb->playlist_get_track_info(NULL, (first + d) % n, &info) >= 0 &&
             rb->fdprintf(fd, "%c%s\n", info.attr & PLAYLIST_ATTR_QUEUED ? 'Q' : 'A', info.filename) > 0;
        if ((d & 31) == 31) rb->yield();
    }
    rb->close(fd);
    fq_kept = ok; fq_at = cur;
    if (!ok) rb->remove(FILM_QUEUE);
#endif
}

static void film_music_back(void)
{
    static char path[MAX_PATH];
    uq_epoch++;
    cur_path[0] = 0; resolved_at = -1; res_index = -2;
    if (!fq_kept) { resume_at(-1, NULL, 0, 0); TRACE("film music back none"); return; }
#if OLD_API
    int start = fq_at;
    int got = build_playlist(q_order, q_n, &start);
    q_pos = -1;
    if (got && track_path(q_order[start], path, sizeof path)) resume_at(start, path, fq_el, fq_off);
    else resume_at(-1, NULL, 0, 0);
    path_done();
    TRACE("film music back n=%d at=%d", got, fq_at);
#else
    static char at_path[MAX_PATH];
    int in = 0;
    at_path[0] = 0;
    if (rb->playlist_create(NULL, NULL) == 0) {
        int fd = rb->open(FILM_QUEUE, O_RDONLY);
        while (fd >= 0 && rb->read_line(fd, path, sizeof path) > 0) {
            if (path[0] && rb->playlist_insert_track(NULL, path + 1, PLAYLIST_INSERT_LAST, path[0] == 'Q', false) >= 0) {
                if (in == fq_at) rb->strlcpy(at_path, path + 1, sizeof at_path);
                in++;
            }
            if ((in & 31) == 31) rb->yield();
        }
        if (fd >= 0) rb->close(fd);
        rb->playlist_sync(NULL);
    }
    rb->remove(FILM_QUEUE);
    if (at_path[0]) resume_at(fq_at, at_path, fq_el, fq_off);
    else resume_at(-1, NULL, 0, 0);
    TRACE("film music back n=%d at=%d", in, fq_at);
#endif
    res_loaded = true;
    fq_kept = false;
}

void plat_movie_start(uint32_t ms)
{
    /* the screen stays on, the CPU at full speed, and the sound doesn't repeat */
    if (rb->global_settings->backlight_timeout > 0) rb->backlight_set_timeout(0);
#if CONFIG_CHARGING
    if (rb->global_settings->backlight_timeout_plugged > 0) rb->backlight_set_timeout_plugged(0);
#endif
    film_repeat = rb->global_settings->repeat_mode;
    rb->global_settings->repeat_mode = REPEAT_OFF;
    film_started = true;
    film_seen = film_paused = false;
    film_clock = ms; film_since = *rb->current_tick;
    film_want = 0; film_tries = 0; film_last_el = 0; film_el_tick = 0;
    if (!film_has_sound) {                     /* a silent film: the iPod's own clock */
        if (current()) rb->audio_pause();
        return;
    }
    film_keep_music();
    if (current()) rb->audio_stop();
    if (rb->playlist_create(NULL, NULL) != 0 ||
        rb->playlist_insert_track(NULL, film_sound, PLAYLIST_INSERT_LAST, false, true) < 0) {
        film_has_sound = false; TRACE("film sound failed"); return;
    }
    rb->playlist_start(0, 0, 0);
    film_want = ms; film_want_at = film_want_t0 = *rb->current_tick; film_there_at = 0;
}

int32_t plat_movie_ms(void)
{
    long now = *rb->current_tick;
    if (!film_on) return -1;
    rb->reset_poweroff_timer();
    if (!film_has_sound) {
        uint32_t e = film_paused ? film_clock : film_clock + (uint32_t)(now - film_since) * (1000 / HZ);
        return e;
    }
    struct mp3entry *id3 = current();
    if (!id3 || rb->strcmp(id3->path, film_sound)) {
        if (film_seen && !(rb->audio_status() & AUDIO_STATUS_PLAY)) return -2;   /* it ended */
        return -1;
    }
    film_seen = true;
    uint32_t e = id3->elapsed;
    /* to a place in it (where you stopped, or skipped to): once it's
     * playing, and again if Rockbox undoes the seek as it loads, until it's
     * held there a second; the picture waits there meanwhile */
    if (film_want) {
        bool there = e + 500 >= film_want && e <= film_want + 3000;
        if (there) {
            if (!film_there_at) film_there_at = now;
            else if (now - film_there_at >= HZ) film_want = 0;
        } else {
            film_there_at = 0;
            if (film_tries >= 8 || now - film_want_t0 > 15 * HZ) { film_want = 0; TRACE("film seek failed"); }
            else if (e > 0 && now - film_want_at > HZ * 7 / 10) { rb->audio_ff_rewind((long)film_want); film_tries++; film_want_at = now; }
        }
        if (film_want) return (int32_t)film_want;
    }
    /* Rockbox moves elapsed on in steps: in between, the clock */
    if (e != film_last_el) { film_last_el = e; film_el_tick = now; }
    else if (!(rb->audio_status() & AUDIO_STATUS_PAUSE) && film_el_tick) e += MIN((uint32_t)(now - film_el_tick) * (1000 / HZ), 400u);
    return (int32_t)e;
}

void plat_movie_pause(int p)
{
    if (!film_has_sound) {
        if (p && !film_paused) film_clock = (uint32_t)plat_movie_ms();
        if (!p && film_paused) film_since = *rb->current_tick;
        film_paused = p;
        return;
    }
    if (p) rb->audio_pause(); else rb->audio_resume();
}

int plat_movie_seek(uint32_t ms)
{
    if (!film_has_sound) { film_clock = ms; film_since = *rb->current_tick; return 0; }
#if OLD_API
    (void)ms;
    return -1;                                 /* 3.15 stops an .m4a it's asked to seek in */
#else
    if (!current()) return -1;
    rb->audio_ff_rewind((long)ms);
    film_want = ms; film_tries = 0; film_there_at = 0;
    film_want_at = film_want_t0 = *rb->current_tick;
    return 0;
#endif
}

void plat_movie_close(void)
{
    if (film_fd >= 0) rb->close(film_fd);
    film_fd = -1;
    if (!film_on) return;
    film_on = false;
    if (!film_started) return;                /* (it couldn't be read: nothing was touched) */
    film_started = false;
    if (film_has_sound) { rb->audio_stop(); film_music_back(); }
    rb->global_settings->repeat_mode = film_repeat;
    rb->backlight_set_timeout(rb->global_settings->backlight_timeout);
#if CONFIG_CHARGING
    rb->backlight_set_timeout_plugged(rb->global_settings->backlight_timeout_plugged);
#endif
    TRACE("film close");
}

/* ---- Up Next: the songs after the playing one, as the queue has them */
int player_upnext_count(void)
{
    if (!current()) return 0;
    int pos = player_pos();
#if OLD_API
    if (!q_owned || pos < 0) return -1;
    return MAX(0, q_n - pos - 1);
#else
    if (pos < 0) return -1;
    return MAX(0, rb->playlist_amount() - pos - 1);
#endif
}

#if !OLD_API
/* Rockbox reads a queue's file names from its playlist file as they're
 * asked for: the rows on screen keep theirs */
#define UQ_ROWS 16
static struct uq_row { unsigned epoch; int n, first, idx, t; char name[64]; } uq_rows[UQ_ROWS];
#endif

int player_upnext(int i, const char **name)
{
    if (name) *name = "";
    if (i < 0 || i >= player_upnext_count()) return -1;
    int pos = player_pos();
#if OLD_API
    return q_order[pos + 1 + i];
#else
    int n = rb->playlist_amount(), first = rb->playlist_get_first_index(NULL);
    int idx = (first + pos + 1 + i) % n;
    struct uq_row *r = &uq_rows[i % UQ_ROWS];
    if (r->epoch != uq_epoch + 1 || r->n != n || r->first != first || r->idx != idx) {
        static struct playlist_track_info info;
        *r = (struct uq_row){ uq_epoch + 1, n, first, idx, -1, "" };
        if (rb->playlist_get_track_info(NULL, idx, &info) >= 0) {
            r->t = track_of_path(info.filename);
            const char *base = rb->strrchr(info.filename, '/');
            rb->strlcpy(r->name, base ? base + 1 : info.filename, sizeof r->name);
            char *dot = rb->strrchr(r->name, '.');
            if (dot && dot != r->name) *dot = 0;
        }
    }
    if (name) *name = r->name;
    return r->t;
#endif
}

void player_upnext_play(int i)
{
    if (i < 0 || i >= player_upnext_count()) return;
    int pos = player_pos();
#if OLD_API
    q_expect = pos + 1 + i;
    rb->playlist_start(pos + 1 + i, 0, 0);
#else
    int n = rb->playlist_amount(), first = rb->playlist_get_first_index(NULL);
    rb->playlist_start((first + pos + 1 + i) % n, 0, 0);
#endif
    uq_epoch++;
    cur_path[0] = 0; resolved_at = -1;
    TRACE("upnext play i=%d", i);
}

int player_upnext_remove(int i)
{
    if (i < 0 || i >= player_upnext_count()) return -1;
    int r = queue_rebuild(QR_ONE, player_pos() + 1 + i);
    TRACE("upnext remove i=%d dropped=%d", i, r);
    if (r <= 0) { orbit_hint("Couldn't change Up Next"); return -1; }
    return 0;
}

int player_upnext_clear(void)
{
    int c = player_upnext_count();
    if (c < 0) { orbit_hint("Couldn't change Up Next"); return -1; }
    int r = c ? queue_rebuild(QR_AFTER, 0) : 0;
    TRACE("upnext clear dropped=%d", r);
    if (r < 0) { orbit_hint("Couldn't change Up Next"); return -1; }
    return 0;
}

/* ---- ORBIT's library without them: ids close up, in the same order.
 * Returns the map from old ids to new (-1: gone), in room. */
static int *library_drop_gone(unsigned char *room)
{
    int *map = (int *)room;
    int *amap = map + ntrk;
    int *rmap = amap + nalb;
    int k = 0, old_n = ntrk;
    for (int t = 0; t < ntrk; t++) {
        if (GONE(t)) { map[t] = -1; continue; }
        map[t] = k;
        trk[k++] = trk[t];
    }
    ntrk = k;
    /* albums with songs left, and artists with albums left */
    for (int al = 0; al < nalb; al++) amap[al] = -1;
    for (int t = 0; t < ntrk; t++) amap[trk[t].album] = 0;
    static char name[64];
    int ka = 0;
    for (int al = 0; al < nalb; al++) {
        if (amap[al] < 0) {                   /* gone: its cached cover too */
            cache_name(al, name, sizeof name);
            rb->remove(name);
            continue;
        }
        amap[al] = ka;
        alb[ka] = alb[al];
        art_state[ka] = art_state[al] == 2 ? 2 : 0;
        if (ipa) ipa[ka] = ipa[al];
        ka++;
    }
    nalb = ka;
    for (int a = 0; a < nart; a++) rmap[a] = -1;
    for (int al = 0; al < nalb; al++) rmap[alb[al].artist] = 0;
    int kr = 0;
    for (int a = 0; a < nart; a++) {
        if (rmap[a] < 0) continue;
        rmap[a] = kr;
        art_name[kr++] = art_name[a];
    }
    nart = kr;
    for (int al = 0; al < nalb; al++) { alb[al].artist = (uint16_t)rmap[alb[al].artist]; alb[al].first = -1; }
    for (int t = 0; t < ntrk; t++) {
        trk[t].album = (uint16_t)amap[trk[t].album];
        if (alb[trk[t].album].first < 0) alb[trk[t].album].first = t;
    }
#if OLD_API
    for (int i = 0; i < q_n; i++) { q_order[i] = map[q_order[i]]; q_orig[i] = map[q_orig[i]]; }
    q_pos = -1; q_expect = -1;
#endif
    paths_index();
    n_it = 0;                                 /* iTunes' ids, for the songs still here */
    for (int t = 0; t < old_n; t++) if (map[t] >= 0) { tid_of[map[t]] = tid_of[t]; n_it += tid_of[t] != 0; }
    cur_path[0] = 0; resolved_at = -1; res_index = -2; uq_epoch++;
    TRACE("lib tracks=%d albums=%d artists=%d", ntrk, nalb, nart);
    return map;
}

/* another copy of a song that's going: same album, same title (what Remove
 * Duplicates leaves) */
static int survivor(int g)
{
    for (int t = 0; t < ntrk; t++)
        if (!GONE(t) && trk[t].album == trk[g].album && !rb->strcasecmp(str + trk[t].title, str + trk[g].title))
            return t;
    return -1;
}

/* The better of two copies of a song: the one iTunes knows about, then the
 * one of higher quality (bit rate). */
int lib_track_book(int t) { return t >= 0 && t < ntrk && (it_fx[t] & FX_BOOK); }

int lib_track_rank(int t)
{
    static char path[MAX_PATH];
    if (t < 0 || t >= ntrk || !track_path(t, path, sizeof path)) { path_done(); return 0; }
    path_done();
    int r = in_itunes(path) ? 1 << 20 : 0;
    int fd = rb->open(path, O_RDONLY);
    if (fd >= 0) {
        if (rb->get_metadata(&tag_id3, fd, path)) r += MIN((int)tag_id3.bitrate, (1 << 20) - 1);
        rb->close(fd);
    }
    TRACE("rank track=%d rank=%d", t, r);
    return r;
}

static void playlists_scan(const struct redir *gone, int ngone);

int lib_delete(const int *ids, int n)
{
    static char path[MAX_PATH];
    if (n <= 0) return 0;
    rb->remove(LIBC_FILE);
    cats_forget();
    lyr_track = -1;
    boost(true);
    scratch_claim();
    /* the memory: which songs (kept to the end), then each batch's work */
    unsigned char *p = scratch;
    uint8_t *pick = p;              p += (maxtrk + 7) / 8;
    gone = p;                       p += (maxtrk + 7) / 8;
    p = (unsigned char *)(((unsigned long)p + 3) & ~3UL);
    gone_h = (struct dead *)p;      p += n * sizeof *gone_h;
    redir = (struct redir *)p;      p += n * sizeof *redir;
    unsigned char *work = p;
    size_t work_size = scratch + scratch_size - work;
    rb->memset(pick, 0, (maxtrk + 7) / 8);
    rb->memset(gone, 0, (maxtrk + 7) / 8);
    int want = 0;
    for (int i = 0; i < n; i++) {
        int t = ids[i];
        if (t < 0 || t >= ntrk || (pick[t >> 3] & (1 << (t & 7)))) continue;
        pick[t >> 3] |= 1 << (t & 7);
        want++;
    }
    /* a batch: its songs, their records, places and index removals, and a
     * write buffer */
    int batch = MIN(DEL_BATCH, want);
    del_cap = 2 * batch;
    dl = (struct dent *)work;
    dl_lt = (uint32_t *)(dl + batch);
    dl_tid = dl_lt + del_cap;
    mpl_del = dl_tid + del_cap;
    rm_pool = mpl_del + del_cap + 1;
    unsigned char *wbuf = (unsigned char *)(rm_pool + MAX_SORTS * (del_cap + 1));
    int wcap = 8 * 1024;
    if (!want) { boost(false); return 0; }
    if (wbuf + wcap > scratch + scratch_size) { boost(false); orbit_hint("Nothing deleted (out of memory)"); return -1; }
    if (want == 1) rb->splash(0, "Deleting…");
    else rb->splashf(0, "Deleting %d songs…", want);
    TRACE("delete n=%d", want);

    int done = 0, failed = 0;
    bool unreadable = false, stopped = false;
    ngone = 0;
    for (int t = 0; t < ntrk && !stopped; ) {
        ndl = 0;
        for (; t < ntrk && ndl < batch; t++) {
            if (!(pick[t >> 3] & (1 << (t & 7)))) continue;
            if (!track_path(t, path, sizeof path)) { failed++; continue; }
            dl[ndl++] = (struct dent){ path_hash(path), path_hash2(path), t, in_itunes(path) };
        }
        path_done();
        /* by hash, for finding paths among them */
        for (int gap = ndl / 2; gap > 0; gap /= 2)
            for (int i = gap; i < ndl; i++)
                for (int j = i - gap; j >= 0 && (dl[j].h1 > dl[j + gap].h1 ||
                     (dl[j].h1 == dl[j + gap].h1 && dl[j].h2 > dl[j + gap].h2)); j -= gap) {
                    struct dent x = dl[j]; dl[j] = dl[j + gap]; dl[j + gap] = x;
                }
        if (!itdb_delete(wbuf, wcap, &unreadable)) { stopped = true; failed += ndl; break; }
        for (int j = 0; j < ndl; j++) {
            int tt = dl[j].t;
            if (!track_path(tt, path, sizeof path)) { failed++; continue; }
            if (rb->remove(path) < 0 && rb->file_exists(path)) { failed++; TRACE("delete failed %s", path); continue; }
            gone[tt >> 3] |= 1 << (tt & 7);
            gone_h[ngone].h1 = dl[j].h1; gone_h[ngone].h2 = dl[j].h2;
            redir[ngone] = (struct redir){ gone_h[ngone], tt };
            ngone++;
            done++;
        }
        path_done();
    }
    if (done) {
        for (int i = 0; i < ngone; i++) redir[i].to = survivor(redir[i].to);
        dead_sort(gone_h, ngone);
        dead_add(gone_h, ngone, (struct dead *)work, work_size / sizeof(struct dead));
        queue_drop_gone();
        int *map = library_drop_gone(work);
        if (st_track >= 0) st_track = map[st_track];   /* the same song: don't count it again */
        for (int i = 0; i < ngone; i++) if (redir[i].to >= 0) redir[i].to = map[redir[i].to];
        redir_sort(redir, ngone);
        /* iTunes' playlists have changed; yours lose the songs too, or
         * have the copy that's still here instead */
        playlists_scan(redir, ngone);
        stats_scan();                        /* iTunes' list has changed: places, counts */
    }
    TRACE("deleted n=%d failed=%d unreadable=%d", done, failed, unreadable);
    boost(false);
    if (!done) {
        orbit_hint(unreadable ? "Nothing deleted (iTunes list error)" : "Nothing deleted (couldn't write)");
        return -1;
    }
    return done;
}

/* ------------------------------------------------------------------ playlists
 * One list, by name: the playlists iTunes (or the Finder) synced, read from
 * its database on the iPod (only iTunes changes those), and your own, made
 * on the iPod: files in Rockbox's playlist folder (/Playlists unless it's set
 * otherwise), which syncing leaves alone and Rockbox's own Playlists menu
 * shows too. ORBIT writes them as .m3u8: each song's path on a line, after
 * an #EXTINF line with its length, artist and title, so other players, and
 * ORBIT itself if the files move, can still find the songs. Files Rockbox or
 * a computer made are read too: paths absolute or relative to the file,
 * Windows backslashes and drive letters, a Mac's /Volumes/<iPod>, file://
 * URLs, and .m3u in Rockbox's codepage (made .m3u8 if ORBIT changes one). */

#define MAX_PL 128
#define PL_NAMES 4096
enum { PK_ITUNES, PK_M3U8, PK_M3U };
struct pl {
    uint16_t name;                  /* in pl_names */
    uint16_t uid;
    uint8_t kind;
    int32_t at, end, listed;        /* iTunes: where its entries are, and how many */
    int32_t size;                   /* the songs it lists that are in the library */
};
static struct pl pls[MAX_PL];
static int npl;
static char pl_names[PL_NAMES]; static int pl_names_used;
static uint16_t pl_uid;
static int *plc; static int plc_cap, plc_n; static uint16_t plc_uid;  /* one playlist's songs */

static uint16_t pl_next_uid(void) { if (!++pl_uid) pl_uid = 1; return pl_uid; }

static int pl_add_name(const char *name)
{
    int n = rb->strlen(name) + 1;
    if (pl_names_used + n > PL_NAMES) return -1;
    rb->memcpy(pl_names + pl_names_used, name, n);
    pl_names_used += n;
    return pl_names_used - n;
}

static void pl_drop_name(int off)
{
    int n = rb->strlen(pl_names + off) + 1;
    rb->memmove(pl_names + off, pl_names + off + n, pl_names_used - off - n);
    pl_names_used -= n;
    for (int p = 0; p < npl; p++) if (pls[p].name > off) pls[p].name -= n;
}

static void pl_sort(void)
{
    for (int i = 1; i < npl; i++)
        for (int j = i; j > 0 && rb->strcasecmp(pl_names + pls[j - 1].name, pl_names + pls[j].name) > 0; j--) {
            struct pl t = pls[j]; pls[j] = pls[j - 1]; pls[j - 1] = t;
        }
}

static int pl_of_uid(int uid) { for (int p = 0; p < npl; p++) if (pls[p].uid == uid) return p; return -1; }

/* a playlist called that (case aside): own 1 yours, 0 iTunes', -1 either */
static int pl_named(const char *name, int own)
{
    for (int p = 0; p < npl; p++)
        if ((own < 0 || own == (pls[p].kind != PK_ITUNES)) && !rb->strcasecmp(pl_names + pls[p].name, name)) return p;
    return -1;
}

static char pl_dirbuf[MAX_PATH];
static const char *pl_dir(void)
{
    const char *d = (const char *)rb->global_settings->playlist_catalog_dir;
    rb->strlcpy(pl_dirbuf, d && d[0] == '/' ? d : "/Playlists", sizeof pl_dirbuf);
    int n = rb->strlen(pl_dirbuf);
    while (n > 1 && pl_dirbuf[n - 1] == '/') pl_dirbuf[--n] = 0;
    return pl_dirbuf;
}

static void pl_file(int p, char *buf, int len, const char *suffix)
{
    rb->snprintf(buf, len, "%s/%s.%s%s", pl_dir(), pl_names + pls[p].name,
                 pls[p].kind == PK_M3U ? "m3u" : "m3u8", suffix);
}

/* ---- a playlist file's lines, as songs */

/* "/a/./b//c/../d" as "/a/b/d" */
static void path_tidy(char *p)
{
    char *out = p, *in = p;
    while (*in) {
        while (*in == '/') in++;
        if (!*in) break;
        char *seg = in;
        while (*in && *in != '/') in++;
        int len = in - seg;
        if (len == 1 && seg[0] == '.') continue;
        if (len == 2 && seg[0] == '.' && seg[1] == '.') {
            while (out > p && *--out != '/') ;
            continue;
        }
        *out++ = '/';
        rb->memmove(out, seg, len);
        out += len;
    }
    if (out == p) *out++ = '/';
    *out = 0;
}

static int hexval(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

/* the file a playlist line names, as a path on the iPod */
static void line_path(const char *l, const char *dir, char *out, int len)
{
    static char tmp[MAX_PATH];
    bool url = !rb->strncasecmp(l, "file://", 7);
    if (url) { l += 7; if (l[0] == '/' && l[1] && l[2] == ':') l++; }       /* file:///C:/... */
    int n = 0;
    for (; *l && n < (int)sizeof tmp - 1; l++) {
        int c = (unsigned char)*l;
        if (url && c == '%' && hexval(l[1]) >= 0 && hexval(l[2]) >= 0) { c = hexval(l[1]) * 16 + hexval(l[2]); l += 2; }
        tmp[n++] = c == '\\' ? '/' : c;
    }
    tmp[n] = 0;
    const char *p = tmp;
    if (((p[0] | 32) >= 'a' && (p[0] | 32) <= 'z') && p[1] == ':') p += 2;   /* a Windows drive */
    if (!rb->strncasecmp(p, "/Volumes/", 9)) {                               /* the iPod, on a Mac */
        const char *v = rb->strchr(p + 9, '/');
        p = v ? v : "/";
    }
    if (p[0] == '/') rb->strlcpy(out, p, len);
    else rb->snprintf(out, len, "%s/%s", dir, p);
    path_tidy(out);
}

/* "#EXTINF:secs,Artist - Title": the song by its title (and artist) */
static int track_by_info(const char *info)
{
    const char *c = rb->strchr(info, ',');
    if (!c) return -1;
    c++;
    const char *sep = rb->strcasestr(c, " - "), *title = sep ? sep + 3 : c;
    int alen = sep ? sep - c : 0, best = -1;
    for (int t = 0; t < ntrk; t++) {
        if (rb->strcasecmp(str + trk[t].title, title)) continue;
        const char *ar = str + art_name[alb[trk[t].album].artist];
        if (!sep || ((int)rb->strlen(ar) == alen && !rb->strncasecmp(ar, c, alen))) return t;
        if (best < 0) best = t;
    }
    return best;
}

/* One pass over playlist p's file. It lists songs: with what, see PW. */
enum { PW_COUNT, PW_LOAD, PW_REMOVE, PW_CLEAN, PW_CONVERT };
static struct {
    int skip;                                  /* PW_REMOVE: which song, as lib_playlist_songs() counts */
    const struct redir *gone; int ngone;       /* PW_CLEAN: the files just deleted */
    int songs, changed;                        /* out: songs it lists (that are in the library), entries changed */
} PW;

static bool pl_put(int fd, const char *a, const char *b)
{
    return fd < 0 || rb->fdprintf(fd, "%s%s\n", a, b) > 0;
}

/* a song as ORBIT lists it: its length, artist and title, then its file.
 * 1 written, 0 its file isn't known, -1 couldn't write */
static int pl_put_song(int fd, int t)
{
    static char song[MAX_PATH];
    if (!track_path(t, song, sizeof song)) return 0;
    return rb->fdprintf(fd, "#EXTINF:%d,%s - %s\n%s\n", trk[t].secs,
                        str + art_name[alb[trk[t].album].artist], str + trk[t].title, song) > 0 ? 1 : -1;
}

/* Returns false if the file couldn't be read, or rewritten. Rewriting
 * (PW_REMOVE, PW_CLEAN, PW_CONVERT) writes a new file beside it, in UTF-8,
 * and swaps it in only if something changed (or it was .m3u). */
static bool pl_pass(int p, int mode)
{
    static char src[MAX_PATH], tmp[MAX_PATH], line[MAX_PATH + 64], dec[3 * (MAX_PATH + 64)], info[MAX_PATH + 64], abs[MAX_PATH];
    pl_file(p, src, sizeof src, "");
    int in = rb->open(src, O_RDONLY);
    if (in < 0) return false;
    bool utf8 = pls[p].kind != PK_M3U;
    int out = -1;
    if (mode >= PW_REMOVE) {
        rb->snprintf(tmp, sizeof tmp, "%s/%s.m3u8" NEW_SUFFIX, pl_dir(), pl_names + pls[p].name);
        out = rb->open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (out < 0) { rb->close(in); return false; }
    }
    const char *dir = pl_dir();
    bool have_info = false, ok = true, first = true;
    int listed = 0;                                       /* songs found so far, as first listed */
    PW.songs = PW.changed = 0;
    if (mode == PW_LOAD) plc_n = 0;
    while (ok && rb->read_line(in, line, sizeof line) > 0) {
        char *l = line;
        if (first && (unsigned char)l[0] == 0xef && (unsigned char)l[1] == 0xbb && (unsigned char)l[2] == 0xbf) l += 3;
        first = false;
        if (!utf8) {
            *rb->iso_decode((unsigned char *)l, (unsigned char *)dec, -1, MIN((int)rb->strlen(l), (int)(sizeof dec - 1) / 3)) = 0;
            l = dec;
        }
        int n = rb->strlen(l);
        while (n && (l[n - 1] == ' ' || l[n - 1] == '\t')) l[--n] = 0;
        while (*l == ' ' || *l == '\t') l++;
        if (!*l) continue;
        if (*l == '#') {
            if (!rb->strncasecmp(l, "#EXTINF:", 8)) {        /* it goes with the next song */
                if (have_info) ok = pl_put(out, info, "");
                rb->strlcpy(info, l, sizeof info);
                have_info = true;
            } else ok = pl_put(out, l, "");
            continue;
        }
        line_path(l, dir, abs, sizeof abs);
        int g = mode == PW_CLEAN && PW.ngone ? redir_find(PW.gone, PW.ngone, abs) : -1;
        int t = g >= 0 ? PW.gone[g].to : track_of_path(abs);
        if (t < 0 && g < 0 && have_info) t = track_by_info(info + 8);
        bool drop = (g >= 0 && t < 0) || (t >= 0 && mode == PW_REMOVE && listed++ == PW.skip);
        if (drop) { PW.changed++; have_info = false; continue; }
        if (t >= 0) {
            if (mode == PW_LOAD && plc_n < plc_cap) plc[plc_n++] = t;
            PW.songs++;
        }
        if (g >= 0) {                                       /* the copy that's still here */
            int w = pl_put_song(out, t);
            ok = w >= 0; PW.changed++;
            if (!w) PW.songs--;
        }
        else {
            if (have_info) ok = pl_put(out, info, "");
            if (ok) ok = pl_put(out, l, "");
        }
        have_info = false;
        if ((PW.songs & 63) == 63) rb->yield();
    }
    if (ok && have_info) ok = pl_put(out, info, "");
    rb->close(in);
    path_done();
    if (out < 0) return true;
    rb->close(out);
    if (ok && (PW.changed || mode == PW_CONVERT)) {
        /* swap it in: the old file goes, and the new one takes its name (as .m3u8) */
        ok = rb->remove(src) >= 0 || !rb->file_exists(src);
        if (ok) {
            pls[p].kind = PK_M3U8;
            pl_file(p, src, sizeof src, "");
            ok = rb->rename(tmp, src) >= 0;
        }
        if (!ok) TRACE("playlist swap failed %s", src);
        return ok;
    }
    rb->remove(tmp);
    return ok;
}

/* ---- the list */

/* iTunes': mhbd > mhsd (type 2) > mhlp > mhyp, less the master playlist (the
 * whole library) and podcasts */
static void itunes_playlists(void)
{
    int fd = rb->open(ITDB_FILE, O_RDONLY);
    if (fd < 0) return;
    static char name[256];
    rd_open(fd, 0, BIG);
    if (rd_tag("mhbd")) {
        uint32_t hl = rd_le(4); rd_skip(12); uint32_t nch = rd_le(4);
        long pos = hl;
        for (uint32_t c = 0; c < nch; c++) {
            rd_at(pos);
            if (!rd_tag("mhsd")) break;
            uint32_t shl = rd_le(4), stotal = rd_le(4), type = rd_le(4);
            if (type == 2) {
                rd_at(pos + shl);
                if (!rd_tag("mhlp")) break;
                uint32_t lhl = rd_le(4), n = rd_le(4);
                long p = pos + shl + lhl, end = pos + stotal;
                for (uint32_t j = 0; j < n && npl < MAX_PL; j++) {
                    if (p + 48 > end) break;
                    rd_at(p);
                    if (!rd_tag("mhyp")) break;
                    uint32_t yhl = rd_le(4), ytot = rd_le(4), nmhod = rd_le(4), nmhip = rd_le(4);
                    int master = rd_byte();
                    rd_at(p + 42);
                    int podcast = rd_le(2);
                    if (yhl < 48 || ytot < yhl || p + (long)ytot > end) break;
                    long yend = p + ytot, q = p + yhl;
                    name[0] = 0;
                    for (uint32_t k = 0; k < nmhod && q + 24 <= yend; k++) {
                        rd_at(q);
                        if (!rd_tag("mhod")) break;
                        rd_le(4);
                        uint32_t mtot = rd_le(4), mtype = rd_le(4);
                        if (mtype == 1) itdb_string(q, name, sizeof name);
                        if (mtot < 24) break;
                        q += mtot;
                    }
                    int off = !master && !podcast && name[0] ? pl_add_name(name) : -1;
                    if (off >= 0) {
                        int size = 0;
                        long r = q;
                        for (uint32_t i = 0; i < nmhip; i++) {
                            uint32_t tid;
                            long span = mhip_span(r, yend, &tid);
                            if (span < 0) break;
                            if (track_of_tid(tid) >= 0) size++;
                            r += span;
                        }
                        pls[npl++] = (struct pl){ (uint16_t)off, pl_next_uid(), PK_ITUNES, q, yend, nmhip, size };
                    }
                    p = yend;
                    rb->yield();
                }
            }
            if (!stotal) break;
            pos += stotal;
        }
    }
    rb->close(fd);
}

static void itunes_songs(int p)
{
    plc_n = 0;
    int fd = rb->open(ITDB_FILE, O_RDONLY);
    if (fd < 0) return;
    rd_open(fd, 0, BIG);
    long r = pls[p].at;
    for (int i = 0; i < pls[p].listed; i++) {
        uint32_t tid;
        long span = mhip_span(r, pls[p].end, &tid);
        if (span < 0) break;
        int t = track_of_tid(tid);
        if (t >= 0 && plc_n < plc_cap) plc[plc_n++] = t;
        r += span;
    }
    rb->close(fd);
}

/* Yours: the folder's .m3u8 and .m3u files (if both are there by one name,
 * the .m3u8). A rewrite the iPod went off in the middle of is finished. */
static void file_playlists(const struct redir *gone, int ngone)
{
    static char name[MAX_PATH], a[MAX_PATH], b[MAX_PATH];
    const char *dir = pl_dir();
    int first = npl;
    for (int pass = 0; pass < 2; pass++) {
        DIR *d = rb->opendir(dir);
        if (!d) return;
        struct dirent *e;
        int fixes = 0;
        while ((e = rb->readdir(d)) != NULL) {
            struct dirinfo info = rb->dir_get_info(d, e);
            if (info.attribute & ATTR_DIRECTORY) continue;
            rb->strlcpy(name, (const char *)e->d_name, sizeof name);
            int len = rb->strlen(name), sl = sizeof NEW_SUFFIX - 1;
            if (pass == 0) {
                if (len > sl && !rb->strcasecmp(name + len - sl, NEW_SUFFIX)) fixes++;
                continue;
            }
            char *dot = rb->strrchr(name, '.');
            if (!dot || dot == name) continue;
            int kind = !rb->strcasecmp(dot, ".m3u8") ? PK_M3U8 : !rb->strcasecmp(dot, ".m3u") ? PK_M3U : -1;
            if (kind < 0) continue;
            *dot = 0;
            int same = pl_named(name, 1);
            if (same >= 0) {                          /* Foo.m3u and Foo.m3u8 */
                if (kind == PK_M3U8) pls[same].kind = PK_M3U8;
                continue;
            }
            if (npl >= MAX_PL) break;
            int off = pl_add_name(name);
            if (off < 0) break;
            pls[npl++] = (struct pl){ (uint16_t)off, pl_next_uid(), (uint8_t)kind, 0, 0, 0, 0 };
        }
        rb->closedir(d);
        if (pass == 0 && fixes) {
            /* finish rewrites: the new file stands if the old one's gone */
            d = rb->opendir(dir);
            while (d && (e = rb->readdir(d)) != NULL) {
                rb->strlcpy(name, (const char *)e->d_name, sizeof name);
                int len = rb->strlen(name), sl = sizeof NEW_SUFFIX - 1;
                if (len <= sl || rb->strcasecmp(name + len - sl, NEW_SUFFIX)) continue;
                rb->snprintf(a, sizeof a, "%s/%s", dir, name);
                rb->strlcpy(b, a, sizeof b);
                b[rb->strlen(b) - sl] = 0;
                if (rb->file_exists(b)) rb->remove(a); else rb->rename(a, b);
                TRACE("playlist recovered %s", b);
            }
            if (d) rb->closedir(d);
        }
    }
    /* how many of each one's songs are in the library; deleted ones go */
    for (int p = first; p < npl; p++) {
        PW.gone = gone; PW.ngone = ngone;
        if (!pl_pass(p, gone ? PW_CLEAN : PW_COUNT)) TRACE("playlist unreadable %s", pl_names + pls[p].name);
        pls[p].size = PW.songs;
        if (PW.changed) TRACE("playlist %s changed=%d", pl_names + pls[p].name, PW.changed);
    }
}

/* All of them, afresh: at the start, and after songs are deleted (pass
 * them, to take them out of yours as well) */
static void playlists_scan(const struct redir *gone, int ngone)
{
    npl = 0; pl_names_used = 0; plc_uid = 0;
    itunes_playlists();
    int it = npl;
    file_playlists(gone, ngone);
    pl_sort();
    TRACE("playlists itunes=%d own=%d", it, npl - it);
    (void)it;
}

int lib_playlists(void)           { return npl; }
const char *lib_playlist(int p)   { return p >= 0 && p < npl ? pl_names + pls[p].name : ""; }
int lib_playlist_own(int p)       { return p >= 0 && p < npl && pls[p].kind != PK_ITUNES; }
int lib_playlist_size(int p)      { return p >= 0 && p < npl ? pls[p].size : 0; }

const int *lib_playlist_songs(int p, int *n)
{
    static int none[1];
    *n = 0;
    if (p < 0 || p >= npl || !plc) return plc ? plc : none;
    if (plc_uid != pls[p].uid) {
        plc_uid = pls[p].uid;
        if (pls[p].kind == PK_ITUNES) itunes_songs(p);
        else if (!pl_pass(p, PW_LOAD)) plc_n = 0;
        if (plc_n == plc_cap && pls[p].size > plc_cap) orbit_hint("Long playlist: showing the first part");
        TRACE("playlist load %s n=%d", pl_names + pls[p].name, plc_n);
    }
    *n = plc_n;
    return plc;
}

/* ------------------------------------------------------------ genres and composers
 * Read from Rockbox's database when first asked for: its list of each, by
 * name, with the songs left untagged ("<Untagged>") last, as Unknown. A
 * genre's or composer's songs are the database's files filtered by it, by
 * album and number, in the playlist's buffer (it's one or the other). */
#define CAT_MAX 192
#define CAT_NAMES 3584
static struct cat {
    bool done, unknown;
    int n;
    int32_t seek[CAT_MAX + 1];            /* where each is in the database, for its filter */
    uint16_t name[CAT_MAX];
    char names[CAT_NAMES]; int used;
} cats[2];
static int cat_ck = -1;                    /* whose songs plc holds: kind + 2 * i */

static int cat_cmp_kind;
static int cat_cmp(int a, int b) { struct cat *c = &cats[cat_cmp_kind]; return cmpi(c->names + c->name[a], c->names + c->name[b]); }

static void cats_forget(void) { cats[0].done = cats[1].done = false; cat_ck = -1; }

static struct cat *cats_get(int kind)
{
    struct cat *c = &cats[kind & 1];
    if (c->done) return c;
    c->done = true; c->n = 0; c->unknown = false; c->used = 0;
    static struct tagcache_search tcs;
    static char buf[TAGCACHE_BUFSZ];
    static int32_t seek[CAT_MAX];
    static uint16_t name[CAT_MAX];
    if (!rb->tagcache_search(&tcs, kind ? tag_composer : tag_genre)) return c;
    while (tc_next(&tcs, buf, sizeof buf)) {
        if (untagged(buf)) { c->unknown = true; seek[CAT_MAX - 1] = tcs.result_seek; continue; }
        int len = rb->strlen(buf) + 1;
        if (c->n >= CAT_MAX - 1 || c->used + len > CAT_NAMES) break;
        rb->memcpy(c->names + c->used, buf, len);
        name[c->n] = (uint16_t)c->used; seek[c->n] = tcs.result_seek;
        c->used += len; c->n++;
    }
    rb->tagcache_search_finish(&tcs);
    int *order = (int *)lyr_text;                           /* free between songs' words */
    int n = MIN(c->n, (int)(sizeof lyr_text / sizeof(int)));
    cat_cmp_kind = kind & 1;
    for (int i = 0; i < n; i++) c->name[i] = name[i];
    sort_ids(n, cat_cmp, order);
    for (int i = 0; i < n; i++) { c->name[i] = name[order[i]]; c->seek[i] = seek[order[i]]; }
    lyr_track = -1;
    if (c->unknown) c->seek[c->n] = seek[CAT_MAX - 1];
    TRACE("cats kind=%d n=%d unknown=%d", kind & 1, c->n, c->unknown);
    return c;
}

int lib_cats(int kind) { struct cat *c = cats_get(kind); return c->n + c->unknown; }
const char *lib_cat(int kind, int i)
{
    struct cat *c = cats_get(kind);
    if (i >= 0 && i < c->n) return c->names + c->name[i];
    return i == c->n && c->unknown ? (kind ? "Unknown Composer" : "Unknown Genre") : "";
}

static uint32_t cat_key(int t) { return (uint32_t)trk[t].album << 16 | trk[t].no; }

const int *lib_cat_songs(int kind, int i, int *n)
{
    static int none[1];
    struct cat *c = cats_get(kind);
    *n = 0;
    if (!plc || i < 0 || i >= c->n + c->unknown) return plc ? plc : none;
    if (cat_ck == (kind & 1) + 2 * i && !plc_uid) { *n = plc_n; return plc; }
    static struct tagcache_search tcs;
    static char buf[TAGCACHE_BUFSZ];
    plc_uid = 0; plc_n = 0; cat_ck = (kind & 1) + 2 * i;
    if (rb->tagcache_search(&tcs, tag_filename)) {
        if (rb->tagcache_search_add_filter(&tcs, kind & 1 ? tag_composer : tag_genre, c->seek[i]))
            while (plc_n < plc_cap && tc_next(&tcs, buf, sizeof buf)) {
                int t = track_of_path(buf);
                if (t >= 0) plc[plc_n++] = t;
            }
        rb->tagcache_search_finish(&tcs);
    }
    for (int gap = plc_n / 2; gap > 0; gap /= 2)            /* by album, then disc and number */
        for (int k = gap; k < plc_n; k++)
            for (int j = k - gap; j >= 0 && cat_key(plc[j]) > cat_key(plc[j + gap]); j -= gap) {
                int x = plc[j]; plc[j] = plc[j + gap]; plc[j + gap] = x;
            }
    TRACE("cat songs kind=%d %s n=%d", kind & 1, lib_cat(kind, i), plc_n);
    *n = plc_n;
    return plc;
}

/* a name that can be a file's */
static bool pl_name_ok(const char *name)
{
    if (!*name || *name == '.') return false;
    for (const char *c = name; *c; c++) if (rb->strchr("/\\:*?\"<>|", *c)) return false;
    return true;
}

int lib_playlist_new(const char *name)
{
    static char path[MAX_PATH];
    if (!pl_name_ok(name)) { orbit_hint("That name can't be used"); return -1; }
    if (pl_named(name, -1) >= 0) { orbit_hint("There's one called that already"); return -1; }
    int off = npl < MAX_PL ? pl_add_name(name) : -1;
    if (off < 0) { orbit_hint("No room for more playlists"); return -1; }
    pls[npl] = (struct pl){ (uint16_t)off, pl_next_uid(), PK_M3U8, 0, 0, 0, 0 };
    pl_file(npl, path, sizeof path, "");
    int fd = -1;
    if (!rb->file_exists(path)) {
        rb->mkdir(pl_dir());
        fd = rb->open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    }
    if (fd < 0 || rb->write(fd, "#EXTM3U\n", 8) != 8) {
        if (fd >= 0) { rb->close(fd); rb->remove(path); }
        pl_names_used = off;
        orbit_hint(fd < 0 && rb->file_exists(path) ? "There's one called that already" : "Couldn't make the playlist");
        return -1;
    }
    rb->close(fd);
    int uid = pls[npl].uid;
    npl++;
    pl_sort();
    TRACE("playlist new %s", name);
    return pl_of_uid(uid);
}

int lib_playlist_add(int p, const int *ids, int n)
{
    static char path[MAX_PATH];
    if (!lib_playlist_own(p)) return -1;
    if (pls[p].kind == PK_M3U && !pl_pass(p, PW_CONVERT)) { orbit_hint("Couldn't change the playlist"); return -1; }
    pl_file(p, path, sizeof path, "");
    int fd = rb->open(path, O_RDWR);
    if (fd < 0) { orbit_hint("Couldn't change the playlist"); return -1; }
    /* after the last line, which may not have ended */
    char last = '\n';
    long size = rb->lseek(fd, 0, SEEK_END);
    if (size > 0) { rb->lseek(fd, size - 1, SEEK_SET); if (rb->read(fd, &last, 1) != 1) last = '\n'; }
    rb->lseek(fd, 0, SEEK_END);
    bool ok = last == '\n' || rb->write(fd, "\n", 1) == 1;
    int got = 0;
    bool cached = plc_uid == pls[p].uid;
    for (int i = 0; i < n && ok; i++) {
        int t = ids[i];
        if (t < 0 || t >= ntrk) continue;
        int w = pl_put_song(fd, t);
        if (w < 0) { ok = false; break; }
        if (!w) continue;
        if (cached && plc_n < plc_cap) plc[plc_n++] = t;
        got++;
        if ((i & 31) == 31) rb->yield();
    }
    path_done();
    rb->close(fd);
    pls[p].size += got;
    TRACE("playlist add %s n=%d ok=%d", pl_names + pls[p].name, got, ok);
    if (!ok && !got) { orbit_hint("Couldn't change the playlist"); return -1; }
    return got;
}

int lib_playlist_remove(int p, int i)
{
    if (!lib_playlist_own(p) || i < 0) return -1;
    PW.skip = i;
    if (!pl_pass(p, PW_REMOVE) || !PW.changed) { orbit_hint("Couldn't change the playlist"); return -1; }
    pls[p].size = PW.songs;
    if (plc_uid == pls[p].uid && i < plc_n) {
        rb->memmove(plc + i, plc + i + 1, (plc_n - i - 1) * sizeof *plc);
        plc_n--;
    }
    TRACE("playlist remove %s i=%d size=%d", pl_names + pls[p].name, i, (int)pls[p].size);
    return 0;
}

int lib_playlist_rename(int p, const char *name)
{
    static char from[MAX_PATH], to[MAX_PATH], via[MAX_PATH];
    if (!lib_playlist_own(p)) return -1;
    if (!pl_name_ok(name)) { orbit_hint("That name can't be used"); return -1; }
    int other = pl_named(name, -1);
    if (other >= 0 && other != p) { orbit_hint("There's one called that already"); return -1; }
    if (!rb->strcmp(name, pl_names + pls[p].name)) return p;
    int old = pls[p].name, len = rb->strlen(name) + 1;
    if (pl_names_used - (int)rb->strlen(pl_names + old) - 1 + len > PL_NAMES) { orbit_hint("No room for a longer name"); return -1; }
    pl_file(p, from, sizeof from, "");
    rb->snprintf(to, sizeof to, "%s/%s.%s", pl_dir(), name, pls[p].kind == PK_M3U ? "m3u" : "m3u8");
    bool ok;
    if (other == p) {                          /* only the capitals change: by way of another name */
        rb->snprintf(via, sizeof via, "%s" NEW_SUFFIX, from);
        ok = rb->rename(from, via) >= 0;
        if (ok && !(ok = rb->rename(via, to) >= 0)) rb->rename(via, from);
    } else
        ok = !rb->file_exists(to) && rb->rename(from, to) >= 0;
    if (!ok) { orbit_hint("Couldn't rename it"); return -1; }
    int uid = pls[p].uid;
    pl_drop_name(old);
    pls[p].name = (uint16_t)pl_add_name(name);
    pl_sort();
    TRACE("playlist rename %s", name);
    return pl_of_uid(uid);
}

int lib_playlist_delete(int p)
{
    static char path[MAX_PATH];
    if (!lib_playlist_own(p)) return -1;
    pl_file(p, path, sizeof path, "");
    if (rb->remove(path) < 0 && rb->file_exists(path)) { orbit_hint("Couldn't delete it"); return -1; }
    TRACE("playlist delete %s", pl_names + pls[p].name);
    if (plc_uid == pls[p].uid) plc_uid = 0;
    pl_drop_name(pls[p].name);
    rb->memmove(pls + p, pls + p + 1, (npl - p - 1) * sizeof *pls);
    npl--;
    return 0;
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

/* Holding ⏯ opens ORBIT's options, so while ORBIT runs it doesn't also
 * switch the iPod off (Switch Off is in the options). Rockbox 3.15 can't be
 * told: keep holding there and it switches off as it always has. */
#if !OLD_API
static bool sw_off_was = true;
#endif
static void hold_play_off(bool off)
{
#if !OLD_API
    if (off) { sw_off_was = rb->button_get_sw_poweroff_state(); rb->button_set_sw_poweroff_state(false); }
    else rb->button_set_sw_poweroff_state(sw_off_was);
#else
    (void)off;
#endif
}

/* ORBIT's mark on black, with msg under it, on the screen now */
static void show_splash(const char *msg)
{
    orbit_splash(msg);
    if (!fb_is_lcd) rb->lcd_bitmap((const fb_data *)fb, 0, 0, LCD_WIDTH, LCD_HEIGHT);
    rb->lcd_update();
    TRACE("splash %s", msg);
}

static void cleanup(void)
{
    if (film_on) plat_movie_close();
    if (bm_remembers(st_track) && current()) bm_save(st_track, current()->elapsed);
    if (sc_off) rb->sound_set(SOUND_VOLUME, VOLUME);
    spk_stop();
    TRACE("exit");
    trace_close();
    boost(false);
    path_done();
    wheel_events(true);
    hold_play_off(false);
    rb->lcd_clear_display();
    rb->lcd_update();
}

/* After USB (Rockbox shows its USB screen inside the event handler, until
 * the cable's out): come back, rather than leave the iPod in Rockbox's menu
 * (4.0 and later can ask for that; 3.15 goes back to Rockbox). */
static enum plugin_status usb_done(void)
{
    cleanup();
#if !OLD_API
    return rb->plugin_open(rb->plugin_get_current_filename(), "");
#else
    return PLUGIN_USB_CONNECTED;
#endif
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
     * code and statics come out of it first (302 KB, the largest of the three
     * builds: _plugin_end_addr in orbit.map; the packaging refuses a build
     * over DEVICE_USE). Test with what the iPod has, or a little less. */
#define DEVICE_USE (304 * 1024)
    if (size > PLUGIN_BUFFER_SIZE - DEVICE_USE) size = PLUGIN_BUFFER_SIZE - DEVICE_USE;
#endif
    pool_left = size;

    /* the screen: Rockbox's own frame buffer when it's the plain kind (it is
     * on the nano 2G), else a copy of ORBIT's own */
#if OLD_API
    fb = (uint16_t *)rb->lcd_framebuffer;
    fb_is_lcd = fb != NULL;
#else
    struct viewport *main_vp = *(rb->screens[SCREEN_MAIN]->current_viewport);
    fb = (uint16_t *)main_vp->buffer->fb_ptr;
    fb_is_lcd = fb && main_vp->buffer->stride == LCD_WIDTH;
#endif
    if (!fb_is_lcd) fb = take(LCD_WIDTH * LCD_HEIGHT * sizeof *fb);
    if (!fb) { rb->splash(HZ * 2, "ORBIT: not enough memory"); return PLUGIN_ERROR; }

    /* fixed needs first, then the library gets what's left */
    decode_size = 56 * 1024 + ART_BYTES;
    decode_buf = take(decode_size);
    for (int i = 0; i < ART_SLOTS; i++) { art_px[i] = take(ART_BYTES); art_al[i] = -1; }
    /* the two, one block, for other work while no cover's being decoded */
    scratch = decode_buf;
    scratch_size = decode_size;
    if (art_px[ART_SLOTS - 1] && (unsigned char *)art_px[0] == decode_buf + decode_size &&
        (unsigned char *)art_px[ART_SLOTS - 1] == decode_buf + decode_size + (ART_SLOTS - 1) * ART_BYTES)
        scratch_size += ART_SLOTS * ART_BYTES;
    maxart = MAX_ARTISTS; maxalb = ORBIT_MAX_ALBUMS;
    art_name = take(maxart * sizeof *art_name);
    alb = take(maxalb * sizeof *alb);
    art_state = take(maxalb);
    if (!decode_buf || !art_px[ART_SLOTS - 1] || !art_state) { rb->splash(HZ * 2, "ORBIT: not enough memory"); return PLUGIN_ERROR; }
    /* split the rest: per track a 16 B record, 2 B to find it by its file,
     * 4 B for its iTunes id, 4 B for its plays and stars, 4 B of queue (8 B on 3.15, where ORBIT keeps
     * the shuffled order too), and in the string space ~36 B of title and
     * 4 B for a playlist that lists it */
    maxtrk = MIN(ORBIT_MAX_TRACKS, (int)(pool_left / (OLD_API ? 75 : 71)));
    trk = take(maxtrk * sizeof *trk);
    by_path = take(maxtrk * sizeof *by_path);
    tid_of = take(maxtrk * sizeof *tid_of);
    it_idx = take(maxtrk * sizeof *it_idx);
    it_pr = take(maxtrk * sizeof *it_pr);
    it_fx = take(maxtrk);
    qbuf = take(maxtrk * sizeof(int));
#if OLD_API
    q_orig = qbuf;                         /* qbuf is free once the library is sorted */
    q_order = take(maxtrk * sizeof(int));
    if (!q_order) { rb->splash(HZ * 2, "ORBIT: not enough memory"); return PLUGIN_ERROR; }
#endif
    str_max = pool_left > 16 ? pool_left - 16 : 0;
    str = take(str_max);
    if (!trk || !by_path || !tid_of || !it_idx || !it_pr || !it_fx || !qbuf || !str) { rb->splash(HZ * 2, "ORBIT: not enough memory"); return PLUGIN_ERROR; }
    show_splash("");                            /* as ORBIT's Rockbox shows from power-on */
    trace_open();
    TRACE("start api=%d maxtrk=%d", PLUGIN_API_VERSION, maxtrk);
    rb->memset(art_state, 0, maxalb);
    itdb_recover();                        /* a delete the iPod went off in the middle of */
    hold_play_off(true);

    /* Right after power-on (ORBIT as the start screen) the database is still
     * being loaded in the background: wait for it. A search only opens once
     * the database is usable, on every Rockbox, so that's the test. (Not
     * tagcache_get_stat(): its layout changed in 2026 without the plugin API
     * version changing, so a plugin can't trust it.) With no database files
     * at all there's nothing to wait for. A search also fails while Rockbox
     * is writing a new database, which can take a while: after 20 s ORBIT
     * opens anyway and says why it's empty. MENU leaves at any point. */
    char dbfile[MAX_PATH];
#if OLD_API
    rb->strlcpy(dbfile, ROCKBOX_DIR "/database_idx.tcd", sizeof dbfile);
#else
    rb->snprintf(dbfile, sizeof dbfile, "%s/database_idx.tcd", (char *)rb->global_settings->tagcache_db_path);
#endif
    long t0 = *rb->current_tick;
    bool said = false, ready, have_db = true;
    for (;;) {
        static struct tagcache_search probe;
        ready = rb->tagcache_search(&probe, tag_filename);
        if (ready) { rb->tagcache_search_finish(&probe); break; }
        have_db = rb->file_exists(dbfile);
        if (!have_db || *rb->current_tick - t0 > 20 * HZ) break;
        if (!said && *rb->current_tick - t0 > HZ / 2) {
            show_splash("Opening your library…");
            said = true;
        }
        long b = rb->button_get_w_tmo(HZ / 5);
        if (b == BUTTON_MENU) {
            TRACE("db wait left");
            cleanup();
            return PLUGIN_OK;
        }
        if (rb->default_event_handler(b) == SYS_USB_CONNECTED) return usb_done();
    }
    TRACE("db ready=%d waited=%ld", ready, *rb->current_tick - t0);
    if (!ready && have_db)
        rb->splash(HZ * 4, "Rockbox is still preparing the music database. "
                           "Hold MENU to leave, and open ORBIT again in a minute.");
    else if (!ready)
        rb->splash(HZ * 4, "No music database yet. Hold MENU to leave, then Settings > "
                           "General Settings > Database > Initialize Now");
    else {
        if (!lib_cache_load(dbfile)) { build_library(); lib_cache_save(dbfile); }
        paths_index();
        ipod_scan();
        stats_scan();
        playlists_scan(NULL, 0);
    }
    /* what's left of the string space holds a playlist's songs */
    {
        size_t used = (str_used + 3) & ~3u;
        plc = (int *)(str + used);
        plc_cap = used < str_max ? (str_max - used) / sizeof *plc : 0;
        TRACE("playlist room=%d", plc_cap);
    }
    TRACE("lib tracks=%d albums=%d artists=%d truncated=%d", ntrk, nalb, nart, lib_truncated);
    /* stopped, with somewhere to carry on from: load that playlist now, as
     * Rockbox's Resume Playback would (3.15 can then match its saved queue) */
    if (ready && !(rb->audio_status() & AUDIO_STATUS_PLAY) && rb->global_status->resume_index >= 0)
        res_loaded = rb->playlist_resume() != -1;
#if OLD_API
    queue_load();
#endif
    if (ready) player_state();

    shuffle_on = rb->global_settings->playlist_shuffle;
    rb->srand(*rb->current_tick);
    TRACE("settings shuffle=%d repeat=%d volume=%d", shuffle_on, player_repeat(), player_volume());

    wheel_events(false);
    rb->lcd_set_viewport(NULL);
    /* ORBIT's own settings; the speaker's first, as orbit_init asks for it */
    bool have_prefs = prefs_read() && prefs.prefs;
    if (have_prefs) { spk_mode = (int)(prefs.prefs >> 12 & 3) % 3; sc_on = (prefs.prefs >> 14 & 1) != 0; }
    TRACE("eq now=%d speaker=%d", plat_eq(-1), spk_mode);
    orbit_init();
    if (have_prefs) orbit_set_prefs(prefs.prefs);
    orbit_hint(lib_truncated ? "Library too big: showing the first part" : "Hold MENU to leave Orbit");

    int prev_keys = 0, prev_hold = -1, last_wheel = -1;
    long menu_at = -1, active_at = *rb->current_tick, next = *rb->current_tick, stats_at = 0;
    for (;;) {
        long now = *rb->current_tick;

        long ev;
        while ((ev = rb->button_get(false)) != BUTTON_NONE) {
            if (ev == SYS_USB_CONNECTED || ev == SYS_POWEROFF) { spk_stop(); if (film_on) plat_movie_close(); }   /* the clicker's let go first */
            if (rb->default_event_handler(ev) == SYS_USB_CONNECTED) return usb_done();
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
        bool active = now - active_at < HZ * 2 || film_on;      /* a film: frames as they come */
        boost(now - active_at < HZ || film_on);

        orbit_frame(MS(now));
        spk_update();
        if (now - stats_at >= HZ / 10) { stats_at = now; stats_tick(); }
#ifdef SIMULATOR
        {   /* where the UI is, for the automated tests */
            static char last_where[96];
            const char *w = orbit_where();
            if (rb->strcmp(w, last_where)) { rb->strlcpy(last_where, w, sizeof last_where); TRACE("ui %s", w); }
            static int last_toast;
            const char *tm_;
            int tn = orbit_toast(&tm_);
            if (tn != last_toast) { last_toast = tn; TRACE("toast %s", tm_); }
        }
#endif
        if (orbit_drew() && rb->is_backlight_on(true)) {
            if (!fb_is_lcd) rb->lcd_bitmap((const fb_data *)fb, 0, 0, LCD_WIDTH, LCD_HEIGHT);
            rb->lcd_update();
        }

        if (!active || now - active_at > HZ / 5) art_work();

        next += film_on ? 1 : active ? 3 : (rb->is_backlight_on(true) ? 8 : 50);   /* a film: every 10 ms, each frame on time */
        now = *rb->current_tick;
        if (next > now) rb->sleep(next - now);
        else { next = now; rb->yield(); }
    }
    cleanup();
    return PLUGIN_OK;
}
