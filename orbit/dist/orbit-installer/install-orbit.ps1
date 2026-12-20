# Install ORBIT on an iPod nano (2nd generation) that already runs Rockbox.
#
#   install-orbit-windows.bat         (double-click it; it runs this)
#   powershell -ExecutionPolicy Bypass -File install-orbit.ps1 [E:\]
#   install-orbit-windows.bat -Boot       also swap in ORBIT's start-up screen
#   install-orbit-windows.bat -NoBoot     leave the start-up screen alone
#   install-orbit-windows.bat -UndoBoot   put Rockbox's own start-up back
#
# Rockbox only runs plugins built for its exact version, so this reads the
# version off the plugins already on your iPod and copies the ORBIT build
# that matches. It changes nothing else, except (if you say yes) adding ORBIT
# to Rockbox's Shortcuts menu, and (if you say yes, and your Rockbox is one
# ORBIT has a start-up build for) putting ORBIT's start-up screen in place of
# the Rockbox logo. Works in Windows PowerShell 5.1 and in 7.

[CmdletBinding()]
param([string]$IPod, [switch]$Boot, [switch]$NoBoot, [switch]$UndoBoot)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

function Fail([string]$msg) {
    Write-Host ""
    Write-Host $msg -ForegroundColor Yellow
    exit 1
}

# The 8 bytes at the start of a .rock: "RocK" (as the little-endian number
# 0x526f634b), the target id and the plugin API version (16-bit each).
function Read-RockHeader([string]$path) {
    try {
        $fs = [System.IO.File]::OpenRead($path)
        try {
            $b = New-Object byte[] 8
            if ($fs.Read($b, 0, 8) -ne 8) { return $null }
        } finally { $fs.Close() }
    } catch { return $null }
    if ($b[0] -ne 75 -or $b[1] -ne 99 -or $b[2] -ne 111 -or $b[3] -ne 82) { return $null }
    return [pscustomobject]@{ Target = $b[4] + 256 * $b[5]; Api = $b[6] + 256 * $b[7] }
}

function Rocks([string]$root) { Join-Path (Join-Path $root '.rockbox') 'rocks' }

# put $from in $to's place (both on the iPod)
function Replace-File([string]$from, [string]$to) {
    if (Test-Path -LiteralPath $to) { Remove-Item -LiteralPath $to -Force }
    Move-Item -LiteralPath $from -Destination $to
}

$bootMode = $env:ORBIT_BOOT                      # y, n or undo (set it to skip the question)
if ($Boot) { $bootMode = 'y' } elseif ($NoBoot) { $bootMode = 'n' } elseif ($UndoBoot) { $bootMode = 'undo' }

