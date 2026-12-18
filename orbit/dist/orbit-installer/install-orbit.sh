#!/bin/sh
# Install ORBIT on an iPod nano (2nd generation) that already runs Rockbox.
#
#   sh install-orbit.sh              finds the iPod by itself
#   sh install-orbit.sh /Volumes/IPOD
#
# Rockbox only runs plugins built for its exact version, so this reads the
# version off the plugins already on your iPod and copies the ORBIT build
# that matches. It changes nothing else, except (if you say yes) adding ORBIT
# to Rockbox's Shortcuts menu.

here=$(cd "$(dirname "$0")" && pwd)

say()  { printf '%s\n' "$*"; }
die()  { printf '\n%s\n' "$*" >&2; exit 1; }

# the 4 bytes after a .rock's "RocK" magic: target id, then plugin API version
# (both little-endian 16-bit)
rock_header() {
    set -- $(od -An -tu1 -j0 -N8 "$1" 2>/dev/null)
    [ $# -eq 8 ] || return 1
    # "RocK" is stored as the 32-bit number 0x526f634b, little-endian: K c o R
    [ "$1 $2 $3 $4" = "75 99 111 82" ] || return 1
    echo "$(( $5 + $6 * 256 )) $(( $7 + $8 * 256 ))"
}

# ------------------------------------------------------------------ the iPod
ipod="$1"
if [ -z "$ipod" ]; then
    found=""
    # where drives appear on macOS and Linux (ORBIT_VOLUMES overrides it)
    for d in ${ORBIT_VOLUMES:-/Volumes/* /media/*/* /media/* /run/media/*/* /mnt/*}; do
        [ -d "$d/.rockbox/rocks" ] && found="$found
$d"
    done
    found=$(printf '%s\n' "$found" | sed '/^$/d')
    n=$(printf '%s\n' "$found" | sed '/^$/d' | wc -l | tr -d ' ')
    if [ "$n" = 0 ]; then
        die "Couldn't find an iPod with Rockbox on it. Plug it in (it shows up as a drive
when Rockbox is running and you connect USB), then run this again, or give
its location:  sh install-orbit.sh /path/to/the/iPod"
    elif [ "$n" != 1 ]; then
        say "More than one Rockbox device is connected:"
        printf '%s\n' "$found" | sed 's/^/    /'
        die "Run this again with the one you want, e.g.:  sh install-orbit.sh \"$(printf '%s\n' "$found" | head -1)\""
    fi
    ipod="$found"
fi
[ -d "$ipod/.rockbox/rocks" ] || die "There's no Rockbox on $ipod (no .rockbox/rocks folder)."
say "iPod:     $ipod"

# ------------------------------------------------------------------ its Rockbox
info="$ipod/.rockbox/rockbox-info.txt"
version=$( [ -f "$info" ] && sed -n 's/^Version: *//p' "$info" | tr -d '\r' )
say "Rockbox:  ${version:-unknown version}"

# every plugin Rockbox installed says the same; take the most common answer
# (in case something stray was copied in by hand). The loop is a function
# because macOS's sh (bash 3.2) can't parse a case statement inside $( ).
plugin_headers() {
    for f in "$ipod"/.rockbox/rocks/*/*.rock; do
        case "$f" in */orbit.rock) continue ;; esac
        rock_header "$f"
    done
}
h=$(plugin_headers | sort | uniq -c | sort -rn | head -1 | sed 's/^ *[0-9]* //')
[ -n "$h" ] || die "Couldn't read the version of the plugins on the iPod."
target=${h% *}; api=${h#* }
if [ "$target" != 62 ]; then
    die "This Rockbox is for a different player (target $target). ORBIT is made for the
iPod nano 2nd generation (target 62) only."
fi
say "Plugins:  API $api"

# ------------------------------------------------------------------ the right build
build=""
for f in "$here"/rockbox-*/orbit.rock; do
    h=$(rock_header "$f") || continue
    [ "${h#* }" = "$api" ] && [ "${h% *}" = 62 ] && build="$f" && break
done
if [ -z "$build" ]; then
    die "None of the ORBIT builds here fits this Rockbox (plugin API $api).
They're for Rockbox 3.15, 4.0 and the development build of December 2026.
Either install Rockbox 4.0 with Rockbox Utility and run this again, or unzip
orbit-rockbox-ipodnano2g.zip onto the iPod (a full Rockbox with ORBIT built in)."
fi
say "Using:    $(basename "$(dirname "$build")")/orbit.rock"

# ------------------------------------------------------------------ copy it
dest="$ipod/.rockbox/rocks/apps/orbit.rock"
mkdir -p "$ipod/.rockbox/rocks/apps" || die "Couldn't write to the iPod."
cp "$build" "$dest" || die "Couldn't copy ORBIT to the iPod. Is it full, or read-only?"
sync
cmp -s "$build" "$dest" || die "The copy on the iPod doesn't match. Try again."
say "Copied:   .rockbox/rocks/apps/orbit.rock"

# ------------------------------------------------------------------ a shortcut
shortcuts="$ipod/.rockbox/shortcuts.txt"
if grep -q "rocks/apps/orbit.rock" "$shortcuts" 2>/dev/null; then
    say "Shortcut: already in Rockbox's Shortcuts menu"
else
    answer=$ORBIT_SHORTCUT              # (set it to skip the question)
    if [ -z "$answer" ]; then
        printf 'Add ORBIT to Rockbox'"'"'s Shortcuts menu? [Y/n] '
        read answer </dev/tty 2>/dev/null || answer=y
    fi
    case "$answer" in
    [Nn]*) ;;
    *)  # a blank line first in case the file doesn't end with one
        [ -s "$shortcuts" ] && [ -n "$(tail -c1 "$shortcuts")" ] && printf '\n' >> "$shortcuts"
        printf '[shortcut]\ntype: file\ndata: /.rockbox/rocks/apps/orbit.rock\nname: ORBIT\n' >> "$shortcuts" \
            || die "Couldn't write the shortcut (ORBIT itself is installed)."
        say "Shortcut: added (Rockbox main menu > Shortcuts > ORBIT)" ;;
    esac
fi

say ""
say "Done. Eject the iPod, unplug it, and open ORBIT from Shortcuts, or from"
say "Plugins > Applications > orbit. Hold MENU for a second to leave it."
