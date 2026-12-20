#!/bin/sh
# Copy ORBIT into a Rockbox source tree as the plugin apps/plugins/orbit and
# register it, so a normal Rockbox build produces orbit.rock.
#   ./add-to-rockbox.sh /path/to/rockbox
# Run it again after changing ORBIT; it only refreshes the files.
set -e
here=$(cd "$(dirname "$0")" && pwd)
src="$here/../src"
rb=${1:?usage: $0 /path/to/rockbox-source}
dest="$rb/apps/plugins/orbit"
[ -f "$rb/apps/plugins/SUBDIRS" ] || { echo "not a Rockbox tree: $rb" >&2; exit 1; }

mkdir -p "$dest"
cp "$here/orbit_rb.c" "$here/SOURCES" "$here/orbit.make" "$dest/"
for f in ui.c fx.c fx.h gfx.c gfx.h art.c art.h assets.c assets.h font.h smart.c smart.h movie.c movie.h \
         orbit.h lib.h player.h plat.h eqpresets.h; do
    cp "$src/$f" "$dest/"
done

# only for players with the database and the nano 2G's 176x132 colour screen
grep -qx 'orbit' "$rb/apps/plugins/SUBDIRS" ||
    printf '\n#if defined(HAVE_TAGCACHE) && (LCD_WIDTH == 176) && (LCD_HEIGHT == 132) && (LCD_DEPTH == 16)\norbit\n#endif\n' \
        >> "$rb/apps/plugins/SUBDIRS"
grep -q '^orbit,' "$rb/apps/plugins/CATEGORIES" ||
    printf 'orbit,apps\n' >> "$rb/apps/plugins/CATEGORIES"
echo "ORBIT copied into $dest"
