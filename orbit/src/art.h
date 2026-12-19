#ifndef ORBIT_ART_H
#define ORBIT_ART_H
#include <stdint.h>

void     art_draw(int al, int x, int y, int size, int r, int a);
/* Now Playing's backdrop: the cover blurred and darkened. It's made from a
 * small grid of colours, then drawn out (fade 0..256 from black) into out,
 * LCD_W x LCD_H, or with out 0 straight onto the screen (clipped, moved). */
#define ART_GRID (4 * 3 * 3)
void     art_backdrop_grid(int al, int16_t *grid);
void     art_backdrop_draw(const int16_t *grid, uint16_t *out, int fade);
uint32_t art_accent(int al, uint32_t fallback);
void     art_forget(void);                         /* album ids changed: drop cached art */
#endif
