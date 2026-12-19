/* ORBIT's splash, as Rockbox's boot logo: runs the core's orbit_splash()
 * and writes the screen as a 24-bit BMP for Rockbox's bmp2rb. See
 * rockbox/boot/README.md.
 *
 *   cc -O2 -w -o build/mkboot tools/mkboot.c src/gfx.c src/fx.c src/art.c \
 *       src/player.c src/ui.c src/assets.c src/sim.c
 *   build/mkboot rockbox/boot/rockboxlogo.176x132x16.bmp */
#include <stdio.h>
#include <stdint.h>
#include "../src/gfx.h"
#include "../src/orbit.h"

int main(int argc, char **argv)
{
    if (argc != 2) { fprintf(stderr, "usage: mkboot out.bmp\n"); return 1; }
    orbit_init();
    orbit_splash("");
    FILE *f = fopen(argv[1], "wb");
    if (!f) { perror(argv[1]); return 1; }
    int row = LCD_W * 3, size = 54 + row * LCD_H;
    uint8_t h[54] = { 'B', 'M' };
    #define LE32(o, v) do { h[o] = (v) & 255; h[o + 1] = (v) >> 8 & 255; h[o + 2] = (v) >> 16 & 255; h[o + 3] = (v) >> 24 & 255; } while (0)
    LE32(2, size); LE32(10, 54); LE32(14, 40); LE32(18, LCD_W); LE32(22, LCD_H);
    h[26] = 1; h[28] = 24; LE32(34, row * LCD_H);
    fwrite(h, 1, 54, f);
    for (int y = LCD_H - 1; y >= 0; y--)
        for (int x = 0; x < LCD_W; x++) {
            uint32_t c = from565(fb[y * LCD_W + x]);
            uint8_t px[3] = { CB(c), CG(c), CR(c) };
            fwrite(px, 1, 3, f);
        }
    fclose(f);
    return 0;
}
