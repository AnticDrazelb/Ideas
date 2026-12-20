/* Smart playlists (smart.h): each a short ranked list, best first. */
#include "smart.h"
#include "lib.h"

#define CAP 100
typedef struct { int n, cap; int16_t id[CAP]; uint32_t key[CAP]; } rank_t;
static rank_t L[SMART_N];
static int snap[SMART_N][CAP], nsnap[SMART_N];
static const char *names[SMART_N] = { "Recently Added", "Most Played", "Recently Played", "Top Rated" };
static const int caps[SMART_N] = { 100, 25, 50, 100 };

const char *smart_name(int k) { return k >= 0 && k < SMART_N ? names[k] : ""; }

static void drop(rank_t *r, int t)
{
    for (int i = 0; i < r->n; i++)
        if (r->id[i] == t) {
            for (r->n--; i < r->n; i++) { r->id[i] = r->id[i + 1]; r->key[i] = r->key[i + 1]; }
            return;
        }
}

/* in after any with the same key: first come stays first */
static void put(rank_t *r, int t, uint32_t key)
{
    if (r->n == r->cap && key <= r->key[r->n - 1]) return;
    int i = r->n < r->cap ? r->n : r->n - 1;
    while (i > 0 && r->key[i - 1] < key) { r->id[i] = r->id[i - 1]; r->key[i] = r->key[i - 1]; i--; }
    r->id[i] = (int16_t)t; r->key[i] = key;
    if (r->n < r->cap) r->n++;
}

static uint32_t top_key(int stars, int plays) { return (uint32_t)stars << 24 | (uint32_t)(plays & 0xffffff); }

void smart_reset(void)
{
    for (int k = 0; k < SMART_N; k++) { L[k].n = 0; L[k].cap = caps[k]; nsnap[k] = 0; }
}

void smart_offer(int t, uint32_t added, uint32_t played, int plays, int stars)
{
    if (lib_track_book(t)) return;                          /* (audiobooks: not in these, as in iTunes) */
    if (added) put(&L[SM_ADDED], t, added);
    if (plays > 0) put(&L[SM_MOST], t, (uint32_t)plays);
    if (played) put(&L[SM_RECENT], t, played);
    if (stars >= 4) put(&L[SM_TOP], t, top_key(stars, plays));
}

void smart_played(int t, uint32_t when, int plays)
{
    if (lib_track_book(t)) return;
    drop(&L[SM_RECENT], t); put(&L[SM_RECENT], t, when);
    drop(&L[SM_MOST], t); put(&L[SM_MOST], t, (uint32_t)plays);
    for (int i = 0; i < L[SM_TOP].n; i++)
        if (L[SM_TOP].id[i] == t) { int s = (int)(L[SM_TOP].key[i] >> 24); drop(&L[SM_TOP], t); put(&L[SM_TOP], t, top_key(s, plays)); break; }
}

void smart_rated(int t, int stars, int plays)
{
    if (lib_track_book(t)) return;
    drop(&L[SM_TOP], t);
    if (stars >= 4) put(&L[SM_TOP], t, top_key(stars, plays));
}

void smart_renumber(const int *map)
{
    for (int k = 0; k < SMART_N; k++) {
        rank_t *r = &L[k];
        int j = 0;
        for (int i = 0; i < r->n; i++)
            if (map[r->id[i]] >= 0) { r->id[j] = (int16_t)map[r->id[i]]; r->key[j++] = r->key[i]; }
        r->n = j;
        smart_snap(k);
    }
}

void smart_snap(int k)
{
    if (k < 0 || k >= SMART_N) return;
    for (int i = 0; i < L[k].n; i++) snap[k][i] = L[k].id[i];
    nsnap[k] = L[k].n;
}

const int *smart_songs(int k, int *n)
{
    if (k < 0 || k >= SMART_N) { *n = 0; return snap[0]; }
    *n = nsnap[k];
    return snap[k];
}
