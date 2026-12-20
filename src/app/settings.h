/*
 * frank-neogeo — the settings, kept in /neogeo/settings.ini (key = value
 * lines).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define NEO_DIR "/neogeo"
#define SETTINGS_PATH NEO_DIR "/settings.ini"

/* AUTO: the board's own (DAC, HAT, PWM; HDMI only on a board with none);
 * HAT: a PCM5122 DAC HAT */
enum { AOUT_AUTO, AOUT_HDMI, AOUT_I2S, AOUT_PWM, AOUT_HAT, AOUT_OFF, AOUT_COUNT };
/* AUTO: a frame begun behind the display is run but not drawn (its sound
 * made all the same); OFF: every frame drawn, the game slower where it must */
enum { SKIP_AUTO, SKIP_OFF, SKIP_COUNT };
/* the inputs, each given to a player: the NES/SNES ports, the USB pads in
 * the order they were connected, the keyboards (all of them as one) */
enum { IN_NES1, IN_NES2, IN_USB1, IN_USB2, IN_USB3, IN_USB4, IN_KBD, IN_COUNT };
#define IN_USB_PADS 4
enum { PLAYER_OFF, PLAYER_1, PLAYER_2, PLAYER_COUNT };

typedef struct {
    /* picture */
    uint8_t frameskip;             /* SKIP_* */
    /* sound */
    uint8_t audio_out, volume;     /* volume 0..10 */
    /* system */
    uint8_t welcome;
    /* controls */
    uint8_t player[IN_COUNT];      /* PLAYER_*: whose buttons each input presses */
    /* the browser: where it was */
    char last_dir[256];
    char last_file[128];
} settings_t;

extern settings_t g_set;

void settings_defaults(void);
void settings_load(void);
/* true when the card took it */
bool settings_save(void);
/* One "key = value" line of the settings file; true if it set something */
bool settings_apply_line(char *line);

extern const char *const set_aout_names[AOUT_COUNT];
extern const char *const set_skip_names[SKIP_COUNT];
extern const char *const set_player_names[PLAYER_COUNT];
extern const char *const set_input_names[IN_COUNT];   /* "NES port 1" ... */
extern const char *const set_input_keys[IN_COUNT];    /* their keys in the file */
