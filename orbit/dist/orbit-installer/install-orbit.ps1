# Install ORBIT on an iPod nano (2nd generation) that already runs Rockbox.
#
#   install-orbit-windows.bat         (double-click it; it runs this)
#   powershell -ExecutionPolicy Bypass -File install-orbit.ps1 [E:\]
#
# Rockbox only runs plugins built for its exact version, so this reads the
# version off the plugins already on your iPod and copies the ORBIT build
# that matches. It changes nothing else, except (if you say yes) adding ORBIT
# to Rockbox's Shortcuts menu. Works in Windows PowerShell 5.1 and in 7.

param([string]$IPod)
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

# ------------------------------------------------------------------ its Rockbox
$version = 'unknown version'
$info = Join-Path (Join-Path $IPod '.rockbox') 'rockbox-info.txt'
if (Test-Path -LiteralPath $info) {
    $line = Get-Content -LiteralPath $info | Where-Object { $_ -match '^Version:\s*(.*)$' } | Select-Object -First 1
    if ($line) { $version = ($line -replace '^Version:\s*', '').Trim() }
}
Write-Host "Rockbox:  $version"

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

Write-Host ""
Write-Host "Done. Eject the iPod (right-click it in File Explorer > Eject), unplug it,"
Write-Host "and open ORBIT from Shortcuts, or from Plugins > Applications > orbit."
Write-Host "Hold MENU for a second to leave it."
