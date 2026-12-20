#!/bin/sh
# Tests for the installers in dist/orbit-installer, on made-up iPods in a
# temporary folder (nothing real is touched).
#
#   sh installer-test.sh          install-orbit.sh (run with sh)
#   sh installer-test.sh ps       install-orbit.ps1 (needs pwsh; PWSH=/path/to/pwsh)
#
# A made-up iPod has rockbox-info.txt, a few .rock files that are just the
# 8-byte header the installer reads (magic, target 62, plugin API), and a
# rockbox.ipod that says which it is.
here=$(cd "$(dirname "$0")" && pwd)
I=$(cd "$here/../../dist/orbit-installer" && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mode=${1:-sh}
fails=0; n=0
ok()  { n=$((n+1)); echo "  PASS  $1"; }
bad() { n=$((n+1)); fails=$((fails+1)); echo "  FAIL  $1"; [ -n "$2" ] && printf '%s\n' "$2" | sed 's/^/        | /'; }
check() { if eval "$2"; then ok "$1"; else bad "$1" "$out"; fi; }

if [ "$mode" = ps ]; then
    PWSH=${PWSH:-pwsh}
    inst() { ORBIT_SHORTCUT=${SC:-n} "$PWSH" -NoProfile -NonInteractive -File "$I/install-orbit.ps1" "$@" 2>&1; }
    BOOT=-Boot; NOBOOT=-NoBoot; UNDO=-UndoBoot; BOGUS=-Bogus; REFUSED="cannot be found"
else
    inst() { ORBIT_SHORTCUT=${SC:-n} sh "$I/install-orbit.sh" "$@" 2>&1; }
    BOOT=--boot; NOBOOT=--no-boot; UNDO=--undo-boot; BOGUS=--bogus; REFUSED="Unknown option"
fi

rock() {  # file api
    lo=$(printf '%03o' $(($2 % 256))); hi=$(printf '%03o' $(($2 / 256)))
    printf "\\113\\143\\157\\122\\076\\000\\$lo\\$hi" > "$1"
    printf 'the rest of a plugin\n' >> "$1"
}
mk() {  # name version api
    d="$T/$1/.rockbox"; rm -rf "$T/$1"
    mkdir -p "$d/rocks/apps" "$d/rocks/games" "$d/rocks/viewers"
    rock "$d/rocks/apps/stopwatch.rock" "$3"; rock "$d/rocks/games/chess.rock" "$3"
    rock "$d/rocks/viewers/text.rock" "$3"
    printf 'Target: ipodnano2g\nVersion: %s\n' "$2" > "$d/rockbox-info.txt"
    printf 'ORIGINAL %s core\n' "$2" > "$d/rockbox.ipod"
}
core()   { echo "$T/$1/.rockbox/rockbox.ipod"; }
backup() { echo "$T/$1/.rockbox/rockbox.ipod.orbit-backup"; }

echo "installer: $mode"

# ---------------------------------------------------------------- the plugin
mk a 4.0 273
out=$(SC=y inst $NOBOOT "$T/a")
check "4.0 (API 273): copies rockbox-4.0/orbit.rock" 'cmp -s "$I/rockbox-4.0/orbit.rock" "$T/a/.rockbox/rocks/apps/orbit.rock"'
check "and adds the shortcut" 'grep -q "data: /.rockbox/rocks/apps/orbit.rock" "$T/a/.rockbox/shortcuts.txt"'
check "and a Movies folder, its sound kept out of the music" '[ -f "$T/a/Movies/database.ignore" ]'
out=$(SC=y inst $NOBOOT "$T/a")
check "run again: the shortcut isn't added twice" '[ $(grep -c "rocks/apps/orbit.rock" "$T/a/.rockbox/shortcuts.txt") = 1 ]'
mk o 3.15 237
out=$(inst $NOBOOT "$T/o")
check "3.15 (API 237): copies rockbox-3.15/orbit.rock" 'cmp -s "$I/rockbox-3.15/orbit.rock" "$T/o/.rockbox/rocks/apps/orbit.rock"'
mk u 9.9 299
out=$(inst "$T/u")
check "an API it has no build for: refused, nothing copied" '! [ -e "$T/u/.rockbox/rocks/apps/orbit.rock" ] && echo "$out" | grep -q "None of the ORBIT builds"'
# (where drives appear: for install-orbit.sh, the drives; for the .ps1, a folder of them)
mkdir -p "$T/vols/Not an iPod" && cp -R "$T/o" "$T/vols/IPOD"
if [ "$mode" = ps ]; then vols="$T/vols"; else vols="$T/vols/*"; fi
out=$(ORBIT_VOLUMES=$vols inst $NOBOOT)
check "the iPod found by itself (among other drives)" '[ "$(echo "$out" | sed -n "s/^iPod: *//p")" = "$T/vols/IPOD" ]'


# ---------------------------------------------------------------- the start-up screen
mk a 4.0 273
out=$(ORBIT_BOOT=y inst "$T/a")
check "4.0, ORBIT_BOOT=y: ORBIT's 4.0 start-up file swapped in, the iPod's kept" \
    'cmp -s "$I/rockbox-4.0/rockbox.ipod" "$(core a)" && grep -q "^ORIGINAL 4.0" "$(backup a)" && ! ls "$T/a/.rockbox" | grep -q "orbit-new\|\.tmp"'
check "and it says to turn on Open at power-on" 'echo "$out" | grep -q "Open at"'
out=$(inst $BOOT "$T/a")
check "run again: already ORBIT's, the backup untouched" 'echo "$out" | grep -q "already ORBIT" && grep -q "^ORIGINAL 4.0" "$(backup a)"'
printf 'an older ORBIT build, 4.0-orbit\n' > "$(core a)"
out=$(inst $BOOT "$T/a")
check "an older ORBIT start-up file is replaced, the backup kept" 'cmp -s "$I/rockbox-4.0/rockbox.ipod" "$(core a)" && grep -q "^ORIGINAL 4.0" "$(backup a)"'
out=$(inst $UNDO "$T/a")
check "undo: the iPod's own is back, no backup left" 'grep -q "^ORIGINAL 4.0" "$(core a)" && ! [ -e "$(backup a)" ]'
out=$(inst $UNDO "$T/a"); rc=$?
check "undo with nothing to undo: says so" '[ $rc != 0 ] && echo "$out" | grep -q "nothing to put back"'
inst $BOOT "$T/a" >/dev/null; printf 'ORIGINAL 4.0 core, reinstalled\n' > "$(core a)"
out=$(inst $BOOT "$T/a")
check "Rockbox reinstalled since: the new one is what's kept" 'grep -q reinstalled "$(backup a)" && cmp -s "$I/rockbox-4.0/rockbox.ipod" "$(core a)"'
mk b ea6015e636M-261215 287
out=$(inst $BOOT "$T/b")
check "the development build (ea6015e636M-261215): swapped in" 'cmp -s "$I/rockbox-dev/rockbox.ipod" "$(core b)"'
mk c abcdef1234-261201 287
out=$(inst $BOOT "$T/c")
check "another daily build: plugin installed, start-up left alone" \
    'grep -q "^ORIGINAL" "$(core c)" && cmp -s "$I/rockbox-dev/orbit.rock" "$T/c/.rockbox/rocks/apps/orbit.rock" && echo "$out" | grep -q "Start-up: unchanged"'
mk d 3.15 237
out=$(inst "$T/d" </dev/null)
check "nobody to ask: start-up left alone" 'grep -q "^ORIGINAL" "$(core d)"'
out=$(inst $NOBOOT "$T/d")
check "told not to: nothing said about the start-up" '! echo "$out" | grep -q "Start-up"'
out=$(ORBIT_BOOT=y inst "$T/d")
check "3.15: swapped in, and says 3.15 can't open ORBIT by itself" \
    'cmp -s "$I/rockbox-3.15/rockbox.ipod" "$(core d)" && echo "$out" | grep -q "3.15 can.t open ORBIT"'
mk e 4.0 287
out=$(inst $BOOT "$T/e")
check "version and plugins disagree: start-up left alone" 'grep -q "^ORIGINAL" "$(core e)"'
mk f 4.0 273; printf 'Target: ipodnano2g\r\nVersion: 4.0\r\n' > "$T/f/.rockbox/rockbox-info.txt"
out=$(inst $BOOT "$T/f")
check "rockbox-info.txt with Windows line ends" 'cmp -s "$I/rockbox-4.0/rockbox.ipod" "$(core f)"'
mk g "" 273; sed -i.x '/^Version/d' "$T/g/.rockbox/rockbox-info.txt"
out=$(inst $BOOT "$T/g")
check "no version in rockbox-info.txt: start-up left alone" 'grep -q "^ORIGINAL" "$(core g)"'
out=$(inst $BOGUS "$T/f"); rc=$?
check "an unknown option is refused" '[ $rc != 0 ] && echo "$out" | grep -q "$REFUSED"'
for v in dev 4.0 3.15; do
    check "rockbox-$v/rockbox.ipod is an iPod nano 2G Rockbox build marked as ORBIT's" \
        '[ "$(od -An -c -j4 -N4 "$I/rockbox-$v/rockbox.ipod" | tr -d " ")" = nn2g ] && LC_ALL=C grep -a -q -e "-orbit" "$I/rockbox-$v/rockbox.ipod"'
done

echo "installer ($mode): $n checks, $fails failed"
[ $fails = 0 ]
