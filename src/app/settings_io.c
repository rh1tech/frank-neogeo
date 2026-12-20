/*
 * frank-neogeo — the settings file: key = value lines. Unknown keys are
 * skipped, so files of older or newer versions load.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ff.h"
#include "settings.h"

static const char *const channel_keys[CH_COUNT] = {"fm_1", "fm_2", "fm_3", "fm_4", "ssg", "adpcm_a", "adpcm_b"};

static const char *const pad_bit_names[] = {"up", "down", "left", "right", "south", "east", "west", "north",
                                            "l1", "r1", "l2", "r2", "start", "select", "l3", "r3", "home"};
#define PAD_BITS (int)(sizeof pad_bit_names / sizeof pad_bit_names[0])
static const char *const dev_keys[DEV_COUNT] = {"map_pad", "map_usb", "map_kbd"};

static int find(const char *v, const char *const *names, int n) {
    for (int i = 0; i < n; i++)
        if (!strcasecmp(v, names[i])) return i;
    return -1;
}

/* "1"/"on"/"yes" */
static int boolean(const char *v) { return !strcmp(v, "1") || !strcasecmp(v, "on") || !strcasecmp(v, "yes"); }

static uint8_t clamp(int v, int max) { return (uint8_t)(v < 0 ? 0 : v > max ? max : v); }

static void parse_map(int dev, char *v) {
    char *save = NULL;
    int i = 0;
    for (char *t = strtok_r(v, ",", &save); t && i < MAP_COUNT; t = strtok_r(NULL, ",", &save), i++) {
        while (*t == ' ') t++;
        if (!strcmp(t, "-")) {
            g_set.map[dev][i] = MAP_NONE;
        } else if (dev == DEV_KBD) {
            g_set.map[dev][i] = (uint8_t)strtoul(t, NULL, 16);
        } else {
            int b = find(t, pad_bit_names, PAD_BITS);
            if (b >= 0) g_set.map[dev][i] = (uint8_t)b;
        }
    }
}

/* the fastest step not above mhz (the slowest if none) */
static uint8_t step_of(int mhz, const uint16_t *steps, int n) {
    uint8_t s = 0;
    for (int i = 0; i < n; i++)
        if (steps[i] <= mhz) s = (uint8_t)i;
    return s;
}

static bool apply(const char *k, char *v) {
    int i;
    if (!strcmp(k, "frameskip")) {
        if ((i = find(v, set_skip_names, SKIP_COUNT)) >= 0) g_set.frameskip = (uint8_t)i;
    } else if (!strcmp(k, "crt")) {
        if ((i = find(v, set_crt_names, CRT_COUNT)) >= 0) g_set.crt = (uint8_t)i;
    } else if (!strcmp(k, "audio")) {
        if ((i = find(v, set_aout_names, AOUT_COUNT)) >= 0) g_set.audio_out = (uint8_t)i;
    } else if (!strcmp(k, "volume")) {
        g_set.volume = clamp((atoi(v) + 5) / 10, 10);
    } else if (!strcmp(k, "psram_freq") || !strcmp(k, "psram_mhz")) {
        g_set.psram = step_of(atoi(v), set_psram_mhz, PSRAM_STEPS);
    } else if (!strcmp(k, "flash_mhz")) {
        g_set.flash = step_of(atoi(v), set_flash_mhz, FLASH_STEPS);
    } else if (!strcmp(k, "welcome")) {
        g_set.welcome = (uint8_t)boolean(v);
    } else if (!strcmp(k, "browser_path")) {
        snprintf(g_set.last_dir, sizeof g_set.last_dir, "%s", v);
    } else if (!strcmp(k, "browser_file")) {
        snprintf(g_set.last_file, sizeof g_set.last_file, "%s", v);
    } else {
        for (int c = 0; c < CH_COUNT; c++)
            if (!strcmp(k, channel_keys[c])) {
                g_set.channel[c] = (uint8_t)boolean(v);
                return true;
            }
        for (int in = 0; in < IN_COUNT; in++)
            if (!strcmp(k, set_input_keys[in])) {
                g_set.player[in] = clamp(atoi(v), PLAYER_COUNT - 1);
                return true;
            }
        for (int d = 0; d < DEV_COUNT; d++)
            if (!strcmp(k, dev_keys[d])) {
                parse_map(d, v);
                return true;
            }
        return false;
    }
    return true;
}

bool settings_apply_line(char *line) {
    char *eq = strchr(line, '=');
    if (!eq || line[0] == '#' || line[0] == ';') return false;
    char *k = line, *v = eq + 1;
    *eq = 0;
    while (*k == ' ' || *k == '\t') k++;
    for (char *e = eq - 1; e >= k && (*e == ' ' || *e == '\t'); e--) *e = 0;
    while (*v == ' ' || *v == '\t') v++;
    for (char *e = v + strlen(v) - 1; e >= v && (*e == '\n' || *e == '\r' || *e == ' '); e--) *e = 0;
    return apply(k, v);
}

void settings_load(void) {
    settings_defaults();
    FIL f;
    if (f_open(&f, SETTINGS_PATH, FA_READ) != FR_OK) return;
    char line[384];
    while (f_gets(line, sizeof line, &f)) settings_apply_line(line);
    f_close(&f);
}

bool settings_save(void) {
    f_mkdir(NEO_DIR);
    FIL f;
    if (f_open(&f, SETTINGS_PATH, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return false;
    f_printf(&f, "; frank-neogeo settings\n");
    f_printf(&f, "frameskip = %s\n", set_skip_names[g_set.frameskip]);
    f_printf(&f, "crt = %s\n", set_crt_names[g_set.crt]);
    f_printf(&f, "audio = %s\n", set_aout_names[g_set.audio_out]);
    f_printf(&f, "volume = %d\n", g_set.volume * 10);
    for (int c = 0; c < CH_COUNT; c++) f_printf(&f, "%s = %s\n", channel_keys[c], g_set.channel[c] ? "on" : "off");
    f_printf(&f, "welcome = %s\n", g_set.welcome ? "on" : "off");
    f_printf(&f, "psram_freq = %d\nflash_mhz = %d\n", set_psram_mhz[g_set.psram], set_flash_mhz[g_set.flash]);
    for (int in = 0; in < IN_COUNT; in++) f_printf(&f, "%s = %d\n", set_input_keys[in], g_set.player[in]);
    for (int d = 0; d < DEV_COUNT; d++) {
        char line[160] = "";
        for (int i = 0; i < MAP_COUNT; i++) {
            uint8_t m = g_set.map[d][i];
            char t[8];
            if (m == MAP_NONE) snprintf(t, sizeof t, "-");
            else if (d == DEV_KBD) snprintf(t, sizeof t, "%02x", m);
            else snprintf(t, sizeof t, "%s", m < PAD_BITS ? pad_bit_names[m] : "-");
            snprintf(line + strlen(line), sizeof line - strlen(line), "%s%s", i ? "," : "", t);
        }
        f_printf(&f, "%s = %s\n", dev_keys[d], line);
    }
    f_printf(&f, "browser_path = %s\nbrowser_file = %s\n", g_set.last_dir, g_set.last_file);
    return f_close(&f) == FR_OK;
}
