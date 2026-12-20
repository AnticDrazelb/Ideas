ORBIT for an iPod nano (2nd generation) that already runs Rockbox
==================================================================

Rockbox only runs plugins built for its exact version (any other gives
"Incompatible plugin version"). This folder has ORBIT built for Rockbox 3.15,
4.0 and the development build (which also runs on daily builds, as long as
they keep plugin version 287), and an installer that reads the version off
your iPod and copies the matching one.

1. Plug in the iPod while Rockbox is running, so it shows up as a drive.

2. Run the installer:

   Mac       double-click install-orbit-mac.command
             (if macOS won't open it: on macOS 15 and later, System
             Settings > Privacy & Security, then Open Anyway; on older
             macOS, right-click it, choose Open, then Open again)
             or in Terminal:  sh install-orbit.sh
   Windows   double-click install-orbit-windows.bat
   Linux     sh install-orbit.sh

   It finds the iPod, shows the Rockbox version it found, copies orbit.rock
   into .rockbox/rocks/apps/, checks the copy, offers to add ORBIT to
   Rockbox's Shortcuts menu, offers ORBIT's start-up screen (below), and
   makes a Movies folder for films (with a database.ignore file in it, so
   the films' sound stays out of your music). It changes nothing else.

   To point it at the iPod yourself:  sh install-orbit.sh /Volumes/IPOD
   (Windows: install-orbit-windows.bat E:\)

3. Eject the iPod, unplug it, and open ORBIT from Shortcuts > ORBIT, or from
   Plugins > Applications > orbit. Hold MENU for a second to leave it; the
   music keeps playing. Hold the play/pause button for the options (Play Next,
   Add to Up Next, Add to Playlist, Up Next, Delete, Sleep Timer, Switch
   Off). To have ORBIT open whenever the iPod starts, turn on Settings >
   Open at power-on inside it (Rockbox 4.0 and later).

ORBIT's start-up screen: the installer asks "Swap in ORBIT's start-up
screen?". Yes replaces .rockbox/rockbox.ipod (the Rockbox the iPod loads)
with ORBIT's build of the same Rockbox version, whose only change is ORBIT's
picture in place of the Rockbox logo and version while it starts. The iPod's
own is kept as .rockbox/rockbox.ipod.orbit-backup. It's offered only for
exactly Rockbox 4.0, 3.15 and the development build ea6015e636 (each folder's
boot-versions.txt lists them). With Settings > Open at power-on turned on in
ORBIT, the iPod goes from the Apple logo to ORBIT.

   sh install-orbit.sh --boot        swap it in without asking
   sh install-orbit.sh --no-boot     don't ask
   sh install-orbit.sh --undo-boot   put the iPod's own back
   (Windows: install-orbit-windows.bat -Boot, -NoBoot, -UndoBoot)

These start-up builds were tested in Rockbox's simulator, not on an iPod. If
the iPod doesn't start after the swap: slide Hold on and restart it (hold
MENU and the centre button) to get Apple's software, or restart it and hold
the centre button and PLAY for disk mode; connect it and run the installer
with --undo-boot (or rename .rockbox/rockbox.ipod.orbit-backup to
rockbox.ipod). Updating Rockbox puts its own logo back: run this again.

If the installer says no build fits, your Rockbox is a version other than
those three. Either install Rockbox 4.0 with Rockbox Utility, or unzip
orbit-rockbox-ipodnano2g.zip (a full Rockbox with ORBIT built in) onto the
iPod. See INSTALL.md for both.

By hand: the plugin API version is the 16-bit number at bytes 6-7 of any
.rock file in .rockbox/rocks. 237 = Rockbox 3.15 (rockbox-3.15/orbit.rock),
273 = 4.0 (rockbox-4.0/), 287 = the development build and daily builds
(rockbox-dev/).

Films
-----
Open film.html (in this folder) in Safari on your Mac and drop a film on it
(MP4, M4V or MOV); pick 12, 15 or 24 frames a second. It makes two files,
Name.orbf and Name.m4a, on your Mac; put both in the iPod's Movies folder
and they're under Movies in ORBIT.
