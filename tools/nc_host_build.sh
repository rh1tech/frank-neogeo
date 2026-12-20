#!/bin/bash
# frank-neogeo — the new core on the host (tools/nc_host.c): ./tools/nc_host_build.sh [extra cc flags]
# Output: build-host/nc_host
set -e
cd "$(dirname "$0")/.."
O=build-host/nc; mkdir -p $O
G=src/geo
# the 68000: Geolith's with const tables (m68kops_neo.c, tools/gen_geo68k.py); GEO68K_RAM=1 its own
# tables built in RAM; AMIGA=1 frank-amiga's Musashi with its fast paths, AMIGA_SLOW=1 without them
if [ -n "$GEO68K_RAM" ]; then M68K_INC="-I$G/m68k"; M68K_SRC="$G/m68k/m68kcpu.c $G/m68k/m68kops.c"
elif [ -z "$AMIGA" ] && [ -z "$AMIGA_SLOW" ]; then M68K_INC="-I$G/m68k -DM68K_CONST_TABLES=1"
     M68K_SRC="$G/m68k/m68kcpu.c $G/m68k/m68kops_neo.c"; [ -z "$NO_FASTMEM" ] && M68K_INC="$M68K_INC -DM68K_FAST_MEM=1"
elif [ -n "$AMIGA_SLOW" ]; then M68K_INC="-Isrc/m68k -Isrc/m68k/gen"   # its core through Geolith's callbacks only
     M68K_SRC="src/m68k/m68kcpu.c src/m68k/gen/m68kops.c src/m68k/gen/m68kops_020.c src/m68k/softfloat/softfloat.c"
else M68K_INC="-Isrc/m68k -Isrc/m68k/gen -DGEO_FAST68K=1 -DAMIGA_FETCH_WINDOW=1 -DM68K_FAST_CHIP_TOP=0"
     M68K_SRC="src/m68k/m68kcpu.c src/m68k/gen/m68kops.c src/m68k/gen/m68kops_020.c src/m68k/softfloat/softfloat.c"; fi
CF="-O2 -w -I$G $M68K_INC -I$G/z80 -I$G/ymfm -Ithird_party/geolith_miniz -Ithird_party/geolith_speex -DMINIZ_NO_STDIO -DMINIZ_NO_TIME $*"
SRC="$G/geo.c $G/geo_lspc.c $G/geo_m68k.c $G/geo_z80.c $G/geo_ymfm.c $G/geo_mixer.c $G/geo_neo.c $G/geo_rtc.c
     $G/geo_memcard.c $G/geo_serial.c $M68K_SRC $G/z80/z80.c
     $G/ymfm/ymfm_adpcm.c $G/ymfm/ymfm_opn.c $G/ymfm/ymfm_ssg.c
     third_party/geolith_miniz/miniz.c third_party/geolith_speex/resample.c src/geo_stubs.c tools/nc_host.c"
OBJ=""
for f in $SRC; do o=$O/$(echo $f | tr / _).o; cc $CF -c $f -o $o; OBJ="$OBJ $o"; done
# GEO_YM_SPLIT: the second YM2610 (core 1's on the board), ymfm compiled again with its symbols renamed
if echo "$*" | grep -q GEO_YM_SPLIT; then
  for f in $G/ymfm/ymfm_opn.c $G/ymfm/ymfm_adpcm.c $G/ymfm/ymfm_ssg.c src/neo_ym1.c; do
    o=$O/c1_$(basename $f .c).o; cc $CF -include $G/ymfm/ymfm_core1_rename.h -c $f -o $o; OBJ="$OBJ $o"; done
  cc $CF -Isrc -c src/neo_vpage.c -o $O/neo_vpage.o; OBJ="$OBJ $O/neo_vpage.o"   # the samples paged (NC_VPAGED)
fi
cc $OBJ -lm -o build-host/nc_host
echo build-host/nc_host
