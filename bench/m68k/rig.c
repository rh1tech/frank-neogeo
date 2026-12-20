/*
 * frank-neogeo — the 68000 benchmark's rig: the machine's m68k_execute(),
 * timed, and the polling loop detector's counters the machine reads (always
 * 0 here: no variant skips its polling loops, so each runs the same code).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "rig.h"

#include "ng_bus.h"
#include "ng_port.h"
#include "musashi/m68k.h"
#ifndef PICO_ON_DEVICE
#include <stdio.h>
#include <stdlib.h>
#endif

#ifndef RIG_PICO   /* pico-neogeo's Musashi has its own */
uint32_t ng_m68k_changes;
int ng_m68k_keep_spin;
uint32_t ng_m68k_spins;
ng_m68k_wlog_t ng_m68k_wlog;
#endif
uint64_t rig_ticks, rig_m68k_cycles;

int NG_HOT(m68k_execute)(int cycles) {
    const uint64_t t0 = rig_now();
    const int done = rig_execute(cycles);
    rig_ticks += rig_now() - t0;
    rig_m68k_cycles += (uint64_t)done;
#ifndef PICO_ON_DEVICE
    {   /* RIG_TRACE=N: the PC after each of the first N slices */
        static int n = -1;
        if (n < 0) n = getenv("RIG_TRACE") ? atoi(getenv("RIG_TRACE")) : 0;
        if (n > 0) n--, printf("slice %d cycles -> %d done, pc %06x sr %04x\n", cycles, done,
                               m68k_get_reg(NULL, M68K_REG_PC), m68k_get_reg(NULL, M68K_REG_SR));
    }
#endif
    return done;
}

__attribute__((weak)) void rig_after_start(const void *rom) { (void)rom; }
__attribute__((weak)) void rig_sync_ram(void) {}
