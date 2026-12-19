#ifndef ORBIT_GFX_H
#define ORBIT_GFX_H
#include <stdint.h>
#include "font.h"

#define LCD_W 176
#define LCD_H 132

#ifdef ORBIT_FB_POINTER
extern uint16_t *fb;                /* the platform's own frame buffer (LCD_W wide), set before the first frame */
#else
extern uint16_t fb[LCD_W * LCD_H];
#endif

/* Colours travel as 0xRRGGBB and are packed to RGB565 at the last moment, so
 * anything that animates colour (the accent crossfade, the blurred backdrop)
 * interpolates in 8 bits per channel instead of banding in 5. */
#define RGB(r, g, b) ((uint32_t)(((r) << 16) | ((g) << 8) | (b)))
#define CR(c) (((c) >> 16) & 255)
#define CG(c) (((c) >> 8) & 255)
#define CB(c) ((c) & 255)

static inline uint16_t to565(uint32_t c) {
    return (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F));
}
static inline uint32_t from565(uint16_t p) {
    uint32_t r = (p >> 11) & 31, g = (p >> 5) & 63, b = p & 31;
    return RGB((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2));
}
uint32_t mix(uint32_t a, uint32_t b, int t);       /* t 0..256 */
uint16_t dither565(int r, int g, int b, int x, int y);

/* State: an origin (for sliding whole screens) and a clip rect. */
void gfx_reset(void);
void gfx_push(void);
void gfx_pop(void);
void gfx_translate(int dx, int dy);
void gfx_clip(int x, int y, int w, int h);
void gfx_fade_x(int x0, int x1, int w);   /* soft edges for marquee text */
/* where local row y lands: its pixels in the frame buffer (index by local
 * x), and the part of it, x0..x1, that isn't clipped; 0 if none of it */
uint16_t *gfx_row(int y, int *x0, int *x1);

void fill(int x, int y, int w, int h, uint32_t c);
void blend(int x, int y, int w, int h, uint32_t c, int a);     /* a 0..256 */
void vgrad(int x, int y, int w, int h, uint32_t top, uint32_t bot, int a);
void rrect(int x, int y, int w, int h, int r, uint32_t c, int a);
void shadow(int x, int y, int w, int h, int r, int a);
void image(const uint16_t *px, int w, int h, int x, int y, int r, int a);
void image_scaled(const uint16_t *px, int sw, int x, int y, int dw, int r, int a);

int  text(const font_t *f, int x, int y, const char *s, uint32_t c, int a);
int  text_w(const font_t *f, const char *s);
int  text_fit(const font_t *f, int x, int y, const char *s, int maxw, uint32_t c, int a);
void icon(int id, int x, int y, uint32_t c, int a);
int  icon_w(int id);
int  icon_h(int id);

#endif
