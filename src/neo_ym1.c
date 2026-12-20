/*
 * frank-neogeo — the YM2610 that makes the sound, on core 1 (GEO_YM_SPLIT).
 *
 * The chip of core 0 (src/geo/geo_ymfm.c) is only what the Z80 sees - its
 * timers, its ADPCM end flags, its registers - and logs each frame's writes,
 * resets and CSM key-ons with the sample they come before. Here a second
 * ymfm (the same sources compiled again with every symbol renamed: this file
 * and they take ymfm/ymfm_core1_rename.h with -include) replays a frame's log
 * over its samples and mixes them as geo_ymfm_exec does: the same sound as
 * the one chip makes, a frame later and off core 0.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef PICO_ON_DEVICE
#include "hardware/regs/addressmap.h"
#endif
#include "geo.h"
#include "geo_ymfm.h"
#include "geo_serial.h"
#include "neo_vpage.h"
#include "ymfm/ymfm_ssg.h"
#include "ymfm/ymfm.h"
#include "ymfm/ymfm_adpcm.h"
#include "ymfm/ymfm_fm.h"
#include "ymfm/ymfm_opn.h"

/* the names this file gives the rest of the firmware: not renamed */
#undef neo_ym1_init
void neo_ym1_init(void);
void neo_ym1_set_wrap(int w);
void neo_ym1_render(const uint32_t *log, unsigned n, unsigned nsamples, int16_t *out);
void neo_ym1_apply(uint32_t e);
void neo_ym1_sample(int16_t *lr);
void neo_ym1_voices(unsigned fm, bool ssg, bool adpcm_a, bool adpcm_b);
void neo_ym1_state_load(uint8_t *st);

#ifdef PICO_ON_DEVICE
#define YM1_HOT __attribute__((section(".time_critical.ym1")))   /* core 1's: SRAM */
#else
#define YM1_HOT
#endif

static romdata_t *rd;

/* ---- what this ymfm asks of its host (renamed: c1_ymfm_*) ---- */

/* the samples (flash or PSRAM) through the XIP's uncached, non-allocating
 * window, 8 bytes at a time into a few lines of SRAM: read in order, they
 * leave the XIP cache - which core 0 lives on - alone */
#define VLINES 16u
static uintptr_t vtag[VLINES];
static uint8_t vline[VLINES][8] __attribute__((aligned(8)));

YM1_HOT static uint8_t vread(const uint8_t *base, uint32_t address) {
    uintptr_t a = (uintptr_t)(base + address);
#ifdef PICO_ON_DEVICE
    if ((a >> 26) == (XIP_BASE >> 26))
        a += XIP_NOCACHE_NOALLOC_BASE - XIP_BASE;
#endif
    const uintptr_t t = a >> 3;
    const unsigned i = (unsigned)(t ^ (t >> 4)) % VLINES;
    if (vtag[i] != t + 1) {
        const uint32_t *w = (const uint32_t *)(t << 3);
        uint32_t *d = (uint32_t *)vline[i];
        d[0] = w[0], d[1] = w[1];
        vtag[i] = t + 1;
    }
    return vline[i][a & 7];
}

#ifdef GEO_PAGETRACE
void geo_pagetrace(int kind, uint32_t offset);
#endif
YM1_HOT uint8_t ymfm_external_read(uint32_t type, uint32_t address) {
#ifdef GEO_PAGETRACE
    geo_pagetrace(type == ACCESS_ADPCM_A ? 1 : 2, address);
#endif
    switch (type) {
        case ACCESS_ADPCM_A:
            if (address > rd->v1sz) return 0;
            if (neo_vp_flash && address >= neo_vp_flash) return neo_vpage_byte(address);   /* paged in (neo_vpage.c) */
            return vread(rd->v1, address);
        case ACCESS_ADPCM_B: {
            if (address > rd->v2sz) return 0;
            const uint32_t o = (uint32_t)(rd->v2 - rd->v1) + address;   /* in the V ROMs */
            if (neo_vp_flash && o >= neo_vp_flash) return neo_vpage_byte(o);
            return vread(rd->v2, address);
        }
        default: return 0;
    }
}
void ymfm_external_write(uint32_t type, uint32_t address, uint8_t data) { (void)type, (void)address, (void)data; }
void ymfm_sync_mode_write(uint8_t data) { fm_engine_mode_write(data); }
void ymfm_sync_check_interrupts(void) { fm_engine_check_interrupts(); }
void ymfm_set_timer(uint32_t tnum, int32_t duration) { (void)tnum, (void)duration; }   /* core 0's */
void ymfm_set_busy_end(uint32_t clocks) { (void)clocks; }
bool ymfm_is_busy(void) { return false; }
void ymfm_update_irq(bool asserted) { (void)asserted; }   /* the Z80's interrupt is core 0's */

