/* Fixed-point helpers. The S5L8701's ARM940T has no FPU, so nothing in the
 * core touches a float: positions are 1/256 px, alphas are 0..256, angles are
 * 0..1023 per turn. */
#ifndef ORBIT_FX_H
#define ORBIT_FX_H
#include <stdint.h>

#define Q8(x)       ((int32_t)(x) << 8)
#define UNQ8(x)     (((x) + 128) >> 8)            /* round to whole px */
#define MIN(a, b)   ((a) < (b) ? (a) : (b))
#define MAX(a, b)   ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define ABS(a)      ((a) < 0 ? -(a) : (a))

/* a + (b - a) * t, t in 0..256 */
static inline int32_t lerp(int32_t a, int32_t b, int32_t t) { return a + (((b - a) * t) >> 8); }

/* Ease-out cubic on 0..256 */
static inline int32_t ease_out(int32_t t) {
    int32_t u = 256 - CLAMP(t, 0, 256);
    return 256 - ((u * u >> 8) * u >> 8);
}

/* sin over a 1024-step turn, result in -256..256 */
int32_t isin(int32_t a);
static inline int32_t icos(int32_t a) { return isin(a + 256); }

/* A damped spring, stepped at a fixed 4 ms so it behaves the same at 25 fps
 * on the device as at 60 fps in the simulator. */
typedef struct {
    int32_t x, v, target;   /* x, target: 1/256 units; v: 1/256 units per s */
    int16_t k, c;           /* stiffness (1/s^2), damping (1/s) */
} spring_t;

void spring_init(spring_t *s, int32_t x, int k, int c);
void spring_step(spring_t *s, int ms);
static inline void spring_snap(spring_t *s, int32_t x) { s->x = s->target = x; s->v = 0; }
static inline int  spring_rest(const spring_t *s) { return s->x == s->target && s->v == 0; }

/* Named feels, used everywhere so motion is consistent. */
#define SPR_SNAPPY  900, 56    /* selection, scrolling: ~critically damped */
#define SPR_PILL    700, 40    /* highlight glides with a hint of overshoot */
#define SPR_SHEET   320, 35    /* screen pushes, the now-playing sheet */
#define SPR_TOGGLE  600, 30    /* switches: visible bounce */

#endif
