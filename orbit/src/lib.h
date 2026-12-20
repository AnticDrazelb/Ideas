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
/* 1: an audiobook (as iTunes marks it), kept out of Shuffle and listed under
 * Audiobooks, its album the book */
int         lib_track_book(int t);

/* Playlists, in one list by name: those synced from iTunes (only iTunes
 * changes them), and your own, made on the iPod (files in /Playlists, which
 * syncing leaves alone). Ids are renumbered whenever one is made, renamed
 * or deleted, so the UI finds what it shows again by name. */
int         lib_playlists(void);
const char *lib_playlist(int p);
int         lib_playlist_own(int p);                 /* yours: it can be changed */
int         lib_playlist_size(int p);                /* how many songs it lists */
/* its songs that are in the library, in order: good until it, or the
 * library, changes, or another playlist's are asked for */
const int  *lib_playlist_songs(int p, int *n);
/* These return the playlist's id (new, or renumbered), how many songs went
 * in, or 0; -1 when it couldn't be done (the platform has said why). */
int         lib_playlist_new(const char *name);
int         lib_playlist_add(int p, const int *ids, int n);
int         lib_playlist_remove(int p, int i);       /* its i-th song, as lib_playlist_songs() lists them */
int         lib_playlist_rename(int p, const char *name);
int         lib_playlist_delete(int p);
/* A song's rating, 0..5 stars, or -1 where it can't be kept (iTunes
 * doesn't know the song). lib_rate() sets it, and returns the stars, or -1
 * when it couldn't (the platform has said why). Both keep the smart
 * playlists (smart.h) up to date, as does lib_played(), for a song heard
 * to the end (the platform may count plays itself instead). */
int         lib_track_stars(int t);
int         lib_rate(int t, int stars);
void        lib_played(int t);

/* Genres and composers, by name, with "Unknown" last; a genre's or
 * composer's songs, by album (good until another's are asked for) */
enum { CAT_GENRE, CAT_COMPOSER };
int         lib_cats(int kind);
const char *lib_cat(int kind, int i);
const int  *lib_cat_songs(int kind, int i, int *n);
#endif
