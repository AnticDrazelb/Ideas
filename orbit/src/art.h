#ifndef ORBIT_ART_H
#define ORBIT_ART_H
#include <stdint.h>

void     art_draw(int al, int x, int y, int size, int r, int a);
void     art_backdrop(int al, uint16_t *out);      /* LCD_W x LCD_H blurred, darkened */
uint32_t art_accent(int al, uint32_t fallback);
void     art_forget(void);                         /* album ids changed: drop cached art */
#endif
