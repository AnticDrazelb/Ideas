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
#endif
