/* Counts the ARM instructions ORBIT spends per frame, by running the real core
 * (built for the ARM940T's instruction set) under qemu-arm with per-instruction
 * tracing. Each scenario is built twice — setup only, and setup + N measured
 * frames — and the difference is divided by N. See tools/bench.sh. */
#include <stdint.h>
#include "../src/orbit.h"

void sim_init(void);
void sim_frame(uint32_t now);
void sim_seek(uint32_t ms);

/* ARMv4T has no divide instruction; on the iPod these come from Rockbox's
 * libgcc. Plain shift-subtract here, so their cost is counted honestly. */
static uint32_t udiv(uint32_t n, uint32_t d, uint32_t *rem)
{
    uint32_t q = 0, r = 0;
    for (int i = 31; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1);
        if (r >= d) { r -= d; q |= 1u << i; }
    }
    *rem = r;
    return q;
}
uint32_t __aeabi_uidiv(uint32_t n, uint32_t d) { uint32_t r; return udiv(n, d, &r); }
uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d) { uint32_t r, q = udiv(n, d, &r); return ((uint64_t)r << 32) | q; }
int32_t __aeabi_idiv(int32_t n, int32_t d)
{
    uint32_t r, q = udiv(n < 0 ? -(uint32_t)n : (uint32_t)n, d < 0 ? -(uint32_t)d : (uint32_t)d, &r);
    return (n < 0) != (d < 0) ? -(int32_t)q : (int32_t)q;
}
uint64_t __aeabi_idivmod(int32_t n, int32_t d)
{
    uint32_t r, q = udiv(n < 0 ? -(uint32_t)n : (uint32_t)n, d < 0 ? -(uint32_t)d : (uint32_t)d, &r);
    int32_t qs = (n < 0) != (d < 0) ? -(int32_t)q : (int32_t)q, rs = n < 0 ? -(int32_t)r : (int32_t)r;
    return ((uint64_t)(uint32_t)rs << 32) | (uint32_t)qs;
}

#include <stddef.h>
void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void __aeabi_memclr(void *d, size_t n)  { memset(d, 0, n); }
void __aeabi_memclr4(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memclr8(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memset(void *d, size_t n, int c) { memset(d, c, n); }
void __aeabi_memcpy(void *d, const void *s, size_t n)  { memcpy(d, s, n); }
void __aeabi_memcpy4(void *d, const void *s, size_t n) { memcpy(d, s, n); }
void __aeabi_memcpy8(void *d, const void *s, size_t n) { memcpy(d, s, n); }

static uint32_t t;
static void frame(void) { t += 33; sim_frame(t); }          /* a 30 fps cadence */
static void frames(int n) { while (n-- > 0) frame(); }

#ifndef N
#define N 0
#endif

void bench_main(void)
{
    sim_init();
    frames(40);
    switch (SCEN) {
    case 0:                                  /* home, idle */
        for (int i = 0; i < N; i++) frame();
        break;
    case 1:                                  /* Songs, spinning fast */
        orbit_wheel_step(8); frames(20); orbit_button(BTN_SELECT, 1); orbit_button(BTN_SELECT, 0); frames(40);
        for (int i = 0; i < N; i++) { orbit_wheel_step(6); frame(); }
        break;
    case 2:                                  /* album carousel, moving */
        orbit_wheel_step(4); frames(20); orbit_button(BTN_SELECT, 1); orbit_button(BTN_SELECT, 0); frames(40);
        for (int i = 0; i < N; i++) { if (i % 4 == 0) orbit_wheel_step(4); frame(); }
        break;
    case 3:                                  /* Now Playing, steady */
        orbit_button(BTN_PLAY, 1); orbit_button(BTN_PLAY, 0); frames(80);
        for (int i = 0; i < N; i++) frame();
        break;
    case 4:                                  /* Now Playing, track change: new backdrop + crossfade */
        orbit_button(BTN_PLAY, 1); orbit_button(BTN_PLAY, 0); frames(80);
        orbit_button(BTN_NEXT, 1); orbit_button(BTN_NEXT, 0);
        for (int i = 0; i < N; i++) frame();
        break;
    case 5:                                  /* push transition: two screens at once */
        frames(10); orbit_button(BTN_SELECT, 1); orbit_button(BTN_SELECT, 0);
        for (int i = 0; i < N; i++) frame();
        break;
    }
}

__attribute__((naked, noreturn)) void _start(void)
{
    __asm__ volatile("bl bench_main\n\tmov r0, #0\n\tmov r7, #1\n\tsvc #0");
}
