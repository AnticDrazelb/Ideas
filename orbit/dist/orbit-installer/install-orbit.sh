#!/bin/sh
# Install ORBIT on an iPod nano (2nd generation) that already runs Rockbox.
#
#   sh install-orbit.sh              finds the iPod by itself
#   sh install-orbit.sh /Volumes/IPOD
#   sh install-orbit.sh --boot       also swap in ORBIT's start-up screen
#   sh install-orbit.sh --no-boot    leave the start-up screen alone
#   sh install-orbit.sh --undo-boot  put Rockbox's own start-up back
#
# Rockbox only runs plugins built for its exact version, so this reads the
# version off the plugins already on your iPod and copies the ORBIT build
# that matches. It changes nothing else, except (if you say yes) adding ORBIT
# to Rockbox's Shortcuts menu, and (if you say yes, and your Rockbox is one
# ORBIT has a start-up build for) putting ORBIT's start-up screen in place of
# the Rockbox logo.

here=$(cd "$(dirname "$0")" && pwd)

say()  { printf '%s\n' "$*"; }
die()  { printf '\n%s\n' "$*" >&2; exit 1; }

ipod=""
boot=$ORBIT_BOOT                        # y, n or undo (set it to skip the question)
for a in "$@"; do
    case "$a" in
    --boot)      boot=y ;;
    --no-boot)   boot=n ;;
    --undo-boot) boot=undo ;;
    -*)          die "Unknown option $a. Use --boot, --no-boot or --undo-boot." ;;
    *)           ipod=$a ;;
    esac
done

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

# Rockbox's start-up file (what the iPod's Rockbox bootloader loads), and the
# copy of the iPod's own one kept when ORBIT's is swapped in
core="$ipod/.rockbox/rockbox.ipod"
backup="$ipod/.rockbox/rockbox.ipod.orbit-backup"
if [ "$boot" = undo ]; then
    [ -f "$backup" ] || die "There's no .rockbox/rockbox.ipod.orbit-backup on the iPod, so there's
nothing to put back: its start-up screen is Rockbox's own."
    mv -f "$backup" "$core" || die "Couldn't put the backup back. Is the iPod read-only?"
    sync
    say "Start-up: Rockbox's own again (rockbox.ipod.orbit-backup put back)"
    say ""
    say "Done. Eject the iPod and unplug it."
    exit 0
fi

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
# films go in /Movies; database.ignore keeps their sound out of the music
if mkdir -p "$ipod/Movies" 2>/dev/null && { [ -f "$ipod/Movies/database.ignore" ] || : > "$ipod/Movies/database.ignore"; }; then
    say "Movies:   the Movies folder is ready for films (see film.html)"
fi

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

# ------------------------------------------------------------------ the start-up screen
# ORBIT's build of Rockbox is the same source as the iPod's, with ORBIT's
# picture in place of the Rockbox logo, so it only stands in for the exact
# versions listed next to it.
newcore="$(dirname "$build")/rockbox.ipod"
boot_fits() {
    [ -f "$newcore" ] && [ -n "$version" ] || return 1
    while IFS= read -r p; do
        p=$(printf '%s' "$p" | tr -d '\r')
        case "$p" in ''|'#'*) continue ;; esac
        case "$version" in $p) return 0 ;; esac
    done < "$(dirname "$build")/boot-versions.txt"
    return 1
}
# ORBIT's builds say so in their version ("4.0-orbit")
is_orbit_core() { LC_ALL=C grep -a -q -e '-orbit' "$1" 2>/dev/null; }

started=""
if [ "$boot" = n ]; then
    :
elif ! boot_fits; then
    say "Start-up: unchanged. ORBIT's start-up screen comes in builds of Rockbox"
    say "          3.15, 4.0 and the December 2026 development build exactly; this"
    say "          Rockbox is ${version:-an unknown version}. (orbit-rockbox-ipodnano2g.zip has it built in.)"
elif cmp -s "$newcore" "$core"; then
    say "Start-up: already ORBIT's"
    started=y
else
    answer=$boot
    if [ -z "$answer" ]; then
        say ""
        say "ORBIT can also show its own start-up screen in place of the Rockbox logo,"
        say "by swapping in its build of Rockbox $version (the same Rockbox, with"
        say "ORBIT's picture). The iPod's own start-up file is kept next to it, and"
        say "sh install-orbit.sh --undo-boot puts it back."
        printf 'Swap in ORBIT'"'"'s start-up screen? [Y/n] '
        read answer </dev/tty 2>/dev/null || answer=n
    fi
    case "$answer" in
    [Nn]*) say "Start-up: unchanged" ;;
    *)  # the new file goes in under another name first and is checked, so the
        # iPod never has half a start-up file
        rm -f "$core.orbit-new"
        cp "$newcore" "$core.orbit-new" && sync && cmp -s "$newcore" "$core.orbit-new" \
            || { rm -f "$core.orbit-new"; die "Couldn't copy the start-up file to the iPod (ORBIT itself is installed)."; }
        # keep the iPod's own (unless it's ORBIT's already and that's been kept)
        if [ -f "$core" ] && ! { is_orbit_core "$core" && [ -f "$backup" ]; }; then
            cp "$core" "$backup.tmp" && sync && cmp -s "$core" "$backup.tmp" && mv -f "$backup.tmp" "$backup" \
                || { rm -f "$core.orbit-new" "$backup.tmp"; die "Couldn't keep a copy of the iPod's start-up file, so it's unchanged."; }
        fi
        mv -f "$core.orbit-new" "$core" || die "Couldn't swap the start-up file in. Run this again."
        sync
        cmp -s "$newcore" "$core" || die "The start-up file on the iPod doesn't match. Run this again."
        say "Start-up: ORBIT's (Rockbox's own kept as .rockbox/rockbox.ipod.orbit-backup)"
        started=y ;;
    esac
fi

say ""
say "Done. Eject the iPod, unplug it, and open ORBIT from Shortcuts, or from"
say "Plugins > Applications > orbit. Hold MENU for a second to leave it."
if [ -n "$started" ]; then
    case "$version" in
    3.15*) say "Rockbox 3.15 can't open ORBIT by itself when it starts: open it from Shortcuts." ;;
    *)     say "To go straight from the Apple logo into ORBIT, turn on Settings > Open at"
           say "power-on inside ORBIT (once)." ;;
    esac
fi