# ------------------------------------------------------------------ the iPod
if (-not $IPod) {
    # every drive letter (ORBIT_VOLUMES: a folder of test drives instead)
    if ($env:ORBIT_VOLUMES) { $roots = Get-ChildItem -Directory $env:ORBIT_VOLUMES | ForEach-Object { $_.FullName } }
    else { $roots = Get-PSDrive -PSProvider FileSystem | ForEach-Object { $_.Root } }
    $found = @($roots | Where-Object { Test-Path -LiteralPath (Rocks $_) })
    if ($found.Count -eq 0) {
        Fail ("Couldn't find an iPod with Rockbox on it. Plug it in (it shows up as a drive`n" +
              "when Rockbox is running and you connect USB), then run this again, or give`n" +
              "its drive:  install-orbit-windows.bat E:\")
    }
    if ($found.Count -gt 1) {
        Write-Host "More than one Rockbox device is connected:"
        $found | ForEach-Object { Write-Host "    $_" }
        Fail "Run this again with the one you want, e.g.:  install-orbit-windows.bat $($found[0])"
    }
    $IPod = $found[0]
}
if (-not (Test-Path -LiteralPath (Rocks $IPod))) { Fail "There's no Rockbox on $IPod (no .rockbox\rocks folder)." }
Write-Host "iPod:     $IPod"

# Rockbox's start-up file (what the iPod's Rockbox bootloader loads), and the
# copy of the iPod's own one kept when ORBIT's is swapped in
$core = Join-Path (Join-Path $IPod '.rockbox') 'rockbox.ipod'
$backup = "$core.orbit-backup"
if ($bootMode -eq 'undo') {
    if (-not (Test-Path -LiteralPath $backup)) {
        Fail ("There's no .rockbox\rockbox.ipod.orbit-backup on the iPod, so there's`n" +
              "nothing to put back: its start-up screen is Rockbox's own.")
    }
    try { Replace-File $backup $core } catch { Fail "Couldn't put the backup back. Is the iPod read-only?" }
    Write-Host "Start-up: Rockbox's own again (rockbox.ipod.orbit-backup put back)"
    Write-Host ""
    Write-Host "Done. Eject the iPod (right-click it in File Explorer > Eject) and unplug it."
    exit 0
}

# ------------------------------------------------------------------ its Rockbox
$version = ''
$info = Join-Path (Join-Path $IPod '.rockbox') 'rockbox-info.txt'
if (Test-Path -LiteralPath $info) {
    $line = Get-Content -LiteralPath $info | Where-Object { $_ -match '^Version:\s*(.*)$' } | Select-Object -First 1
    if ($line) { $version = ($line -replace '^Version:\s*', '').Trim() }
}
Write-Host "Rockbox:  $(if ($version) { $version } else { 'unknown version' })"

# every plugin Rockbox installed says the same; take the most common answer
# (in case something stray was copied in by hand)
$headers = Get-ChildItem -LiteralPath (Rocks $IPod) -Directory | ForEach-Object {
    Get-ChildItem -LiteralPath $_.FullName -Filter '*.rock' -File } |
    Where-Object { $_.Name -ne 'orbit.rock' } |
    ForEach-Object { Read-RockHeader $_.FullName } | Where-Object { $_ }
$top = $headers | Group-Object { "$($_.Target) $($_.Api)" } | Sort-Object Count -Descending | Select-Object -First 1
if (-not $top) { Fail "Couldn't read the version of the plugins on the iPod." }
$target, $api = $top.Name -split ' '
if ($target -ne '62') {
    Fail ("This Rockbox is for a different player (target $target). ORBIT is made for the`n" +
          "iPod nano 2nd generation (target 62) only.")
}
Write-Host "Plugins:  API $api"

# ------------------------------------------------------------------ the right build
$build = Get-ChildItem -LiteralPath $here -Directory -Filter 'rockbox-*' |
    ForEach-Object { Join-Path $_.FullName 'orbit.rock' } |
    Where-Object { (Test-Path -LiteralPath $_) -and ($h = Read-RockHeader $_) -and $h.Target -eq 62 -and "$($h.Api)" -eq $api } |
    Select-Object -First 1
if (-not $build) {
    Fail ("None of the ORBIT builds here fits this Rockbox (plugin API $api).`n" +
          "They're for Rockbox 3.15, 4.0 and the development build of December 2026.`n" +
          "Either install Rockbox 4.0 with Rockbox Utility and run this again, or unzip`n" +
          "orbit-rockbox-ipodnano2g.zip onto the iPod (a full Rockbox with ORBIT built in).")
}
Write-Host "Using:    $(Split-Path -Leaf (Split-Path -Parent $build))/orbit.rock"

# ------------------------------------------------------------------ copy it
$apps = Join-Path (Rocks $IPod) 'apps'
$dest = Join-Path $apps 'orbit.rock'
try {
    New-Item -ItemType Directory -Force -Path $apps | Out-Null
    Copy-Item -LiteralPath $build -Destination $dest -Force
} catch { Fail "Couldn't copy ORBIT to the iPod. Is it full, or read-only?" }
if ((Get-FileHash -LiteralPath $build).Hash -ne (Get-FileHash -LiteralPath $dest).Hash) {
    Fail "The copy on the iPod doesn't match. Try again."
}
Write-Host "Copied:   .rockbox\rocks\apps\orbit.rock"
# films go in \Movies; database.ignore keeps their sound out of the music
try {
    $movies = Join-Path $ipod 'Movies'
    New-Item -ItemType Directory -Force -Path $movies | Out-Null
    $ign = Join-Path $movies 'database.ignore'
    if (-not (Test-Path -LiteralPath $ign)) { New-Item -ItemType File -Path $ign | Out-Null }
    Write-Host "Movies:   the Movies folder is ready for films (see film.html)"
} catch { }

# ------------------------------------------------------------------ a shortcut
$shortcuts = Join-Path (Join-Path $IPod '.rockbox') 'shortcuts.txt'
$have = (Test-Path -LiteralPath $shortcuts) -and
        (Select-String -LiteralPath $shortcuts -SimpleMatch 'rocks/apps/orbit.rock' -Quiet)
if ($have) {
    Write-Host "Shortcut: already in Rockbox's Shortcuts menu"
} else {
    $answer = $env:ORBIT_SHORTCUT                # (set it to skip the question)
    if (-not $answer) { $answer = Read-Host "Add ORBIT to Rockbox's Shortcuts menu? [Y/n]" }
    if ($answer -notmatch '^[Nn]') {
        # plain UTF-8 and Unix line ends, as Rockbox writes it
        $text = "[shortcut]`ntype: file`ndata: /.rockbox/rocks/apps/orbit.rock`nname: ORBIT`n"
        if (Test-Path -LiteralPath $shortcuts) {
            $bytes = [System.IO.File]::ReadAllBytes($shortcuts)
            if ($bytes.Length -gt 0 -and $bytes[$bytes.Length - 1] -ne 10) { $text = "`n" + $text }
        }
        try {
            [System.IO.File]::AppendAllText($shortcuts, $text, (New-Object System.Text.UTF8Encoding $false))
            Write-Host "Shortcut: added (Rockbox main menu > Shortcuts > ORBIT)"
        } catch { Fail "Couldn't write the shortcut (ORBIT itself is installed)." }
    }
}

# ------------------------------------------------------------------ the start-up screen
# ORBIT's build of Rockbox is the same source as the iPod's, with ORBIT's
# picture in place of the Rockbox logo, so it only stands in for the exact
# versions listed next to it.
$dir = Split-Path -Parent $build
$newcore = Join-Path $dir 'rockbox.ipod'
$fits = $false
if ($version -and (Test-Path -LiteralPath $newcore)) {
    foreach ($p in Get-Content -LiteralPath (Join-Path $dir 'boot-versions.txt')) {
        $p = $p.Trim()
        if ($p -and -not $p.StartsWith('#') -and $version -like $p) { $fits = $true; break }
    }
}
function Same-File([string]$a, [string]$b) {
    (Test-Path -LiteralPath $a) -and (Test-Path -LiteralPath $b) -and
    (Get-FileHash -LiteralPath $a).Hash -eq (Get-FileHash -LiteralPath $b).Hash
}
# ORBIT's builds say so in their version ("4.0-orbit")
function Is-OrbitCore([string]$path) {
    [System.Text.Encoding]::GetEncoding(28591).GetString([System.IO.File]::ReadAllBytes($path)).Contains('-orbit')
}

$started = $false
if ($bootMode -match '^[Nn]') {
} elseif (-not $fits) {
    Write-Host "Start-up: unchanged. ORBIT's start-up screen comes in builds of Rockbox"
    Write-Host "          3.15, 4.0 and the December 2026 development build exactly; this"
    Write-Host "          Rockbox is $(if ($version) { $version } else { 'an unknown version' }). (orbit-rockbox-ipodnano2g.zip has it built in.)"
} elseif (Same-File $newcore $core) {
    Write-Host "Start-up: already ORBIT's"
    $started = $true
} else {
    $answer = $bootMode
    if (-not $answer) {
        Write-Host ""
        Write-Host "ORBIT can also show its own start-up screen in place of the Rockbox logo,"
        Write-Host "by swapping in its build of Rockbox $version (the same Rockbox, with"
        Write-Host "ORBIT's picture). The iPod's own start-up file is kept next to it, and"
        Write-Host "install-orbit-windows.bat -UndoBoot puts it back."
        try { $answer = Read-Host "Swap in ORBIT's start-up screen? [Y/n]" } catch { $answer = 'n' }   # (no one to ask)
    }
    if ($answer -match '^[Nn]') {
        Write-Host "Start-up: unchanged"
    } else {
        # the new file goes in under another name first and is checked, so the
        # iPod never has half a start-up file
        $new = "$core.orbit-new"
        try { Copy-Item -LiteralPath $newcore -Destination $new -Force } catch { }
        if (-not (Same-File $newcore $new)) {
            Remove-Item -LiteralPath $new -Force -ErrorAction SilentlyContinue
            Fail "Couldn't copy the start-up file to the iPod (ORBIT itself is installed)."
        }
        # keep the iPod's own (unless it's ORBIT's already and that's been kept)
        if ((Test-Path -LiteralPath $core) -and -not ((Is-OrbitCore $core) -and (Test-Path -LiteralPath $backup))) {
            $tmp = "$backup.tmp"
            try { Copy-Item -LiteralPath $core -Destination $tmp -Force } catch { }
            if (-not (Same-File $core $tmp)) {
                Remove-Item -LiteralPath $new, $tmp -Force -ErrorAction SilentlyContinue
                Fail "Couldn't keep a copy of the iPod's start-up file, so it's unchanged."
            }
            try { Replace-File $tmp $backup } catch {
                Remove-Item -LiteralPath $new -Force -ErrorAction SilentlyContinue
                Fail "Couldn't keep a copy of the iPod's start-up file, so it's unchanged."
            }
        }
        try { Replace-File $new $core } catch { Fail "Couldn't swap the start-up file in. Run this again." }
        if (-not (Same-File $newcore $core)) { Fail "The start-up file on the iPod doesn't match. Run this again." }
        Write-Host "Start-up: ORBIT's (Rockbox's own kept as .rockbox\rockbox.ipod.orbit-backup)"
        $started = $true
    }
}

Write-Host ""
Write-Host "Done. Eject the iPod (right-click it in File Explorer > Eject), unplug it,"
Write-Host "and open ORBIT from Shortcuts, or from Plugins > Applications > orbit."
Write-Host "Hold MENU for a second to leave it."
if ($started) {
    if ($version -like '3.15*') {
        Write-Host "Rockbox 3.15 can't open ORBIT by itself when it starts: open it from Shortcuts."
    } else {
        Write-Host "To go straight from the Apple logo into ORBIT, turn on Settings > Open at"
        Write-Host "power-on inside ORBIT (once)."
    }
}
