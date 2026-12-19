#!/bin/sh
# Install ORBIT on an iPod nano 2G running Rockbox: double-click this.
# (If macOS won't open it: System Settings > Privacy & Security > Open Anyway;
# on macOS 14 and earlier, right-click it, Open.)
cd "$(dirname "$0")" && sh ./install-orbit.sh
echo
printf 'Press Return to close this window. '
read x
