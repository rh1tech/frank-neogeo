/*
 * frank-neogeo — the 68000 benchmark: frank-genesis's Musashi (Gwenesis's,
 * Genesis Plus GX's line; const tables), on the rig's bus (RIG_NG_BUS).
 * Its API is not stock Musashi's: it runs to an absolute count of master
 * cycles (7 a 68000 cycle) and has no CPU argument; here are the stock calls
 * the machine makes, on top of it (its own built renamed gpx_*).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
/* the Genesis Musashi's header, its calls under the names its build gives them */
#define m68k_init gpx_m68k_init
#define m68k_pulse_reset gpx_m68k_pulse_reset
#define m68k_get_reg gpx_m68k_get_reg
#define m68k_set_reg gpx_m68k_set_reg
#define m68k_set_irq gpx_m68k_set_irq
#define m68k_cycles_run gpx_m68k_cycles_run
#define m68k_end_timeslice gpx_m68k_end_timeslice
#include "m68k.h"
#undef m68k_init
#undef m68k_pulse_reset
#undef m68k_get_reg
#undef m68k_set_reg
#undef m68k_set_irq
#undef m68k_cycles_run
#undef m68k_end_timeslice
#include "rig.h"

#define MUL 7


static unsigned slice_start;   /* m68k.cycles at the slice's start */

/* Each slice from 0: the count is 32-bit master cycles, which wrap after
 * 51 s at 12 MHz (frank-genesis takes a frame's off at each frame's end) */
int rig_execute(int cycles) {
    m68k.cycles = slice_start = 0;
    m68k_run((unsigned)cycles * MUL);
    return (int)(m68k.cycles / MUL);
}
const char *rig_name(void) { return "frank-genesis Musashi (Gwenesis / GPX)"; }

/* the stock calls the machine makes */
void m68k_init(void) { gpx_m68k_init(); }
void m68k_set_cpu_type(unsigned int t) { (void)t; }
void m68k_pulse_reset(void) { gpx_m68k_pulse_reset(); }
int m68k_cycles_run(void) { return (int)((m68k.cycles - slice_start) / MUL); }
void m68k_end_timeslice(void) { m68k.cycle_end = m68k.cycles; }
void m68k_set_irq(unsigned int level) { gpx_m68k_set_irq(level); }
unsigned int m68k_get_reg(void *ctx, int reg) { (void)ctx; return gpx_m68k_get_reg((m68k_register_t)reg); }
void m68k_set_reg(int reg, unsigned int v) { gpx_m68k_set_reg((m68k_register_t)reg, v); }

/* the Mega Drive's VDP acknowledges its interrupts; the Neo Geo's are autovectored */
int vdp_68k_irq_ack(int level) { (void)level; return (int)M68K_INT_ACK_AUTOVECTOR; }
unsigned short v_counter;
