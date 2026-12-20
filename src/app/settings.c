/*
 * frank-neogeo — the settings: defaults and names (settings_io.c reads and
 * writes them)
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "settings.h"

#include <string.h>

settings_t g_set;

const char *const set_aout_names[AOUT_COUNT] = {"Board", "HDMI", "I2S", "PWM", "PCM5122", "Off"};
const char *const set_skip_names[SKIP_COUNT] = {"Auto", "Off"};
const char *const set_crt_names[CRT_COUNT] = {"Off", "Scanlines", "Grille"};
const char *const set_player_names[PLAYER_COUNT] = {"Off", "Player 1", "Player 2"};
const char *const set_input_names[IN_COUNT] = {"NES port 1", "NES port 2", "USB pad 1", "USB pad 2",
                                               "USB pad 3", "USB pad 4", "Keyboard"};
const char *const set_input_keys[IN_COUNT] = {"player_nes1", "player_nes2", "player_usb1", "player_usb2",
                                              "player_usb3", "player_usb4", "player_keyboard"};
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
    g_set.audio_out = AOUT_HDMI;   /* the M2's sound is in the HDMI cable */
    g_set.volume = 10;
    memset(g_set.channel, 1, sizeof g_set.channel);
    g_set.welcome = 1;
    static const uint8_t players[IN_COUNT] = {PLAYER_1, PLAYER_2, PLAYER_1, PLAYER_2, PLAYER_1, PLAYER_2, PLAYER_1};
    memcpy(g_set.player, players, sizeof players);
    for (int d = 0; d < DEV_COUNT; d++) settings_default_map(d);
    strcpy(g_set.last_dir, NEO_DIR);
}
