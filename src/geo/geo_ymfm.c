/*
Copyright (c) 2022-2026 Rupert Carmichael
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ymfm/ymfm.h"
#include "ymfm/ymfm_opn.h"

#include "geo.h"
#include "geo_serial.h"
#include "geo_ymfm.h"
#include "geo_z80.h"
#include "geo_serial.h"

#ifdef GEO_YM_SPLIT
#define SIZE_YMBUF 2 // frank-neogeo: no samples made here (neo_ym1.c's)
#else
#define SIZE_YMBUF 2048
#endif
#define DIVISOR 144 // 144 for medium fidelity, 16 for high

static romdata_t *romdata = NULL;

static int16_t ymbuf[SIZE_YMBUF];
static size_t bufpos;
static int32_t busytimer;
static int32_t timer[2];
static int32_t output[3];

#ifdef GEO_YM_SPLIT
/* frank-neogeo: the chip here makes no sound (ym2610_status_only: only what
   the Z80 sees); each frame's writes, resets and CSM key-ons go to the chip
   of core 1 with the sample they come before (geo_ymfm_take_log) */
#ifdef PICO_ON_DEVICE
__attribute__((section(".psram_bss")))   /* frank-neogeo: a few hundred writes a frame: PSRAM is enough */
#endif
static uint32_t ymlog[GEO_YMLOG_MAX];
static unsigned ymlog_n, ymlog_lost;
static unsigned samples;   /* this frame's so far */

static inline void ymlog_put(uint32_t e) {
    if (ymlog_n < GEO_YMLOG_MAX)
        ymlog[ymlog_n++] = e;
    else
        ymlog_lost++;
}

const uint32_t *geo_ymfm_take_log(unsigned *n, unsigned *nsamples) {
    *n = ymlog_n;
    *nsamples = samples;
    ymlog_n = 0;
    samples = 0;
    return ymlog;
}

unsigned geo_ymfm_log_lost(void) { return ymlog_lost; }
#endif

/* frank-neogeo: the Z80's writes to the chip (geo_z80.c) */
#ifdef GEO_Z80EVT
#include <stdio.h>
extern unsigned long geo_z80_total;
#endif
void geo_ymfm_write(uint32_t offset, uint8_t data) {
#ifdef GEO_Z80EVT
    fprintf(stderr, "z80evt %lu ymw %u %02x\n", geo_z80_total, offset, data);
#endif
#ifdef GEO_YM_SPLIT
    ymlog_put(GEO_YMLOG_ENTRY(samples, GEO_YMLOG_WRITE, offset, data));
#endif
    ym2610_write(offset, data);
}

uint8_t ymfm_external_read(uint32_t type, uint32_t address) {
    switch (type) {
        case ACCESS_ADPCM_A:
            return address > romdata->v1sz ? 0 : romdata->v1[address];
        case ACCESS_ADPCM_B:
            return address > romdata->v2sz ? 0 : romdata->v2[address];
        default:
            return 0;
    }
}

void ymfm_external_write(uint32_t type, uint32_t address, uint8_t data) {
    if (type || address || data) { }
}

void ymfm_sync_mode_write(uint8_t data) {
    fm_engine_mode_write(data);
}

void ymfm_sync_check_interrupts(void) {
    fm_engine_check_interrupts();
}

void ymfm_set_timer(uint32_t tnum, int32_t duration) {
    timer[tnum] = duration;
}

void ymfm_set_busy_end(uint32_t clocks) {
    // Store full-resolution busy duration
    busytimer += clocks;
}

bool ymfm_is_busy(void) {
    return busytimer > 0;
}

void ymfm_update_irq(bool asserted) {
    asserted ? geo_z80_assert_irq(0) : geo_z80_clear_irq();
}

/* frank-neogeo: the samples to the next timer expiry (the only way the chip
   raises the Z80's IRQ unprompted): 1 = at the next sample; ~0u: none runs */
