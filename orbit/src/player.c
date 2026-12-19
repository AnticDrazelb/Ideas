/* The queue and transport state. Deliberately dumb: the platform owns the
 * actual decoding, this just decides what plays next. */
#include "player.h"
#include "plat.h"
#include "lib.h"

#define MAXQ 512

static int queue[MAXQ], order[MAXQ], qn, qpos = -1, playing, shuffle, repeat, volume = 60;
static int ins_end = -1;      /* just after the songs added last, while they're still to come */
static uint32_t rng = 0x9E3779B9u;

static uint32_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static void reorder(int keep_first)
{
    for (int i = 0; i < qn; i++) order[i] = i;
    if (!shuffle) return;
    /* Fisher-Yates, keeping the current song at the front so toggling
     * shuffle never interrupts what's playing. */
    int first = keep_first;
    if (first >= 0) { order[first] = 0; order[0] = first; }
    for (int i = qn - 1; i > (first >= 0 ? 1 : 0); i--) {
        int lo = first >= 0 ? 1 : 0;
        int j = lo + (int)(rnd() % (uint32_t)(i - lo + 1));
        int t = order[i]; order[i] = order[j]; order[j] = t;
    }
}

static void start(int pos)
{
    qpos = pos;
    plat_audio_start(queue[order[qpos]]);
    plat_audio_volume(volume);
    playing = 1;
}

void player_play(const int *ids, int n, int first)
{
    ins_end = -1;
    qn = n > MAXQ ? MAXQ : n;
    for (int i = 0; i < qn; i++) queue[i] = ids[i];
    if (first < 0) { first = shuffle ? (int)(rnd() % (uint32_t)qn) : 0; }
    reorder(shuffle ? first : -1);
    start(shuffle ? 0 : first);
}

/* As Rockbox inserts: Play Next right after the song that's playing; Up
 * Next after the songs added last, as long as they're still to come */
int player_insert(const int *ids, int n, int next)
{
    if (n <= 0) return 0;
    if (qpos < 0) { player_play(ids, n, 0); return qn; }
    if (n > MAXQ - qn) n = MAXQ - qn;
    int p = next || ins_end <= qpos || ins_end > qn ? qpos + 1 : ins_end;
    for (int i = qn - 1; i >= p; i--) order[i + n] = order[i];
    for (int i = 0; i < n; i++) { queue[qn + i] = ids[i]; order[p + i] = qn + i; }
    qn += n;
    ins_end = p + n;
    return n;
}

/* The library renumbered its songs (map: old id to new, -1 deleted): the
 * queue follows. A deleted song that's playing gives way to the next. */
void player_renumber(const int *map)
{
    static int qmap[MAXQ];
    int k = 0, m = 0, at = -1;
    for (int i = 0; i < qn; i++) {
        int t = map[queue[i]];
        qmap[i] = t >= 0 ? k : -1;
        if (t >= 0) queue[k++] = t;
    }
    int cur_gone = qpos >= 0 && qmap[order[qpos]] < 0;
    for (int p = 0; p < qn; p++) {
        if (p == qpos) at = m;
        if (qmap[order[p]] >= 0) order[m++] = qmap[order[p]];
    }
    qn = k; ins_end = -1;
    if (qpos < 0) return;
    if (!cur_gone) { qpos = at; return; }
    if (at < qn) { int was = playing; start(at); if (!was) { playing = 0; plat_audio_pause(1); } }
    else { playing = 0; qpos = -1; plat_audio_pause(1); }
}

/* Shuffle on for a fresh queue: no point reshuffling the old one first */
void player_play_shuffled(const int *ids, int n)
{
    shuffle = 1;
    player_play(ids, n, -1);
}

