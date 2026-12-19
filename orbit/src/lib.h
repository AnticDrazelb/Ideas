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

/* Delete songs for good: their files, and their places in the iTunes
 * database on the iPod (its list of songs and playlists). Returns how many
 * went; every id is renumbered then, so the UI finds what it shows again by
 * name. -1: nothing could be deleted (the platform has said why), and the
 * ids still stand. */
int         lib_delete(const int *ids, int n);
/* Of two copies of a song, the one to keep ranks higher: the one iTunes
 * knows about, then the better-quality file. */
int         lib_track_rank(int t);
#endif
