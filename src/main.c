/*
 * frank-neogeo — the SNK Neo-Geo (AES, the UniBIOS) for RP2350 boards with
 * PSRAM, on frank-sdk. The core is pico-neogeo's (src/ng: Musashi's 68000,
 * MAME's Z80, YM2610 and video, after MAME's neogeo driver).
 *
 * Core 0 runs the machine a frame per display frame (60 Hz), drawing each
 * row of the picture into the frame buffer as the 68000 passes its line, a
 * frame behind the beam (neo_video.c); core 1 runs the video output and,
 * between its interrupts, makes each frame's sound from the YM2610's
 * register log (neo_audio.c). A game is its optimized copy on the card
 * (<set>.NGO), in PSRAM and flash (neo_game.c).
 *
 * Console: ~C games~ lists the card's games, ~C run SET~ starts one,
 * ~C reset~ presses the reset button, ~C stat~ the frame timing, ~C vol N~,
 * ~C aout hdmi|i2s|pwm|auto~, ~C k NAME~ presses buttons (neo_input.c).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "frank/audio.h"
#include "frank/input.h"
#include "frank/platform.h"
#include "frank/storage.h"
#include "frank/video.h"
#include "neo_audio.h"
#include "neo_game.h"
#include "neo_input.h"
#include "neo_video.h"
#include "ng.h"
#include "ng_synth.h"
#include "pico/stdlib.h"

/* crumb stages: where the main loop is, kept over a watchdog reboot */
enum { STAGE_BOOT = 1, STAGE_LOAD, STAGE_EMULATE, STAGE_IDLE };

#define FG NEO_RGB(255, 255, 255)
#define BG NEO_RGB(0, 0, 64)
#define DIM NEO_RGB(160, 160, 200)

static char pending_run[32];   /* from the console, taken in the loop */
static uint32_t shot_at = 0xffffffffu;   /* ~C shot N~: the frame to save */
static bool pending_reset;

/* the frame's timing, for ~C stat~ */
static uint32_t emu_us_max, emu_us_sum, stat_frames, frames_run;
static uint32_t stat_since_us, stat_late0, stat_skipped0;

/* ---- the screen before a game runs ---- */

static void screen_status(const char *title, const char *line1, const char *line2) {
    neo_video_clear(BG);
    neo_video_text(-1, 2, "frank-neogeo " FW_VERSION, DIM, BG);
    if (title) neo_video_text(-1, 11, title, FG, BG);
    if (line1) neo_video_text(-1, 14, line1, FG, BG);
    if (line2) neo_video_text(-1, 16, line2, DIM, BG);
}

static void progress(const char *what, uint32_t done, uint32_t total) {
    char line[48];
    snprintf(line, sizeof line, "%s: %lu of %lu MB", what, (unsigned long)(done >> 20), (unsigned long)(total >> 20));
    neo_video_text(0, 18, "                                        ", FG, BG);
    neo_video_text(-1, 18, line, FG, BG);
    /* the bar: 32 cells */
    const int cells = total ? (int)((uint64_t)done * 32 / total) : 0;
    char bar[33];
    for (int i = 0; i < 32; i++) bar[i] = i < cells ? '\xdb' : '\xb0';
    bar[32] = 0;
    neo_video_text(-1, 20, bar, FG, BG);
}

/* ---- the console ---- */

static void cmd_games(const char *a) {
    (void)a;
    for (int i = 0; i < neo_game_count(); i++) {
        const neo_game_t *g = neo_game(i);
        printf("%c %-10s %6lu KB  %s\n", i == neo_game_running() ? '*' : ' ', g->set, (unsigned long)(g->bytes / 1024),
               g->title);
    }
}

static void cmd_run(const char *a) {
    while (*a == ' ') a++;
    snprintf(pending_run, sizeof pending_run, "%s", a);
}

static void cmd_reset(const char *a) {
    (void)a;
    pending_reset = true;
}

static void cmd_stat(const char *a) {
    (void)a;
    const uint32_t now = time_us_32(), us = now - stat_since_us;
    const uint32_t late = neo_video_late_rows(), skipped = neo_video_skipped();
    printf("stat: %lu frames in %lu ms (%lu.%lu fps), emulation avg %lu us max %lu us, late rows %lu, "
           "pictures behind %lu, video %s frame %lu, row 0 at line %lu\n",
           (unsigned long)stat_frames, (unsigned long)(us / 1000),
           (unsigned long)(us ? (uint64_t)stat_frames * 1000000u / us : 0),
           (unsigned long)(us ? ((uint64_t)stat_frames * 10000000u / us) % 10 : 0),
           (unsigned long)(stat_frames ? emu_us_sum / stat_frames : 0), (unsigned long)emu_us_max,
           (unsigned long)(late - stat_late0), (unsigned long)(skipped - stat_skipped0), frank_video_backend(),
           (unsigned long)neo_video_frames(), (unsigned long)neo_video_row0_phase());
    neo_audio_stat();
    stat_frames = emu_us_sum = emu_us_max = 0;
    stat_late0 = late;
    stat_skipped0 = skipped;
    stat_since_us = now;
}

/* ~C shot N~: frame N after the next start saved as /neogeo/shot.raw
 * (320x224 BGR555, little-endian; frank get, then compare with the host's
 * frame_N.ppm) */
static void cmd_shot(const char *a) {
    shot_at = (uint32_t)atoi(a);
    printf("shot: frame %lu after the next ~C run~\n", (unsigned long)shot_at);
}

