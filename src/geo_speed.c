/*
 * frank-neogeo — Geolith's core on the board, as a speed test
 * (cmake -DNEO_CORE=geolith): the UniBIOS on an AES, a .neo from the card,
 * run as fast as it goes (no pacing, no sound out; the YM2610 is still
 * emulated), the picture drawn straight into neo_video's frame buffer.
 * Every 300 frames the console gets the frames a second and the time
 * geo_exec() took.
 *
 * The card: /neogeo/bios/neogeo.zip (MAME's, with uni-bios_4_0.rom),
 * /neogeo/<game>.neo (tools/mame2neo.c makes one from a MAME zip).
 * ~C geo PATH~ runs another .neo (the board restarts into it).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "frank/platform.h"
#include "frank/storage.h"
#include "frank/video.h"
#include "geo.h"
#include "geo_lspc.h"
#include "geo_mixer.h"
#include "geo_neo.h"
#include "geo_rtc.h"
#include "neo_video.h"
#include "pico/stdlib.h"

#define GAME_FILE "/neogeo/game.txt"   /* the .neo to run: its path (~C geo PATH~) */
#define DEFAULT_GAME "/neogeo/androdun.neo"

/* ---- the picture: each LSPC line straight into the frame buffer ---- */

static uint16_t scratch_line[LSPC_WIDTH];

uint16_t *__not_in_flash_func(geo_line_ptr)(unsigned scanline) {
    /* the 224 lines shown are 16..239, as libretro's crop */
    return scanline >= 16 && scanline < 16 + NEO_H ? neo_video_fb() + (scanline - 16) * NEO_W : scratch_line;
}

/* ---- the machine's inputs: nothing pressed, an AES ---- */

static unsigned in_js(unsigned port) { (void)port; return 0xff; }
static unsigned in_stat_a(void) { return 0x07; }
static unsigned in_stat_b(void) { return 0x0f | 0x30; }   /* no memory card */
static unsigned in_systype(void) { return 0xc0; }
static unsigned in_dipsw(void) { return 0xff; }

static int16_t abuf[2048];
static void on_audio(size_t n) { (void)n; }   /* made, not played */

static void on_log(int level, const char *fmt, ...) {
    (void)level, (void)fmt;
}

/* a whole file into PSRAM */
static void *load_file(const char *path, size_t *size) {
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) {
        printf("geo: cannot open %s\n", path);
        return NULL;
    }
    const size_t n = f_size(&f);
    uint8_t *p = frank_psram_malloc(n);
    UINT br = 0;
    if (!p || f_read(&f, p, (UINT)n, &br) != FR_OK || br != n) {
        printf("geo: cannot read %s (%u bytes)\n", path, (unsigned)n);
        f_close(&f);
        free(p);
        return NULL;
    }
    f_close(&f);
    *size = n;
    return p;
}

static void cmd_geo(const char *a) {
    while (*a == ' ') a++;
    FIL f;
    UINT bw = 0;
    if (f_open(&f, GAME_FILE, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        f_write(&f, a, strlen(a), &bw);
        f_close(&f);
    }
    printf("geo: %s from the next start; restarting\n", a);
    frank_reboot_clean(false);
}

static void __not_in_flash_func(core1_idle)(void) {}

int main(void) {
    frank_init(FW_NAME, FW_VERSION);
    frank_console_add("geo", cmd_geo, "PATH: run that .neo (restarts)");
    const FRESULT sd = frank_sd_mount();
    printf("sd: %s\n", sd == FR_OK ? "mounted" : "no card");
    neo_video_init();
    neo_video_start(core1_idle);
    neo_video_clear(NEO_RGB(0, 0, 64));
    neo_video_text(-1, 12, "Geolith speed test", NEO_RGB(255, 255, 255), NEO_RGB(0, 0, 64));
    frank_watchdog_start(4000);
    frank_boot_ok();

    char game[128] = DEFAULT_GAME;
    FIL f;
    UINT br = 0;
    if (f_open(&f, GAME_FILE, FA_READ) == FR_OK) {
        f_read(&f, game, sizeof game - 1, &br);
        f_close(&f);
        game[br] = 0;
        for (char *p = game; *p; p++)
            if (*p == '\r' || *p == '\n') *p = 0;
    }
    size_t bios_n = 0, neo_n = 0;
    void *bios = load_file("/neogeo/bios/neogeo.zip", &bios_n);
    void *neo = bios ? load_file(game, &neo_n) : NULL;
    frank_watchdog_feed();
    if (!neo) {
        neo_video_text(-1, 15, "No neogeo.zip or .neo", NEO_RGB(255, 255, 255), NEO_RGB(0, 0, 64));
        for (;;) frank_watchdog_feed(), frank_console_poll(NULL, NULL);
    }

    geo_log_set_callback(on_log);
    geo_rtc_set_callback(NULL);
    geo_mixer_set_buffer(abuf);
    geo_mixer_set_callback(on_audio);
    geo_mixer_init();
    geo_mixer_set_raw(1);
    geo_set_region(REGION_US);
    geo_set_system(SYSTEM_UNI);
    geo_init();
    geo_lspc_set_palette(0);   /* resnet */
    if (!geo_bios_load_mem(bios, bios_n) || !geo_neo_load(neo, neo_n)) {
        printf("geo: the BIOS or the game did not load\n");
        for (;;) frank_watchdog_feed(), frank_console_poll(NULL, NULL);
    }
    geo_input_set_callback(0, in_js);
    geo_input_set_callback(1, in_js);
    geo_input_sys_set_callback(0, in_stat_a);
    geo_input_sys_set_callback(1, in_stat_b);
    geo_input_sys_set_callback(2, in_systype);
    geo_input_sys_set_callback(3, in_dipsw);
    geo_reset(1);
    printf("geo: running %s (%u bytes), SRAM heap free %u, PSRAM free %u\n", game, (unsigned)neo_n,
           (unsigned)frank_sram_free(), (unsigned)frank_psram_free());

    uint32_t frames = 0, sum = 0, max = 0, t_window = time_us_32();
    for (;;) {
        const uint32_t t0 = time_us_32();
        geo_exec();
        const uint32_t us = time_us_32() - t0;
        sum += us;
        if (us > max) max = us;
        if (++frames % 300 == 0) {
            const uint32_t now = time_us_32(), wall = now - t_window;
            printf("geo: frame %lu: %lu.%lu fps unthrottled, geo_exec avg %lu us max %lu us (60 fps needs 16667)\n",
                   (unsigned long)frames, (unsigned long)(300000000ull / wall),
                   (unsigned long)(3000000000ull / wall % 10), (unsigned long)(sum / 300), (unsigned long)max);
            sum = max = 0;
            t_window = now;
        }
        frank_watchdog_feed();
        frank_crumb_tick();
        frank_console_poll(NULL, NULL);
    }
}
