/*
 * frank-neogeo — the 68000 benchmark on the host: a game's .NGO and the
 * UniBIOS, N frames from power on with no input; every 600 frames the
 * machine's state CRC (the same for every variant that runs the code the
 * same) and the time the 68000 took.
 *
 *   ./m68k_bench_VARIANT GAME.NGO uni-bios.rom FRAMES
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ng.h"
#include "ngo.h"
#include "rig.h"

uint64_t rig_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return perror(path), exit(1), NULL;
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *p = malloc(*n);
    fread(p, 1, *n, f);
    fclose(f);
    return p;
}

int main(int argc, char **argv) {
    if (argc != 4) return fprintf(stderr, "m68k_bench GAME.NGO uni-bios.rom FRAMES\n"), 2;
    size_t gn, bn;
    uint8_t *g = slurp(argv[1], &gn), *bios = slurp(argv[2], &bn);
    const ngo_header_t *h = (const ngo_header_t *)g;
    if (!ngo_check(h)) return fprintf(stderr, "%s: not an .NGO\n", argv[1]), 1;
    static uint16_t fb[NG_W * NG_H];
    ng_init();
    ng_set_framebuffer(fb, NG_W);
    ng_set_vram_cold(calloc(NG_VRAM_COLD, 2));
    ng_set_palette_ram(calloc(NG_PALETTE_WORDS, 2));
    ng_rom_t rom = {0};
    rom.bios = (const uint16_t *)bios;
    rom.p = (const uint16_t *)(g + h->ofs[NGO_P]);
    rom.p_size = h->size[NGO_P];
    rom.m1 = g + h->ofs[NGO_M1];
    rom.m1_size = h->size[NGO_M1];
    rom.s = g + h->ofs[NGO_S];
    rom.s_size = h->size[NGO_S];
    rom.c = g + h->ofs[NGO_C];
    rom.c_size = h->size[NGO_C];
    rom.va = g + h->ofs[NGO_VA];
    rom.va_size = h->size[NGO_VA];
    rom.vb = h->size[NGO_VB] ? g + h->ofs[NGO_VB] : NULL;
    rom.vb_size = h->size[NGO_VB];
    if (!ng_start(&rom)) return fprintf(stderr, "ng_start failed\n"), 1;
    rig_after_start(&rom);
    const int frames = atoi(argv[3]);
    printf("%s\n", rig_name());
    for (int f = 0; f < frames; f++) {
        ng_run_frame(0);
        if (getenv("EVERY") ? f < atoi(getenv("EVERY")) : f % 600 == 599) printf("hash %d %08x\n", f, (rig_sync_ram(), (unsigned)ng_state_crc()));
    }
    printf("68000: %.3f ms a frame (%.1f ns per 68000 cycle, %llu cycles)\n", rig_ticks / 1e6 / frames,
           (double)rig_ticks / (double)rig_m68k_cycles, (unsigned long long)rig_m68k_cycles);
    return 0;
}
