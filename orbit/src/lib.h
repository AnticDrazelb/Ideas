/* The music library as the UI sees it: plain integer ids, no allocation.
 * The simulator serves a built-in fictional catalogue; on the iPod this sits
 * on Rockbox's tagcache. */
#ifndef ORBIT_LIB_H
#define ORBIT_LIB_H
#include <stdint.h>

#ifndef ART
#define ART 80              /* album art masters are ART x ART RGB565 (64 on the iPod) */
#endif

int         lib_artists(void);
const char *lib_artist(int a);
int         lib_artist_albums(int a, int *out, int max);

int         lib_albums(void);
const char *lib_album(int al);
int         lib_album_artist(int al);
int         lib_album_year(int al);
int         lib_album_tracks(int al, int *out, int max);
const uint16_t *lib_album_art(int al);       /* ART x ART, or 0 */

int         lib_tracks(void);
const char *lib_track(int t);
int         lib_track_album(int t);
int         lib_track_no(int t);
uint32_t    lib_track_ms(int t);
#endif
