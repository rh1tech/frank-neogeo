#!/bin/bash
# frank-neogeo — release images for every board: ./release.sh [A.BB]
# Output in release/:
#   m2_frank-neogeo_A_BB.uf2      M2, HSTX HDMI, the console on the UART (the native USB the host)
#   m2_frank-neogeo-pio_A_BB.uf2  M2, PIO HDMI (as on the boards whose HDMI HSTX cannot reach)
#   z0_frank-neogeo_A_BB.uf2      Waveshare RP2350-PiZero, PIO HDMI, both USB ports hosts, no console
# SPDX-License-Identifier: GPL-3.0-or-later
set -e
cd "$(dirname "$0")"
[ -n "$1" ] && echo "$1" > version.txt
V=$(tr -d '[:space:]' < version.txt); V=${V//./_}
mkdir -p release
rel() {   # BOARD DIR NAME [build options]
    local b=$1 d=$2 n=$3; shift 3
    ./build.sh "$b" -clean "$@" >/dev/null
    cp "$d/$(echo "$b" | tr A-Z a-z)_$n.uf2" "release/$(echo "$b" | tr A-Z a-z)_${n}_$V.uf2"
    echo "release/$(echo "$b" | tr A-Z a-z)_${n}_$V.uf2"
}
rel M2 build-m2-uart frank-neogeo -uart
rel M2 build-m2-pio-uart frank-neogeo-pio -uart -pio
rel Z0 build-z0 frank-neogeo
