/* The queue and transport state. Deliberately dumb: the platform owns the
 * actual decoding, this just decides what plays next. */
#include "player.h"
#include "plat.h"
#include "lib.h"

#define MAXQ 512

static int queue[MAXQ], order[MAXQ], qn, qpos = -1, playing, shuffle, repeat, volume = 60;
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
    qn = n > MAXQ ? MAXQ : n;
    for (int i = 0; i < qn; i++) queue[i] = ids[i];
    if (first < 0) { first = shuffle ? (int)(rnd() % (uint32_t)qn) : 0; }
    reorder(shuffle ? first : -1);
    start(shuffle ? 0 : first);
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
    if (repeat == PL_REPEAT_ONE) start(qpos);
    else if (qpos + 1 < qn || repeat == PL_REPEAT_ALL) player_next();
    else { playing = 0; qpos = -1; plat_audio_pause(1); }
}

void player_set_shuffle(int on)
{
    if (on == shuffle) return;
    int cur = qpos >= 0 ? order[qpos] : -1;
    shuffle = on;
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
