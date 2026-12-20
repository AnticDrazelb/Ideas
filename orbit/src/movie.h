/* ORBIT's films: the picture of a film converted for the iPod (film.html on
 * the Mac), decoded a frame at a time, in step with its soundtrack. The
 * soundtrack is a file of its own beside it, played as any song is.
 *
 * The file (all numbers little-endian):
 *   header, 64 bytes
 *     0  "ORBF"            4  version (1)        6  header size (64)
 *     8  width             10 height (multiples of 4, at most 176 x 132)
 *     12 frames a second, as rate / scale (u16, u16)
 *     16 frames (u32)      20 a keyframe every this many frames (u16), flags (u16)
 *     24 where the index is (u32): a u32 per frame, where that frame starts
 *     28 where the subtitles are (u32), 32 how many (u32)
 *     36 how long the film is, ms (u32)
 *     40 where the sound starts in the film, ms (signed: a delay, or less)
 *   then the frames, each: its size (u32; 0, the same picture again), then
 *     the kind of each 4x4 block, 2 bits apiece (the first block in the
 *     lowest bits), then each block's data in order:
 *       0 as it was     1 one colour (RGB565)
 *       2 two colours, and 16 bits: which pixels have the second
 *       3 four colours, and 32 bits: 2 per pixel, which of them
 *     A keyframe has no block "as it was", so a film can start from any.
 *   subtitles: 12 bytes each, by time: from, to (ms), where its words are
 *     (UTF-8, ended with a 0, at most 255 bytes, lines split by \n) */
#ifndef ORBIT_MOVIE_H
#define ORBIT_MOVIE_H
#include <stdint.h>

#define MV_MAX_W 176
#define MV_MAX_H 132

/* Read the film's header, with `mem` (`size` bytes) for its picture and a
 * frame's data. 0, or -1: not a film ORBIT can play, or not enough memory. */
int      mv_open(void *mem, int size);
int      mv_w(void);
int      mv_h(void);
uint32_t mv_len(void);                    /* ms */
int32_t  mv_delay(void);                  /* ms the sound starts into the film */
uint32_t mv_frame_at(uint32_t ms);
/* the picture at that frame (RGB565, mv_w() x mv_h()): 1 if it changed */
int      mv_show(uint32_t frame);
const uint16_t *mv_pixels(void);
/* the subtitle to show at `ms`, or 0 */
const char *mv_sub(uint32_t ms);

/* the platform's: read the open film's file */
int plat_movie_read(uint32_t off, void *buf, int len);
#endif
