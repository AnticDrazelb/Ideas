/* mkitdb: give a folder the iTunes database and artwork database that
 * iTunes would write when syncing a nano 2G, using libgpod (the library
 * gtkpod, Rhythmbox and others sync iPods with). For ORBIT's tests: it reads
 * the covers iTunes leaves in iPod_Control/Artwork.
 *
 *   mkitdb MOUNTPOINT LIST
 *
 * LIST has a line per song, tab-separated:
 *   path-on-the-iPod  title  artist  album-artist  album  track-no  ms  cover-image-or-"-"
 * The songs' files must already be in place under MOUNTPOINT.
 *
 * Build: cc mkitdb.c $(pkg-config --cflags --libs libgpod-1.0) -o mkitdb
 */
#include <gpod/itdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int main(int argc, char **argv)
{
    if (argc != 3) { fprintf(stderr, "usage: mkitdb MOUNTPOINT LIST\n"); return 2; }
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
        char *fld[8];
        int k = 0;
        for (char *p = strtok(line, "\t"); p && k < 8; p = strtok(NULL, "\t")) fld[k++] = p;
        if (k != 8) continue;
        Itdb_Track *t = itdb_track_new();
        t->title = g_strdup(fld[1]);
        t->artist = g_strdup(fld[2]);
        if (strcmp(fld[3], "-")) t->albumartist = g_strdup(fld[3]);
        t->album = g_strdup(fld[4]);
        t->track_nr = atoi(fld[5]);
        t->tracklen = atoi(fld[6]);
        t->filetype = g_strdup("AAC audio file");
        t->mediatype = ITDB_MEDIATYPE_AUDIO;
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
        n++;
    }
    fclose(f);
    if (!itdb_write(db, &err)) { fprintf(stderr, "write: %s\n", err ? err->message : "?"); return 1; }
    itdb_free(db);
    printf("iTunes database: %d songs, %d with covers\n", n, covers);
    return 0;
}
