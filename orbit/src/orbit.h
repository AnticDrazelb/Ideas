/* ORBIT — the public face of the core. A platform (the browser simulator, or
 * a Rockbox plugin on the real iPod) feeds input in, calls orbit_frame() as
 * often as it can, and copies `fb` to the LCD. That's the whole contract. */
#ifndef ORBIT_H
#define ORBIT_H
#include <stdint.h>

#define WHEEL_STEPS 96      /* absolute positions per revolution (Rockbox wheel_status()) */

enum { BTN_MENU = 1, BTN_PLAY = 2, BTN_PREV = 4, BTN_NEXT = 8, BTN_SELECT = 16, BTN_HOLD = 32 };

void     orbit_init(void);
void     orbit_wheel_touch(int pos);         /* 0..WHEEL_STEPS-1 while touched, -1 on lift */
void     orbit_wheel_step(int steps);        /* relative detents, for keys and scroll wheels */
void     orbit_button(int btn, int down);
void     orbit_set_clock(int h, int m);
void     orbit_set_battery(int pct, int charging);
void     orbit_frame(uint32_t now_ms);       /* update + render into fb */
int      orbit_drew(void);                   /* whether that changed fb (0: a film between its frames) */
uint32_t orbit_now(void);
void     orbit_art_ready(int album);         /* a cover finished loading: re-derive colours */
void     orbit_hint(const char *msg);        /* a toast from the platform */
const char *orbit_where(void);               /* "view|row|label|np", for tests */
int orbit_toast(const char **msg);          /* the last message and a count, for tests */
void orbit_splash(const char *msg);         /* ORBIT's mark on black, and msg under it */
uint32_t orbit_prefs(void);                  /* ORBIT's own settings, packed, to keep */
void     orbit_set_prefs(uint32_t prefs);    /* ... and to put back, after orbit_init() */

#endif