int player_track(void)   { return qpos >= 0 && qn ? queue[order[qpos]] : -1; }
int player_playing(void) { return playing && qpos >= 0; }
int player_pos(void)     { return qpos; }
int player_count(void)   { return qn; }
int player_shuffle(void) { return shuffle; }
int player_repeat(void)  { return repeat; }
int player_volume(void)  { return volume; }
uint32_t player_elapsed(void) { return qpos >= 0 ? plat_audio_elapsed() : 0; }
uint32_t player_length(void)  { return qpos >= 0 ? lib_track_ms(player_track()) : 0; }

void player_toggle(void)
{
    if (qpos < 0) return;
    playing = !playing;
    plat_audio_pause(!playing);
}

/* As Rockbox does it: skipping past the last song does nothing unless the
 * queue repeats; running off the end of it stops. */
void player_next(void)
{
    if (qpos < 0) return;
    if (qpos + 1 < qn) start(qpos + 1);
    else if (repeat == PL_REPEAT_ALL) start(0);
}

void player_prev(void)
{
    if (qpos < 0) return;
    if (plat_audio_elapsed() > 3000 || qpos == 0) { plat_audio_seek(0); return; }
    start(qpos - 1);
}

void player_seek(uint32_t ms) { if (qpos >= 0) plat_audio_seek(ms); }

void player_tick(void)
{
    if (!player_playing() || !plat_audio_ended()) return;
    lib_played(player_track());                 /* heard to the end */
    if (repeat == PL_REPEAT_ONE) start(qpos);
    else if (qpos + 1 < qn || repeat == PL_REPEAT_ALL) player_next();
    else { playing = 0; qpos = -1; plat_audio_pause(1); }
}

void player_set_shuffle(int on)
{
    if (on == shuffle) return;
    int cur = qpos >= 0 ? order[qpos] : -1;
    shuffle = on; ins_end = -1;
    reorder(on ? cur : -1);
    if (cur >= 0) qpos = on ? 0 : cur;
}

void player_set_repeat(int mode) { repeat = mode; }

/* one notch of the wheel: 4 % */
void player_volume_step(int notches)
{
    int v = volume + notches * 4;
    volume = v < 0 ? 0 : v > 100 ? 100 : v;
    plat_audio_volume(volume);
}

int player_state(void)  { return qpos < 0 ? PS_NONE : playing ? PS_PLAYING : PS_PAUSED; }
int player_resume(void) { return 0; }     /* the simulator forgets everything on reload */
const char *player_title(void)      { return player_track() >= 0 ? lib_track(player_track()) : ""; }
int player_album(void)              { return player_track() >= 0 ? lib_track_album(player_track()) : -1; }
const char *player_album_name(void) { return player_album() >= 0 ? lib_album(player_album()) : ""; }
const char *player_artist(void)     { return player_album() >= 0 ? lib_artist(lib_album_artist(player_album())) : ""; }

/* Up Next: what follows the playing song in the order it'll play */
int player_upnext_count(void) { return qpos >= 0 ? qn - qpos - 1 : 0; }

int player_upnext(int i, const char **name)
{
    if (name) *name = "";
    return i >= 0 && i < player_upnext_count() ? queue[order[qpos + 1 + i]] : -1;
}

void player_upnext_play(int i)
{
    if (i >= 0 && i < player_upnext_count()) start(qpos + 1 + i);
}

/* take the song at place p (in play order) out of the queue altogether */
static void drop_at(int p)
{
    int k = order[p];
    for (int i = p; i < qn - 1; i++) order[i] = order[i + 1];
    for (int i = k; i < qn - 1; i++) queue[i] = queue[i + 1];
    qn--;
    for (int i = 0; i < qn; i++) if (order[i] > k) order[i]--;
    if (ins_end > p) ins_end--;
}

int player_upnext_remove(int i)
{
    if (i < 0 || i >= player_upnext_count()) return -1;
    drop_at(qpos + 1 + i);
    return 0;
}

int player_upnext_clear(void)
{
    if (qpos < 0) return -1;
    while (qn > qpos + 1) drop_at(qn - 1);
    ins_end = -1;
    return 0;
}
