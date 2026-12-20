/*
 * frank-neogeo — the 68000 benchmark's rig (bench/m68k): a working Neo Geo
 * machine (pico-neogeo's src/ng, as a test fixture only) with its 68000
 * swapped for the Musashi under test. Each variant's glue (rig_*.c) gives
 * the machine the m68k_* calls it makes, through the same bus (ng_bus.h's
 * inline page tables) unless the variant brings its own; m68k_execute() is
 * timed here, so the figure is the 68000's alone.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <stdint.h>

/* the variant's own run call (m68k_execute renamed by its build) */
int rig_execute(int cycles);
const char *rig_name(void);

/* the time in m68k_execute: ticks (the board: CPU cycles; the host: ns) and
 * the 68000 cycles it ran */
extern uint64_t rig_ticks, rig_m68k_cycles;
uint64_t rig_now(void);

/* a variant with memory of its own: after ng_start() (its copies), and before
 * the machine's state CRC (the RAM back); rig.c's do nothing */
struct ng_rom_s;
void rig_after_start(const void *rom);
void rig_sync_ram(void);
