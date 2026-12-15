#ifndef ORBIT_FONT_H
#define ORBIT_FONT_H
#include <stdint.h>

/* One glyph: a 4-bit coverage mask positioned relative to the pen on the
 * baseline. `adv` is in 1/16 px so text keeps its designed spacing at sizes
 * where whole-pixel advances would visibly clump letters together. */
typedef struct {
    uint16_t cp;
    int8_t   x, y;      /* top-left of the mask relative to the pen */
    uint8_t  w, h;
    uint16_t adv;       /* 1/16 px */
    uint32_t off;       /* nibble-packed mask offset into font_t.bits */
} glyph_t;

typedef struct {
    const glyph_t *g;
    const unsigned char *bits;
    int n;
    int asc, desc;
} font_t;

#endif