unsigned geo_ymfm_samples_to_timer(void) {
    unsigned s = ~0u;
    for (int i = 0; i < 2; ++i) {
        if (timer[i] < 0)
            continue;
        const unsigned k = timer[i] <= 0 ? 1 : ((unsigned)timer[i] + DIVISOR - 1) / DIVISOR;
        if (k < s)
            s = k;
    }
    return s;
}

static inline void geo_ymfm_timer_tick(void) {
    if (busytimer > 0) {
        busytimer -= DIVISOR;
        if (busytimer < 0)
            busytimer = 0;
    }

    for (int i = 0; i < 2; ++i) {
        if (timer[i] < 0)
            continue;
        timer[i] -= DIVISOR;
        if (timer[i] <= 0) {
#ifdef GEO_YM_SPLIT
            if (i == 0 && opn_registers_csm())   /* its key-on, for the chip that makes the sound */
                ymlog_put(GEO_YMLOG_ENTRY(samples, GEO_YMLOG_CSM, 0, 0));
#endif
            fm_engine_timer_expired(i);
        }
    }
}

// Grab the pointer to the buffer
int16_t* geo_ymfm_get_buffer(void) {
    bufpos = 0;
    return &ymbuf[0];
}

// Initialize the YM2610
void geo_ymfm_init(void) {
#ifdef GEO_YM_SPLIT
    ym2610_status_only = 1;
#endif
    ym2610_init();
    ym2610_set_fidelity(OPN_FIDELITY_MED);
    fm_engine_init();
    romdata = geo_romdata_ptr();
}

// Perform a reset - required at least once before clocking
void geo_ymfm_reset(void) {
#ifdef GEO_YM_SPLIT
    ymlog_put(GEO_YMLOG_ENTRY(samples, GEO_YMLOG_RESET, 0, 0));
#endif
    ym2610_reset();
}

// Mix FM and SSG channels while maintaining a value within the int16_t range
static inline int16_t mix(int32_t samp0, int32_t samp1) {
    if (samp0 + samp1 >= 32767)
        return 32767;
    else if (samp0 + samp1 <= -32768)
        return -32768;
    return samp0 + samp1;
}

// Clock the YM2610
size_t geo_ymfm_exec(void) {
    geo_ymfm_timer_tick();
    ym2610_generate(output);
#ifdef GEO_YM_SPLIT
    samples++;
    return 1;
#endif

    // Mix stereo FM/ADPCM output (0,1) with mono SSG output (2)
    ymbuf[bufpos++] = mix(output[0], output[2]);
    ymbuf[bufpos++] = mix(output[1], output[2]);

    return 1;
}

// Hacks
void geo_ymfm_adpcm_wrap(int w) {
    adpcm_a_set_accum_wrap(w);
}

// States
/* frank-neogeo: where the chip's own state began in the last state loaded,
   for the copy of it that makes the sound (neo_ym1_state_load) */
size_t geo_ymfm_state_at;
unsigned geo_ymfm_state_ver;

void geo_ymfm_state_load(uint8_t *st, unsigned ver) {
    busytimer = geo_serial_pop32(st);
    if (ver == 0x00) {
        busytimer *= DIVISOR; // Best effort
        geo_serial_pop32(st); // Empty, was busyfrac
    }
    timer[0] = geo_serial_pop32(st);
    timer[1] = geo_serial_pop32(st);
    geo_ymfm_state_at = geo_serial_tell(), geo_ymfm_state_ver = ver; // frank-neogeo: (neo_ym1.c)
    opn_state_load(st);
    adpcm_state_load(st);
    ssg_state_load(st);
    if (ver >= 0x03) // Added in state version 0x03
        ym2610_resampler_state_load(st);
}

void geo_ymfm_state_save(uint8_t *st) {
    geo_serial_push32(st, busytimer);
    geo_serial_push32(st, timer[0]);
    geo_serial_push32(st, timer[1]);
    opn_state_save(st);
    adpcm_state_save(st);
    ssg_state_save(st);
    ym2610_resampler_state_save(st);
}
