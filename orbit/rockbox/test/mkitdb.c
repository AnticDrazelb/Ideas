/* mkitdb: give a folder the iTunes database and artwork database that
 * iTunes would write when syncing a nano 2G, using libgpod (the library
 * gtkpod, Rhythmbox and others sync iPods with). For ORBIT's tests: it reads
 * the covers iTunes leaves in iPod_Control/Artwork, and edits the database
 * when songs are deleted.
 *
 *   mkitdb MOUNTPOINT LIST      write the database
 *   mkitdb dump MOUNTPOINT      what libgpod reads there (Play Counts and
 *                               On-The-Go playlists included), one line each:
 *                                 T <tab> path <tab> title <tab> play count
 *                                 P <tab> name <tab> path <tab> path ...
 *                               (the master playlist's name starts with *)
 *   mkitdb rewrite DB DIR       read the database file DB alone and write it
 *                               again as DIR/iPod_Control/iTunes/iTunesDB, as
 *                               libgpod writes one (its indexes made afresh)
 *
 * LIST has a line per song, tab-separated:
 *   path-on-the-iPod  title  artist  album-artist  album  track-no  ms  cover-image-or-"-"  playlist-or-"-"
 * The songs' files must already be in place under MOUNTPOINT.
 *
 * Build: cc mkitdb.c $(pkg-config --cflags --libs libgpod-1.0) -o mkitdb
 */
#include <gpod/itdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int dump(const char *mount)
{
    GError *err = NULL;
    Itdb_iTunesDB *db = itdb_parse(mount, &err);
    if (!db) { fprintf(stderr, "parse: %s\n", err ? err->message : "?"); return 1; }
    for (GList *l = db->tracks; l; l = l->next) {
        Itdb_Track *t = l->data;
        printf("T\t%s\t%s\t%u\t%u\t%u\n", t->ipod_path, t->title ? t->title : "", t->playcount, t->rating,
               t->bookmark_time);
    }
    for (GList *l = db->playlists; l; l = l->next) {
        Itdb_Playlist *pl = l->data;
        printf("P\t%s%s", itdb_playlist_is_mpl(pl) ? "*" : "", pl->name);
        for (GList *m = pl->members; m; m = m->next) printf("\t%s", ((Itdb_Track *)m->data)->ipod_path);
        printf("\n");
    }
    itdb_free(db);
    return 0;
}

static int rewrite(const char *file, const char *dir)
{
    GError *err = NULL;
    Itdb_iTunesDB *db = itdb_parse_file(file, &err);
    if (!db) { fprintf(stderr, "parse: %s\n", err ? err->message : "?"); return 1; }
    char path[4096];
    snprintf(path, sizeof path, "%s/iPod_Control/iTunes/iTunesDB", dir);
    if (!itdb_write_file(db, path, &err)) { fprintf(stderr, "write: %s\n", err ? err->message : "?"); return 1; }
    itdb_free(db);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "dump")) return dump(argv[2]);
    if (argc == 4 && !strcmp(argv[1], "rewrite")) return rewrite(argv[2], argv[3]);
    if (argc != 3) { fprintf(stderr, "usage: mkitdb MOUNTPOINT LIST | dump MOUNTPOINT | rewrite DB DIR\n"); return 2; }
    GError *err = NULL;
    /* xA426: a 4 GB silver nano, second generation */
    if (!itdb_init_ipod(argv[1], "xA426", "ORBIT test", &err)) {
        fprintf(stderr, "init: %s\n", err ? err->message : "?");
        return 1;
    }
    Itdb_iTunesDB *db = itdb_parse(argv[1], &err);
    if (!db) { fprintf(stderr, "parse: %s\n", err ? err->message : "?"); return 1; }
    Itdb_Playlist *mpl = itdb_playlist_mpl(db);
    FILE *f = fopen(argv[2], "r");
    if (!f) { perror(argv[2]); return 1; }
    char line[4096];
    int n = 0, covers = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *fld[9];
        int k = 0;
        for (char *p = strtok(line, "\t"); p && k < 9; p = strtok(NULL, "\t")) fld[k++] = p;
        if (k != 9) continue;
        Itdb_Track *t = itdb_track_new();
        t->title = g_strdup(fld[1]);
        t->artist = g_strdup(fld[2]);
        if (strcmp(fld[3], "-")) t->albumartist = g_strdup(fld[3]);
        t->album = g_strdup(fld[4]);
        t->track_nr = atoi(fld[5]);
        t->tracklen = atoi(fld[6]);
        t->filetype = g_strdup("AAC audio file");
        t->mediatype = ITDB_MEDIATYPE_AUDIO;
        /* iTunes' Sound Check (1000 * 10^(-dB/10)) on two; one it remembers
         * your place in, with a place */
        if (!strcmp(fld[1], "Mooring")) t->soundcheck = 3981;          /* -6 dB */
        if (!strcmp(fld[1], "Barometer")) t->soundcheck = 251;         /* +6 dB */
        if (!strcmp(fld[1], "Pilot Boat")) { t->remember_playback_position = 1; t->bookmark_time = 4000; }
        if (!strcmp(fld[1], "Fence Line")) t->mediatype = ITDB_MEDIATYPE_AUDIOBOOK;     /* an audiobook */
        char full[4096];
        snprintf(full, sizeof full, "%s/%s", argv[1], fld[0]);
        struct stat st;
        if (stat(full, &st) == 0) t->size = st.st_size;
        /* iTunes' own form of the path: colons for slashes */
        char *ip = g_strdup(fld[0]);
        for (char *p = ip; *p; p++) if (*p == '/') *p = ':';
        t->ipod_path = g_strconcat(ip[0] == ':' ? "" : ":", ip, NULL);
        g_free(ip);
        itdb_track_add(db, t, -1);
        itdb_playlist_add_track(mpl, t, -1);
        if (strcmp(fld[7], "-")) {
            if (!itdb_track_set_thumbnails(t, fld[7])) { fprintf(stderr, "cover: %s\n", fld[7]); return 1; }
            covers++;
        }
        if (strcmp(fld[8], "-")) {                   /* one of the user's playlists */
            Itdb_Playlist *pl = itdb_playlist_by_name(db, fld[8]);
            if (!pl) { pl = itdb_playlist_new(fld[8], FALSE); itdb_playlist_add(db, pl, -1); }
            itdb_playlist_add_track(pl, t, -1);
        }
        n++;
    }
    fclose(f);
    if (!itdb_write(db, &err)) { fprintf(stderr, "write: %s\n", err ? err->message : "?"); return 1; }
    itdb_free(db);
    printf("iTunes database: %d songs, %d with covers\n", n, covers);
    return 0;
}