/* ---- the firmware's ---- */

void neo_ym1_init(void) {
    rd = geo_romdata_ptr();
    for (unsigned i = 0; i < VLINES; i++) vtag[i] = 0;
    ym2610_init();
    ym2610_set_fidelity(OPN_FIDELITY_MED);
    fm_engine_init();
    ym2610_reset();
}

void neo_ym1_set_wrap(int w) { adpcm_a_set_accum_wrap(w); }

/* a loaded state's chip into this one too (st: the state, from where
 * geo_ymfm_state_load found the chip's part) */
extern size_t geo_ymfm_state_at;
extern unsigned geo_ymfm_state_ver;
void neo_ym1_state_load(uint8_t *st) {
    geo_serial_seek(geo_ymfm_state_at);
    opn_state_load(st);
    adpcm_state_load(st);
    ssg_state_load(st);
    if (geo_ymfm_state_ver >= 0x03)
        ym2610_resampler_state_load(st);
}

static inline int16_t mix(int32_t a, int32_t b) {
    const int32_t s = a + b;
    return (int16_t)(s >= 32767 ? 32767 : s <= -32768 ? -32768 : s);
}

/* a log entry (geo_ymfm.h's GEO_YMLOG_*) on this chip */
YM1_HOT void neo_ym1_apply(uint32_t e) {
    switch (GEO_YMLOG_KIND(e)) {
        case GEO_YMLOG_WRITE: ym2610_write(GEO_YMLOG_OFFSET(e), (uint8_t)GEO_YMLOG_DATA(e)); break;
        case GEO_YMLOG_RESET: ym2610_reset(); break;
        case GEO_YMLOG_CSM: fm_engine_timer_expired(0); break;
    }
}

/* the next sample, left and right, mixed as geo_ymfm_exec does */
extern uint8_t ym2610_fm_on, ym2610_adpcm_a_on, ym2610_adpcm_b_on;   /* (renamed: this chip's) */
static uint8_t ssg_on = 1;

/* the voices heard: FM 1-4 (bits 0-3), the SSG, ADPCM-A, ADPCM-B */
void neo_ym1_voices(unsigned fm, bool ssg, bool adpcm_a, bool adpcm_b) {
    /* the YM2610's FM channels are the OPNB's 1, 2, 4 and 5 */
    ym2610_fm_on = (uint8_t)((fm & 1) << 1 | (fm & 2) << 1 | (fm & 4) << 2 | (fm & 8) << 2);
    ssg_on = ssg;
    ym2610_adpcm_a_on = adpcm_a ? 0x3f : 0;
    ym2610_adpcm_b_on = adpcm_b;
}

YM1_HOT void neo_ym1_sample(int16_t *lr) {
    int32_t o[3];
    ym2610_generate(o);
    if (!ssg_on) o[2] = 0;
    lr[0] = mix(o[0], o[2]);
    lr[1] = mix(o[1], o[2]);
}

/* a frame at once (tools/nc_host.c); the board's core 1 goes a few samples at a time */
void neo_ym1_render(const uint32_t *log, unsigned n, unsigned nsamples, int16_t *out) {
    unsigned k = 0;
    for (unsigned s = 0; s < nsamples; s++) {
        for (; k < n && GEO_YMLOG_SAMPLE(log[k]) <= s; k++) neo_ym1_apply(log[k]);
        neo_ym1_sample(out + 2 * s);
    }
    /* what is left (written after the frame's last sample): before the next frame's first */
    for (; k < n; k++) neo_ym1_apply(log[k]);
}
