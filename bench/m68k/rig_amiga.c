/*
 * frank-neogeo — the 68000 benchmark: frank-amiga's Musashi (pico-amiga's
 * 4.60, const tables, its handlers in SRAM), on the rig's bus (RIG_NG_BUS).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rig.h"

int m68k_execute_amiga(int cycles);
int rig_execute(int cycles) { return m68k_execute_amiga(cycles); }
const char *rig_name(void) { return "frank-amiga Musashi 4.60"; }

#include "ng_bus.h"

/* the paths of the core that still call Musashi's callbacks (not the
 * handlers' inline bus): the same bus */
unsigned int m68k_read_memory_8(unsigned int a) { return ng_m68k_read8(a); }
unsigned int m68k_read_memory_16(unsigned int a) { return ng_m68k_read16(a); }
unsigned int m68k_read_memory_32(unsigned int a) { return ng_m68k_read32(a); }
void m68k_write_memory_8(unsigned int a, unsigned int v) { ng_m68k_write8(a, v); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { ng_m68k_write16(a, v); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { ng_m68k_write32(a, v); }
