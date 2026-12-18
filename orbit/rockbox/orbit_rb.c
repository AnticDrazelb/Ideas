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
    while (tc_next(&tcs, buf, sizeof buf)) {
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
static char cur_path[MAX_PATH];
static int cur_track = -1;
static long resolved_at = -1;

static struct mp3entry *current(void)
{
    if (!(rb->audio_status() & AUDIO_STATUS_PLAY)) return NULL;
    return rb->audio_current_track();
}

#if OLD_API
static int *q_orig, *q_order, q_n;        /* library track ids */
static bool q_owned;                       /* Rockbox's playlist is q_order */
static void queue_save(void);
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
        sg->len = trk[t].ms;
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
        static struct mp3entry id3;
        int fd = rb->open(path, O_RDONLY);
        bool meta = fd >= 0 && rb->get_metadata(&id3, fd, path);
        if (fd >= 0) rb->close(fd);
        song_set(&res_song, meta ? &id3 : NULL, path, meta ? match_track(&id3) : -1);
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
    rb->sound_set(SOUND_VOLUME, v);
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
    rb->playlist_start(start, 0, 0);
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
#endif
    cur_path[0] = 0; resolved_at = -1;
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

void player_set_shuffle(int on)
{
    on = !!on;
    if (on == shuffle_on) return;
    shuffle_on = on;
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
    rb->playlist_start(start, elapsed, offset);
    if (paused) rb->audio_pause();
    queue_save();
#else
    apply_bool(&rb->global_settings->playlist_shuffle, on);
    rb->settings_save();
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

/* The wheel's tick comes from the nano's own clicker (a piezo), as with
 * Apple's firmware, not the headphones. Rockbox's keyclick_click() drives
 * the piezo when its "hardware keyclick" setting is on (off by default), so
 * that's switched on for just this call, with Rockbox's headphone click off.
 * Nothing in between yields, so nothing else sees the change. */
void plat_click(void)
{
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
        bool pic = !rb->memcmp(id, ver == 2 ? "PIC" : "APIC", idlen);
        if (ver == 4) {
            /* the size is of the bytes on disk */
            long after = R.left - fsize;
            R.left = fsize;
            if (pic && !(fl & 0x0c)) {                       /* not compressed or encrypted */
                R.unsync = (fl & 0x02) || all_unsync;
                R.last = 0;
                if (fl & 0x40) rd_byte();                    /* group id */
                if (fl & 0x01) rd_be(4);                     /* data length */
                if (id3_picture(4, BIG)) return true;     /* R.left bounds it */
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
                if (id3_picture(ver, n)) return true;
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

static bool flac_extract(int fd)
{
    rd_open(fd, 4, BIG);
    for (;;) {
        int h = rd_byte();
        if (h < 0) return false;
        long len = rd_be(3), start = R.taken;
        if ((h & 0x7f) == 6 && flac_picture(len)) return true;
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

static bool mp4_cover(int fd, long *pos)
{
    long end = rb->lseek(fd, 0, SEEK_END), n, moov, ilst = -1;
    if ((moov = mp4_atom(fd, 0, end, "moov", &n)) < 0) return false;
    long moov_end = moov + n, a, an;
    /* iTunes puts meta in udta; a few taggers put it straight in moov.
     * meta is a "full" atom: 4 bytes of version and flags first. */
    if ((a = mp4_atom(fd, moov, moov_end, "udta", &an)) >= 0 &&
        (a = mp4_atom(fd, a, a + an, "meta", &an)) >= 0)
        ilst = mp4_atom(fd, a + 4, a + an, "ilst", &n);
    if (ilst < 0 && (a = mp4_atom(fd, moov, moov_end, "meta", &an)) >= 0)
        ilst = mp4_atom(fd, a + 4, a + an, "ilst", &n);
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
    ipa = NULL; ipa_pictures = 0; ipu = NULL; n_ipu = 0;
    if (!nalb) return;
    int fd = rb->open(ITDB_FILE, O_RDONLY);
    if (fd < 0) return;
    /* room for the table: what the library left of the string space */
    size_t need = nalb * sizeof *ipa, used = (str_used + 3) & ~3u;
    if (used + need > str_max) { rb->close(fd); TRACE("ipod art no room"); return; }
    ipa = (struct ipa *)(str + used);
    str_used = used + need;
    rb->memset(ipa, 0, need);
    for (int al = 0; al < nalb; al++)
        ipa[al].key = fnv(str + alb[al].title, fnv(str + art_name[alb[al].artist], 2166136261u));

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
                    uint32_t thl = rd_le(4), ttotal = rd_le(4), nmhod = rd_le(4);
                    rd_at(p + 112);
                    uint32_t lo = rd_le(4), hi = rd_le(4);
                    rd_at(p + 124); int count = rd_le(2);
                    rd_at(p + 164); int has = rd_byte();
                    uint32_t link = 0;
                    if (thl >= 0x184) { rd_at(p + 352); link = rd_le(4); }
                    if (count > 0 || has == 1 || link) {
                        album[0] = artist[0] = aartist[0] = 0;
                        long q = p + thl, at_path = -1;
                        for (uint32_t k = 0; k < nmhod && q < p + (long)ttotal; k++) {
                            rd_at(q);
                            if (!rd_tag("mhod")) break;
                            rd_le(4); uint32_t mtotal = rd_le(4), mtype = rd_le(4);
                            if (mtype == 3) itdb_string(q, album, sizeof album);
                            else if (mtype == 4) itdb_string(q, artist, sizeof artist);
                            else if (mtype == 22) itdb_string(q, aartist, sizeof aartist);
                            else if (mtype == 2) at_path = q;
                            if (mtotal < 12) break;
                            q += mtotal;
                        }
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
                        if (!known && at_path >= 0 && str_used + sizeof *ipu <= str_max) {
                            itdb_string(at_path, fpath, sizeof fpath);
                            ipu[n_ipu++] = (struct ipu){ path_hash(fpath), link, lo, hi };
                            str_used += sizeof *ipu;
                        }
                    }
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
    TRACE("ipod art albums=%d pictures=%d by_path=%d", linked, ipa_pictures, n_ipu);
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
    static struct mp3entry id3;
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
    bool meta = mfd >= 0 && rb->get_metadata(&id3, mfd, path);
    if (mfd >= 0) rb->close(mfd);
    if (!meta) { TRACE("art album=%d src=nometadata size=0x0", al); return false; }
    struct bitmap bm = { .width = ART, .height = ART, .format = FORMAT_NATIVE, .data = decode_buf };
    int fmt = FORMAT_NATIVE | FORMAT_RESIZE | FORMAT_KEEP_ASPECT, r = -1;
    if (rb->search_albumart_files(&id3, ":", img, sizeof img)) {
        const char *ext = rb->strrchr(img, '.');
        if (ext && !rb->strcasecmp(ext, ".bmp")) r = rb->read_bmp_file(img, &bm, decode_size, fmt, NULL);
        else r = rb->read_jpeg_file(img, &bm, decode_size, fmt, NULL);
    }
    const char *how = r > 0 ? "folder" : "none";
    /* A JPEG inside the file, where Rockbox says it is. Plain ones decode
     * straight from the file on any Rockbox; ones stored unsynchronised or in
     * base64 need clip_jpeg_fd, which plugins get from API 287 on. */
    int aa = id3.albumart.type;
    bool plain = aa == AA_TYPE_JPG;
#if PLUGIN_API_VERSION >= 287
    bool wrapped = (aa & AA_CLEAR_FLAGS_MASK) == AA_TYPE_JPG;
#else
    bool wrapped = false;
#endif
    if (r <= 0 && id3.has_embedded_albumart && (plain || wrapped)) {
        int fd = rb->open(path, O_RDONLY);
        if (fd >= 0) {
            unsigned char m[2] = { 0, 0 };
            rb->lseek(fd, id3.albumart.pos, SEEK_SET);
            if (!plain || (rb->read(fd, m, 2) == 2 && m[0] == 0xff && m[1] == 0xd8)) {
                rb->lseek(fd, id3.albumart.pos, SEEK_SET);
                bm = (struct bitmap){ .width = ART, .height = ART, .format = FORMAT_NATIVE, .data = decode_buf };
#if PLUGIN_API_VERSION >= 287
                if (!plain)
                    r = rb->clip_jpeg_fd(fd, aa, id3.albumart.size, &bm, decode_size, fmt, NULL);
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
    TRACE("exit");
    trace_close();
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
    if (size > PLUGIN_BUFFER_SIZE - 244 * 1024) size = PLUGIN_BUFFER_SIZE - 244 * 1024;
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
    /* split the rest: per track a 16 B record, 4 B of queue (8 B on 3.15,
     * where ORBIT keeps the shuffled order too), ~36 B of title */
    maxtrk = MIN(ORBIT_MAX_TRACKS, (int)(pool_left / (OLD_API ? 60 : 56)));
    trk = take(maxtrk * sizeof *trk);
    qbuf = take(maxtrk * sizeof(int) + maxalb * sizeof(struct alb));
#if OLD_API
    q_orig = qbuf;                         /* qbuf is free once the library is sorted */
    q_order = take(maxtrk * sizeof(int));
    if (!q_order) { rb->splash(HZ * 2, "ORBIT: not enough memory"); return PLUGIN_ERROR; }
#endif
    str_max = pool_left > 16 ? pool_left - 16 : 0;
    str = take(str_max);
    if (!trk || !qbuf || !str) { rb->splash(HZ * 2, "ORBIT: not enough memory"); return PLUGIN_ERROR; }
    trace_open();
    TRACE("start api=%d maxtrk=%d", PLUGIN_API_VERSION, maxtrk);
    rb->memset(art_state, 0, maxalb);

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
            rb->splash(0, "Opening your library… Press MENU to leave.");
            said = true;
        }
        long b = rb->button_get_w_tmo(HZ / 5);
        if (b == BUTTON_MENU) {
            TRACE("db wait left");
            cleanup();
            return PLUGIN_OK;
        }
        if (rb->default_event_handler(b) == SYS_USB_CONNECTED) {
            cleanup();
            return PLUGIN_USB_CONNECTED;
        }
    }
    TRACE("db ready=%d waited=%ld", ready, *rb->current_tick - t0);
    if (!ready && have_db)
        rb->splash(HZ * 4, "Rockbox is still preparing the music database. "
                           "Hold MENU to leave, and open ORBIT again in a minute.");
    else if (!ready)
        rb->splash(HZ * 4, "No music database yet. Hold MENU to leave, then Settings > "
                           "General Settings > Database > Initialize Now");
    else {
        build_library();
        ipod_scan();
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
#ifdef SIMULATOR
        {   /* where the UI is, for the automated tests */
            static char last_where[96];
            const char *w = orbit_where();
            if (rb->strcmp(w, last_where)) { rb->strlcpy(last_where, w, sizeof last_where); TRACE("ui %s", w); }
        }
#endif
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
