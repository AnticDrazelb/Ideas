/* Smart playlists: what ORBIT works out from how you listen, kept up to
 * date as you play and rate. The platform offers each song once as the
 * library loads (smart_reset() first), then tells of each play and rating.
 * Times are any clock that only goes forward (iTunes' seconds on the iPod). */
#ifndef ORBIT_SMART_H
#define ORBIT_SMART_H
#include <stdint.h>
enum { SM_ADDED, SM_MOST, SM_RECENT, SM_TOP, SMART_N };
const char *smart_name(int k);
void smart_reset(void);
void smart_offer(int t, uint32_t added, uint32_t played, int plays, int stars);
void smart_played(int t, uint32_t when, int plays);   /* plays: the count now */
void smart_rated(int t, int stars, int plays);
void smart_renumber(const int *map);                  /* map[old]: new id, or -1 gone */
/* a list as it was when last snapped: snap when its view is filled, so
 * what's on screen doesn't shift as songs play */
void smart_snap(int k);
const int *smart_songs(int k, int *n);
#endif
