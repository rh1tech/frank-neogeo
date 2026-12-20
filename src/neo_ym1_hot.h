/*
 * frank-neogeo — core 1's YM2610 (neo_ym1.c): its hot functions in SRAM.
 *
 * Declared again here with a section, before the ymfm source they are in
 * is compiled the second time (CMakeLists.txt's ym1_*.c, with the names
 * renamed): core 1 then runs them out of SRAM, not out of the XIP cache
 * that core 0 depends on. The chip of core 0 keeps its own in flash.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include <stdint.h>

#ifdef PICO_ON_DEVICE
#define YM1_HOT __attribute__((section(".time_critical.ym1")))
#define YM1_HOT_DEF YM1_HOT   /* on the definitions marked in the sources */
#else
#define YM1_HOT
#endif
YM1_HOT uint32_t fm_engine_clock(uint32_t chanmask);
YM1_HOT int32_t opn_registers_clock_noise_and_lfo(void);
YM1_HOT void ym2610_generate(int32_t *output);
YM1_HOT void ssg_engine_clock(void);
YM1_HOT void ssg_engine_output(int32_t *output);
YM1_HOT uint32_t adpcm_a_engine_clock(uint32_t chanmask);
YM1_HOT void adpcm_a_engine_output(int32_t *output, uint32_t chanmask);
YM1_HOT void adpcm_b_engine_clock(void);
YM1_HOT void adpcm_b_engine_output(int32_t *output, uint32_t rshift);
#ifdef YM1_OPN
YM1_HOT static void ssg_resampler_resample_2_9(int32_t *output);
#endif
