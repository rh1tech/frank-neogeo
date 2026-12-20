/*
 * frank-neogeo — the settings: defaults and names (settings_io.c reads and
 * writes them)
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "settings.h"

#include <stdio.h>
#include <string.h>

#include "frank/video.h"

settings_t g_set;

const char *const set_aout_names[AOUT_COUNT] = {"Board", "HDMI", "I2S", "PWM", "PCM5122", "Off"};
const char *const set_skip_names[SKIP_COUNT] = {"Auto", "Off"};
const char *const set_crt_names[CRT_COUNT] = {"Off", "Scanlines", "Grille"};
const char *const set_player_names[PLAYER_COUNT] = {"Off", "Player 1", "Player 2"};
const char *const set_input_names[IN_COUNT] = {"NES port 1", "NES port 2", "USB pad 1", "USB pad 2",
                                               "USB pad 3", "USB pad 4", "Keyboard"};
const char *const set_input_keys[IN_COUNT] = {"player_nes1", "player_nes2", "player_usb1", "player_usb2",
                                              "player_usb3", "player_usb4", "player_keyboard"};
const char *const set_psram_names[PSRAM_STEPS] = {"66 MHz", "84 MHz", "100 MHz", "126 MHz", "168 MHz"};
const char *const set_flash_names[FLASH_STEPS] = {"66 MHz", "84 MHz", "100 MHz", "126 MHz"};
const uint16_t set_psram_mhz[PSRAM_STEPS] = {66, 84, 100, 126, 168};   /* at 504 MHz: /8 (63), /6, /5, /4, /3 */
const uint16_t set_flash_mhz[FLASH_STEPS] = {66, 84, 100, 126};

void settings_default_clocks(void) {
    g_set.psram = SET_PSRAM_DEFAULT;
    g_set.flash = SET_FLASH_DEFAULT;
}

void settings_dvi_check(void) {
    static bool done;
    if (done || !frank_video_dvi_forced()) return;
    done = true;
    g_set.audio_out = AOUT_AUTO;
    settings_default_clocks();
    settings_save();
    printf("DEL at power-on: DVI, the sound on the board's output, the clocks 126 / 126 MHz: saved\n");
}

const char *const set_map_names[MAP_COUNT] = {"A", "B", "C", "D", "Start", "Select", "Coin",
                                              "Up", "Down", "Left", "Right"};

/* FRANK_PAD_* bit numbers (frank/input.h) */
enum { P_UP, P_DOWN, P_LEFT, P_RIGHT, P_SOUTH, P_EAST, P_WEST, P_NORTH, P_L1, P_R1, P_L2, P_R2,
       P_START, P_SELECT };

void settings_default_map(int dev) {
    /* a USB pad: A on the left button, B the bottom, C the top, D the right
     * (pico-neogeo's: Metal Slug's fire and jump where a SNES pad has Y and
     * B); Select puts in a coin, L1 is Select */
    static const uint8_t pad[MAP_COUNT] = {P_WEST, P_SOUTH, P_NORTH, P_EAST, P_START, P_L1, P_SELECT,
                                           P_UP, P_DOWN, P_LEFT, P_RIGHT};
    /* an NES pad has two buttons: B (SOUTH) is A, A (EAST) is B; a SNES pad's
     * Y and X are C and D */
    static const uint8_t nes[MAP_COUNT] = {P_SOUTH, P_EAST, P_WEST, P_NORTH, P_START, MAP_NONE, P_SELECT,
                                           P_UP, P_DOWN, P_LEFT, P_RIGHT};
    /* HID usages: Z X C V, Enter, Tab, 5, the arrows */
    static const uint8_t kbd[MAP_COUNT] = {0x1D, 0x1B, 0x06, 0x19, 0x28, 0x2B, 0x22, 0x52, 0x51, 0x50, 0x4F};
    memcpy(g_set.map[dev], dev == DEV_KBD ? kbd : dev == DEV_PAD ? nes : pad, MAP_COUNT);
}

void settings_defaults(void) {
    memset(&g_set, 0, sizeof g_set);
    g_set.frameskip = SKIP_AUTO;
    /* the board's own output: the picture plain DVI, which every display
     * shows (frank-sdk's standard; HDMI with its sound when chosen) */
    g_set.audio_out = AOUT_AUTO;
    g_set.volume = 10;
    memset(g_set.channel, 1, sizeof g_set.channel);
    g_set.welcome = 1;
    settings_default_clocks();
    static const uint8_t players[IN_COUNT] = {PLAYER_1, PLAYER_2, PLAYER_1, PLAYER_2, PLAYER_1, PLAYER_2, PLAYER_1};
    memcpy(g_set.player, players, sizeof players);
    for (int d = 0; d < DEV_COUNT; d++) settings_default_map(d);
    strcpy(g_set.last_dir, NEO_DIR);
}
