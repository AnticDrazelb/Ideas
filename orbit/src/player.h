#ifndef ORBIT_PLAYER_H
#define ORBIT_PLAYER_H
#include <stdint.h>

enum { PL_REPEAT_OFF, PL_REPEAT_ALL, PL_REPEAT_ONE };

void     player_play(const int *ids, int n, int start);
void     player_toggle(void);
void     player_next(void);
void     player_prev(void);
void     player_seek(uint32_t ms);
void     player_tick(void);
void     player_set_shuffle(int on);
int      player_shuffle(void);
void     player_set_repeat(int mode);
int      player_repeat(void);
void     player_set_volume(int pct);
int      player_volume(void);
int      player_track(void);           /* -1 when nothing is loaded */
int      player_playing(void);
int      player_pos(void);
int      player_count(void);
uint32_t player_elapsed(void);
uint32_t player_length(void);
#endif
