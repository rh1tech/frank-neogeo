#!/bin/bash
# frank-neogeo — the 68000 benchmark on the host: ./bench/m68k/host_build.sh VARIANT
#   VARIANT: pico | amiga | amigafast | genesis
# Output: bench/m68k/build-host/m68k_bench_VARIANT
set -e
cd "$(dirname "$0")/../.."
V=$1; O=bench/m68k/build-host/$V; mkdir -p "$O"
CF="-O2 -w -fno-strict-aliasing -Isrc/ng -Isrc/ng_host -Ithird_party/miniz -Ibench/m68k -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES"
SRC="src/ng/ng.c src/ng/ng_rtc.c src/ng/ng_prot.c src/ng/ng_video.c src/ng/ng_fetch.c src/ng/ng_vcache.c src/ng/ng_cpager.c
     src/ng/ng_ym.c src/ng/ng_synth.c src/ng/ng_fm.c src/ng/ym_ssg.c src/ng/z80.c src/ng_host/ngo.c third_party/miniz/miniz.c
     bench/m68k/host_main.c"
OBJ=""
for f in $SRC; do cc $CF -c $f -o $O/$(basename $f .c).o; OBJ="$OBJ $O/$(basename $f .c).o"; done
amiga_core() {   # frank-amiga's Musashi with the flags $1, glue $2
    M=bench/m68k/musashi_amiga; MF="$CF $1 -Dm68k_execute=m68k_execute_amiga -I$M -I$M/gen"
    cc $CF -c bench/m68k/rig.c -o $O/rig.o
    cc $MF -c $M/m68kcpu.c -o $O/m68kcpu.o
    cc $MF -c $M/gen/m68kops.c -o $O/m68kops.o
    cc $MF -c $M/gen/m68kops_020.c -o $O/m68kops_020.o
    cc $MF -c $M/softfloat/softfloat.c -o $O/softfloat.o
    cc $MF -c $2 -o $O/rig_v.o
    OBJ="$OBJ $O/rig.o $O/m68kcpu.o $O/m68kops.o $O/m68kops_020.o $O/softfloat.o $O/rig_v.o"
}
case $V in
pico)
    cc $CF -DRIG_PICO -c bench/m68k/rig.c -o $O/rig.o
    cc $CF -DNG_NO_SPIN=1 -Dm68k_execute=rig_execute_pico -Isrc/ng/musashi -c src/ng/musashi/m68kcpu.c -o $O/m68kcpu.o
    cc $CF -DNG_NO_SPIN=1 -Isrc/ng/musashi -c src/ng/musashi/m68kops.c -o $O/m68kops.o
    cc $CF -c bench/m68k/rig_pico.c -o $O/rig_v.o
    OBJ="$OBJ $O/rig.o $O/m68kcpu.o $O/m68kops.o $O/rig_v.o" ;;
amiga) amiga_core "-DRIG_NG_BUS" bench/m68k/rig_amiga.c ;;
amigafast) amiga_core "-DAMIGA_FETCH_WINDOW=1 -DM68K_FAST_CHIP_TOP=0" bench/m68k/rig_amiga_fast.c ;;
genesis)
    M=bench/m68k/musashi_genesis
    MF="$CF -DRIG_NG_BUS -I$M -DLSB_FIRST=1 -Dm68k_init=gpx_m68k_init -Dm68k_pulse_reset=gpx_m68k_pulse_reset
        -Dm68k_get_reg=gpx_m68k_get_reg -Dm68k_set_reg=gpx_m68k_set_reg -Dm68k_set_irq=gpx_m68k_set_irq
        -Dm68k_cycles_run=gpx_m68k_cycles_run -Dm68k_end_timeslice=gpx_m68k_end_timeslice"
    cc $CF -c bench/m68k/rig.c -o $O/rig.o
    cc $MF -c $M/m68kcpu.c -o $O/m68kcpu.o
    cc $CF -I$M -DLSB_FIRST=1 -c bench/m68k/rig_genesis.c -o $O/rig_v.o
    OBJ="$OBJ $O/rig.o $O/m68kcpu.o $O/rig_v.o" ;;
*) echo "variant: pico | amiga | amigafast | genesis" >&2; exit 2 ;;
esac
cc $OBJ -lm -o bench/m68k/build-host/m68k_bench_$V
echo bench/m68k/build-host/m68k_bench_$V
