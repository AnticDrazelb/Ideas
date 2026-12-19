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
#endif
