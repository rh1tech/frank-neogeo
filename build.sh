#!/bin/bash
# frank-neogeo — build for one board: ./build.sh [BOARD] [-clean] [-uart] [-pio]
#   BOARD: M2 or Z0 (default M2), or HOST (SDL2 on this machine); -uart: console on the UART;
#   -usb: the USB CDC console (Z0: its native port then not a USB host)
#   -pio: HDMI by PIO (frank-sdk's hdmi_pio, as frank-genesis) in place of the HSTX
# Output: build-<board>[-pio][-uart|-usb]/<board>_frank-neogeo[-pio].uf2
# SPDX-License-Identifier: GPL-3.0-or-later
set -e
cd "$(dirname "$0")"
BOARD=M2; CLEAN=0; CONSOLE=""; PIO=""
for a in "$@"; do
    case $a in
        -clean) CLEAN=1 ;;
        -uart) CONSOLE="-DFRANK_CONSOLE=uart" ;;
        -usb) CONSOLE="-DFRANK_CONSOLE=usb" ;;
        -pio) PIO="-DFRANK_HDMI_BACKEND=pio" ;;
        -h|--help) sed -n 2,6p "$0"; exit 0 ;;
        *) BOARD=$(echo "$a" | tr a-z A-Z) ;;
    esac
done
if [ "$BOARD" = HOST ]; then   # the firmware on SDL2, on this machine (frank-sdk/host)
    B=build-host; [ $CLEAN = 1 ] && rm -rf "$B"
    cmake -S "${FRANK_SDK:-frank-sdk}/host" -B "$B" -DAPP_DIR="$PWD" && cmake --build "$B"
    echo "$B/frank_app [-sd DIR]"; exit 0
fi
# (a console variant in its own directory: a cached FRANK_USB_HOST must not carry over)
CON=$(echo "$CONSOLE" | sed -n 's/.*=//p')
B=build-$(echo "$BOARD" | tr A-Z a-z)${PIO:+-pio}${CON:+-$CON}
# (no console asked: the board's own console and USB hosts, whatever a cache held)
[ -z "$CONSOLE" ] && CONSOLE="-UFRANK_CONSOLE -UFRANK_USB_HOST"
[ $CLEAN = 1 ] && rm -rf "$B"
: "${PICO_SDK_PATH:=$HOME/pico/pico-sdk}"
cmake -S . -B "$B" -G Ninja -DFRANK_BOARD="$BOARD" -DPICO_SDK_PATH="$PICO_SDK_PATH" $CONSOLE $PIO ${FRANK_SDK:+-DFRANK_SDK=$FRANK_SDK}
cmake --build "$B"
ls -1 "$B"/*.uf2
