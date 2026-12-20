/* What the core asks of the platform underneath it. The simulator fakes all of
 * this with a clock; on the iPod each call maps onto Rockbox's playback engine
 * (see ../../orbit.md, "Getting it onto the iPod", and ../rockbox/orbit_rb.c). */
#ifndef ORBIT_PLAT_H
#define ORBIT_PLAT_H
#include <stdint.h>

void     plat_audio_start(int track);        /* play `track` from the top */
void     plat_audio_pause(int paused);
uint32_t plat_audio_elapsed(void);           /* ms */
void     plat_audio_seek(uint32_t ms);
int      plat_audio_ended(void);
void     plat_audio_volume(int pct);
void     plat_click(void);                   /* the wheel's detent tick */

/* the rest of the iPod, for ORBIT's options and settings */
int      plat_sleep(int minutes);            /* sleep timer: set (0 off), or -1 to ask;
                                                returns seconds until it stops the music, 0 if off */
void     plat_power_off(void);               /* switch the iPod off, keeping your place */
int      plat_autostart(int on);             /* open ORBIT at power-on: 1/0 to set, -1 to ask;
                                                returns whether it does, or -1 where it can't */
void     plat_save_prefs(uint32_t prefs);    /* ORBIT's own settings, to keep (orbit_prefs()) */

/* the sound */
int      plat_eq(int preset);                /* Rockbox's equaliser: one of ORBIT's presets (1..EQ_PRESETS,
                                                eqpresets.h) or off (0), or -1 to ask; returns which it
                                                is, or -1 if it's been set some other way */
int      plat_eq_live(void);                 /* 1: a change is heard at once; 0: from the next start */
enum { SPK_OFF, SPK_AUTO, SPK_ALWAYS };      /* music on the clicker: never, without headphones, always */
int      plat_speaker(int mode);             /* set, or -1 to ask; returns the mode, or -1 where there's
                                                no clicker to play it on */
int      plat_crossfade(int on);             /* songs fade into each other: 1/0 to set, -1 to ask;
                                                returns whether they do, or -1 where it can't */
int      plat_crossfade_live(void);           /* 1: a change is heard at once; 0: from the next start */
int      plat_soundcheck(int on);            /* every song at one volume (iTunes' Sound Check), likewise */
const char *plat_lyrics(int track);
/* films (src/movie.h): those on the iPod, by name. While one's open its
 * sound plays in the music's place, and closing it gives the music back
 * where it was. */
int      plat_movies(void);
const char *plat_movie_name(int i);
int      plat_movie_open(int i);             /* its picture's file: 0, or -1 */
void    *plat_movie_mem(int *size);          /* memory for its picture, lent while it's open */
void     plat_movie_start(uint32_t ms);      /* its sound, from there */
int32_t  plat_movie_ms(void);                /* where the sound is (ms); -1 not started yet, -2 it ended */
void     plat_movie_pause(int paused);
int      plat_movie_seek(uint32_t ms);           /* 0, or -1 where its sound can't be moved through */
void     plat_movie_close(void);
uint32_t plat_movie_saved(int i);            /* where you stopped watching (ms), 0 none */
void     plat_movie_save(int i, uint32_t ms);          /* the song's words (UTF-8, plain or LRC-timed), or 0 */
#endif
