#ifndef ORBIT_PLAYER_H
#define ORBIT_PLAYER_H
#include <stdint.h>

enum { PL_REPEAT_OFF, PL_REPEAT_ALL, PL_REPEAT_ONE };

/* What there is to show in Now Playing: a song playing or paused, or none
 * playing but one to carry on with (where the music stopped, even before
 * the iPod was last switched off). */
enum { PS_NONE, PS_PLAYING, PS_PAUSED, PS_RESUME };

void     player_play(const int *ids, int n, int start);    /* start < 0: shuffle picks */
void     player_play_shuffled(const int *ids, int n);      /* turn shuffle on and play */
/* Add songs to the queue without interrupting it: next = 1 puts them right
 * after the song that's playing ("Play Next"), 0 after the songs added
 * before them, or after the playing one ("Add to Up Next"). With nothing
 * playing they simply play. Returns how many went in. */
int      player_insert(const int *ids, int n, int next);
int      player_resume(void);          /* carry on from PS_RESUME; 0 if there's nothing to */
void     player_toggle(void);
void     player_next(void);
void     player_prev(void);
void     player_seek(uint32_t ms);
void     player_tick(void);
void     player_set_shuffle(int on);
int      player_shuffle(void);
void     player_set_repeat(int mode);
int      player_repeat(void);
void     player_volume_step(int notches);   /* the wheel in Now Playing: + louder */
int      player_volume(void);          /* 0-100, for the volume bar */
int      player_state(void);
int      player_track(void);           /* the library's song, or -1 (none, or not in it) */
int      player_playing(void);
int      player_pos(void);              /* -1 when it can't be known */
int      player_count(void);
uint32_t player_elapsed(void);
uint32_t player_length(void);
/* the current song (or the one to resume), in the library or not */
const char *player_title(void);
const char *player_artist(void);
const char *player_album_name(void);
int      player_album(void);            /* its album in the library, for the cover; or -1 */

/* Up Next: the songs still to come after the one playing, in order */
int      player_upnext_count(void);     /* -1: it can't be known (a queue started outside ORBIT, on Rockbox 3.15) */
int      player_upnext(int i, const char **name);  /* the library's song; or -1, and *name says what it is */
void     player_upnext_play(int i);     /* skip ahead to it */
int      player_upnext_remove(int i);   /* 0, or -1 if it couldn't */
int      player_upnext_clear(void);
#endif