static void shot_save(void) {
    FIL f;
    UINT bw = 0;
    if (f_open(&f, "/neogeo/shot.raw", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        f_write(&f, neo_video_fb(), NEO_W * NEO_H * 2, &bw);
        f_close(&f);
    }
    printf("shot: frame %lu, %u bytes\n", (unsigned long)frames_run, bw);
    shot_at = 0xffffffffu;
}

static void cmd_vol(const char *a) { neo_audio_set_volume(atoi(a)); }

static void cmd_aout(const char *a) {
    while (*a == ' ') a++;
    const int kind = !strncmp(a, "hdmi", 4) ? FRANK_AUDIO_HDMI : !strncmp(a, "i2s", 3) ? FRANK_AUDIO_I2S
                   : !strncmp(a, "pwm", 3)  ? FRANK_AUDIO_PWM  : FRANK_AUDIO_AUTO;
    printf("aout: %s\n", neo_audio_switch(kind) ? frank_audio_name() : "not on this board");
}

static void cmd_prof1(const char *a) { frank_prof_start_core1((uint32_t)atoi(a)); }

/* ---- core 1, between the video's interrupts ---- */

static void __not_in_flash_func(core1_idle)(void) { neo_audio_core1_poll(); }

/* ---- a game ---- */

static void start_game(int g) {
    frank_crumb(STAGE_LOAD, (uint32_t)g);
    const neo_game_t *game = neo_game(g);
    screen_status(game ? game->title : "?", "Loading", NULL);
    neo_audio_sync();   /* core 1 out of the synthesis while the machine changes */
    const char *why = neo_game_start(g, progress);
    if (why) {
        printf("start: %s: %s\n", game ? game->set : "?", why);
        screen_status(game ? game->title : "?", why, "~C games~ and ~C run SET~ on the console");
        return;
    }
    const uint8_t *va, *vb;
    uint32_t va_size, vb_size;
    neo_game_samples(&va, &va_size, &vb, &vb_size);
    ng_synth_start(va, va_size, vb, vb_size, NEO_AUDIO_RATE);
    neo_video_clear(0);
    frames_run = 0;
}

static void run_frame(void) {
    frank_crumb(STAGE_EMULATE, frames_run);
    const uint32_t t0 = time_us_32();
#ifndef NEO_NOPACE
    neo_video_frame_begin();
#endif
    ng_run_frame(neo_input_frame());
    /* the machine's state at a few frames after a start, to compare with the
     * host's (hosttest/ng_host --state-hash) */
    if (frames_run % 600 == 599)
        printf("hash %lu %08lx\n", (unsigned long)frames_run, (unsigned long)ng_state_crc());
    const ng_ym_log_t log = ng_ym_take_log();
    neo_audio_post(&log);
    const uint32_t us = time_us_32() - t0;
    if (us > emu_us_max) emu_us_max = us;
    emu_us_sum += us;
    stat_frames++;
    if (frames_run == shot_at) shot_save();
    frames_run++;
#ifndef NEO_NOPACE   /* (a speed measurement: the machine as fast as it goes) */
    neo_video_frame_end();
#endif
}

static void loop_tick(void) {
    frank_prof_dump_if_done();   /* ~C prof~, ~C prof1~ */
    frank_crumb_tick();
    frank_watchdog_feed();
    frank_console_poll(NULL, NULL);
    frank_input_poll();
}

int main(void) {
    frank_init(FW_NAME, FW_VERSION);
    frank_crumb(STAGE_BOOT, 0);
    frank_console_add("games", cmd_games, "the games on the card");
    frank_console_add("run", cmd_run, "SET: start a game (its MAME set name)");
    frank_console_add("reset", cmd_reset, "the machine's reset button");
    frank_console_add("stat", cmd_stat, "frame timing, video and audio (since the last stat)");
    frank_console_add("shot", cmd_shot, "N: frame N after the next start saved to /neogeo/shot.raw");
    frank_console_add("vol", cmd_vol, "0..16: the volume");
    frank_console_add("aout", cmd_aout, "hdmi|i2s|pwm|auto: the sound output");
    frank_console_add("prof1", cmd_prof1, "[us] sample core 1's PC (the video and the sound)");

    const FRESULT sd = frank_sd_mount();
    printf("sd: %s (%s)\n", sd == FR_OK ? "mounted" : "no card", frank_sd_driver());

    neo_video_init();
    neo_audio_init();
    frank_input_init();
    neo_input_init();
    ng_init();
    ng_set_framebuffer(neo_video_fb(), NEO_W);
#ifndef NEO_NOPACE
    ng_set_row_hook(neo_video_row_hook);
#endif
    neo_video_start(core1_idle);
    screen_status("Starting", NULL, NULL);

    frank_watchdog_start(4000);
    frank_boot_ok();

    const bool bios_ok = sd == FR_OK && neo_game_boot();
    if (sd == FR_OK) neo_game_scan();
    if (sd != FR_OK)
        screen_status("No SD card", "Insert a card with /neogeo", NULL);
    else if (!bios_ok)
        screen_status("No UniBIOS", "Copy uni-bios.rom (128 KB)", "into /neogeo/bios on the card");
    else if (!neo_game_count())
        screen_status("No games", "Copy <set>.NGO files", "into /neogeo on the card");
    else {
        const int last = neo_game_last();
        start_game(last >= 0 ? last : 0);
    }
    stat_since_us = time_us_32();

    for (;;) {
        loop_tick();
        if (pending_run[0]) {
            const int g = neo_game_find(pending_run);
            if (g < 0) printf("run: %s is not on the card (~C games~)\n", pending_run);
            else if (bios_ok) start_game(g);
            pending_run[0] = 0;
        }
        if (pending_reset) {
            pending_reset = false;
            if (neo_game_running() >= 0) ng_reset();
        }
        if (neo_game_running() >= 0) {
            run_frame();
        } else {
            frank_crumb(STAGE_IDLE, 0);
            sleep_ms(10);
        }
    }
}
