/*
 * frank-neogeo — the memory clocks chosen in Settings (PSRAM, flash): put to
 * work at the start, with a way back when they do not work (frank-genesis's
 * speed.c; the CPU stays at 504 MHz).
 *
 * The image starts every board at 504 / 66 / 66 MHz, the safe memory clocks
 * (CMakeLists.txt); the settings' default is 126 / 126. speed_apply(), once
 * the settings are read and before the video, the sound and core 1, moves
 * the PSRAM and the flash to the chosen clocks and tests the PSRAM. A failed
 * test goes back to the defaults; so does the next start after one that
 * never got to speed_boot_done() (a hang or a crash: the watchdog restarted
 * it). Either way the settings are saved with the defaults. A start that
 * fails at the defaults themselves keeps the safe clocks for that boot.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

/* the settings are read, the watchdog runs: the chosen clocks */
void speed_apply(void);
/* the start went through with them (the browser up, or a game 10 s in) */
void speed_boot_done(void);
/* "504 / 126 / 126 MHz": the clocks now (CPU, PSRAM, flash) */
void speed_text(char *out, size_t n);
/* the memory clock steps the board can take (the settings' choices) */
int speed_psram_steps(void);
int speed_flash_steps(void);
