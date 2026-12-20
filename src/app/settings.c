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

void settings_defaults(void) {
    memset(&g_set, 0, sizeof g_set);
    g_set.frameskip = SKIP_AUTO;
    g_set.audio_out = AOUT_HDMI;   /* the M2's sound is in the HDMI cable */
    g_set.volume = 10;
    memset(g_set.channel, 1, sizeof g_set.channel);
    g_set.welcome = 1;
    static const uint8_t players[IN_COUNT] = {PLAYER_1, PLAYER_2, PLAYER_1, PLAYER_2, PLAYER_1, PLAYER_2, PLAYER_1};
    memcpy(g_set.player, players, sizeof players);
    strcpy(g_set.last_dir, NEO_DIR);
}
