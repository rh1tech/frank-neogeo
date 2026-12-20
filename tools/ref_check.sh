#!/bin/bash
# frank-neogeo — the new core against Geolith, game by game (in parallel):
#   WORK=dir NEO=dir tools/ref_check.sh FRAMES STEP game...
# WORK: lr_ref, geolith_libretro.dylib (WORK/geolith/libretro), sys/neogeo.zip; the
# references cached in WORK/ref/<game>_<FRAMES>_<STEP>; the core's frames in WORK/nc/<game>.
# Prints per game: frames compared, frames differing (0: identical to Geolith).
set -e
cd "$(dirname "$0")/.."
FRAMES=$1; STEP=$2; shift 2
for g in "$@"; do
  (
    R=$WORK/ref/${g}_${FRAMES}_$STEP; T=$WORK/nc/$g
    if [ ! -f $R/done ]; then
      rm -rf $R; mkdir -p $R
      $WORK/lr_ref $WORK/geolith/libretro/geolith_libretro.dylib $WORK/sys $NEO/$g.neo $R $FRAMES $STEP >/dev/null 2>&1
      touch $R/done
    fi
    rm -rf $T; mkdir -p $T
    build-host/nc_host $WORK/sys/neogeo.zip $NEO/$g.neo $T $FRAMES $STEP >/dev/null 2>$T/time.txt
    echo "$g: $(python3 tools/cmp_frames.py $R $T | tail -1); $(cat $T/time.txt)"
  ) &
done
wait
