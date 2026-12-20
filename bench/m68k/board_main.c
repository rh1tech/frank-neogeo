/*
 * frank-neogeo — the 68000 benchmark on the board: for each game in
 * GAMES, its .NGO's program, Z80 program and fix layer from the card into
 * PSRAM (the sprites and samples the 68000 never reads point at flash),
 * FRAMES frames from power on with the drawing off, the state CRC every
 * 600 frames (to compare with the host's) and the 68000's time, from the
 * CPU's cycle counter around each m68k_execute().
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "frank/platform.h"
#include "frank/storage.h"
#include "hardware/regs/addressmap.h"
#include "ng.h"
#include "ngo.h"
#include "pico/stdlib.h"
#include "rig.h"

#define FRAMES 1800
static const char *const GAMES[] = {"androdun", "nam1975", "mslug", "mslug2", "kof98", "blazstar"};

#define DWT_CYCCNT (*(volatile uint32_t *)0xE0001004u)
static uint32_t last_cyc;
static uint64_t cyc64;

uint64_t __not_in_flash_func(rig_now)(void) {
    const uint32_t c = DWT_CYCCNT;
    cyc64 += c - last_cyc;
    last_cyc = c;
    return cyc64;
}

static uint8_t *bios;
static uint16_t fb[NG_W * NG_H];

static void *region(FIL *f, const ngo_header_t *h, int r) {
    if (!h->size[r]) return NULL;
    uint8_t *p = frank_psram_malloc(h->size[r]);
    UINT br = 0;
    if (!p || f_lseek(f, h->ofs[r]) != FR_OK || f_read(f, p, h->size[r], &br) != FR_OK || br != h->size[r]) {
        printf("bench: region %d (%lu bytes) did not load\n", r, (unsigned long)h->size[r]);
        free(p);
        return NULL;
    }
    return p;
}

static void bench_game(const char *set) {
    char path[64];
    snprintf(path, sizeof path, "/neogeo/%s.NGO", set);
    FIL f;
    ngo_header_t h;
    UINT br = 0;
    if (f_open(&f, path, FA_READ) != FR_OK || f_read(&f, &h, sizeof h, &br) != FR_OK || !ngo_check(&h)) {
        printf("bench: %s: no .NGO\n", path);
        return;
    }
    uint8_t *p = region(&f, &h, NGO_P), *m1 = region(&f, &h, NGO_M1), *s = region(&f, &h, NGO_S);
    f_close(&f);
    if (!p || !m1 || !s) return;
    ng_rom_t rom = {0};
    rom.bios = (const uint16_t *)bios;
    rom.p = (const uint16_t *)p, rom.p_size = h.size[NGO_P];
    rom.m1 = m1, rom.m1_size = h.size[NGO_M1];
    rom.s = s, rom.s_size = h.size[NGO_S];
    /* never read by the 68000 or the Z80: flash stands in for them */
    rom.c = (const uint8_t *)XIP_BASE, rom.c_size = h.size[NGO_C];
    rom.va = (const uint8_t *)XIP_BASE, rom.va_size = h.size[NGO_VA] ? h.size[NGO_VA] : 0x10000;
    rom.vb = h.size[NGO_VB] ? (const uint8_t *)XIP_BASE : NULL, rom.vb_size = h.size[NGO_VB];
    ng_set_draw(0);
    if (!ng_start(&rom)) {
        printf("bench: %s: ng_start failed\n", set);
        return;
    }
    rig_after_start(&rom);
    rig_ticks = rig_m68k_cycles = 0;
    uint64_t worst = 0, prev = 0;
    const uint32_t t0 = time_us_32();
    for (int fr = 0; fr < FRAMES; fr++) {
        ng_run_frame(0);
        if (rig_ticks - prev > worst) worst = rig_ticks - prev;
        prev = rig_ticks;
        if (fr % 300 == 0) printf("bench: %s frame %d\n", set, fr);
        if (fr % 600 == 599) printf("hash %s %d %08lx\n", set, fr, (rig_sync_ram(), (unsigned long)ng_state_crc()));
        frank_watchdog_feed();
    }
    const uint32_t wall = time_us_32() - t0;
    const uint32_t mhz = 504;
    printf("RESULT %-9s %s: 68000 %lu us/frame avg, %lu us worst; %lu.%02lu host cycles per 68000 cycle; "
           "%lu 68000 cycles; whole machine %lu us/frame\n",
           set, rig_name(), (unsigned long)(rig_ticks / FRAMES / mhz), (unsigned long)(worst / mhz),
           (unsigned long)(rig_ticks / rig_m68k_cycles), (unsigned long)(rig_ticks * 100 / rig_m68k_cycles % 100),
           (unsigned long)rig_m68k_cycles, (unsigned long)(wall / FRAMES));
    rig_after_start(NULL);
    free(p), free(m1), free(s);
}

int main(void) {
    frank_init(FW_NAME, FW_VERSION);
    frank_cyccnt_enable();
    last_cyc = DWT_CYCCNT;
    frank_watchdog_start(8000);
    frank_boot_ok();
    const FRESULT sd = frank_sd_mount();
    printf("bench: sd %s, %s\n", sd == FR_OK ? "mounted" : "none", rig_name());
    bios = frank_psram_malloc(0x20000);
    FIL f;
    UINT br = 0;
    if (f_open(&f, "/neogeo/bios/uni-bios.rom", FA_READ) != FR_OK || f_read(&f, bios, 0x20000, &br) != FR_OK) {
        printf("bench: no uni-bios.rom\n");
        for (;;) frank_watchdog_feed(), frank_console_poll(NULL, NULL);
    }
    f_close(&f);
    ng_init();
    ng_set_framebuffer(fb, NG_W);
    ng_set_vram_cold(frank_psram_malloc(NG_VRAM_COLD * sizeof(uint16_t)));
    ng_set_palette_ram(frank_psram_malloc(NG_PALETTE_WORDS * sizeof(uint16_t)));
    for (;;) {
        for (unsigned i = 0; i < sizeof GAMES / sizeof GAMES[0]; i++) bench_game(GAMES[i]);
        printf("bench: done\n");
        for (uint32_t t = time_us_32(); time_us_32() - t < 600000000u;) {
            frank_watchdog_feed();
            frank_console_poll(NULL, NULL);
        }
    }
}
