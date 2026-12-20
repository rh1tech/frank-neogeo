/*
 * frank-neogeo — the 68000 benchmark: pico-neogeo's own Musashi (the
 * control), its polling loop detector off (NG_NO_SPIN).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rig.h"

int rig_execute_pico(int cycles);
int rig_execute(int cycles) { return rig_execute_pico(cycles); }
const char *rig_name(void) { return "pico-neogeo Musashi 4.60 (spin skip off)"; }
