/*
 * frank-neogeo — the memory clocks (see speed.h)
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "speed.h"

#include <stdio.h>
#include <stdlib.h>

#include "app/settings.h"
#include "frank/clocks.h"
#include "frank/platform.h"
#include "frank/psram.h"
#include "hardware/clocks.h"
#include "hardware/structs/qmi.h"
#include "hardware/watchdog.h"
#include "hardware/xip_cache.h"

/* watchdog scratch 3: frank-sdk keeps 0, 5 and 6, the boot ROM 4..7 after a
 * reset into BOOTSEL only; it lives through the watchdog's restart */
#define SCRATCH 3
#define TRYING 0x4E470001u   /* "NG": chosen clocks, the start not through yet */
#define SAFE_MHZ 66          /* the image's own (CMakeLists.txt FRANK_PSRAM_MHZ / FRANK_FLASH_MHZ) */

#define TEST_BYTES (256u * 1024u)

static bool defaults(void) { return g_set.psram == SET_PSRAM_DEFAULT && g_set.flash == SET_FLASH_DEFAULT; }

static void to_defaults(const char *why) {
    printf("clocks: %s: back to %u / %u MHz\n", why, set_psram_mhz[SET_PSRAM_DEFAULT],
           set_flash_mhz[SET_FLASH_DEFAULT]);
    settings_default_clocks();
    settings_save();
}

/* a pattern and its inverse over a block of the PSRAM, past the cache */
static bool psram_test(void) {
    uint32_t *buf = frank_psram_malloc(TEST_BYTES);
    if (!buf) return true;   /* nothing to test with */
    volatile uint32_t *u = (volatile uint32_t *)((uintptr_t)buf - FRANK_PSRAM_BASE + FRANK_PSRAM_NOCACHE);
    bool ok = true;
    for (uint32_t inv = 0; inv < 2 && ok; inv++) {
        for (unsigned i = 0; i < TEST_BYTES / 4; i++) u[i] = (i * 0x9E3779B9u + 0x5A5A0F0Fu) ^ -inv;
        for (unsigned i = 0; i < TEST_BYTES / 4 && ok; i++) ok = u[i] == ((i * 0x9E3779B9u + 0x5A5A0F0Fu) ^ -inv);
    }
    xip_cache_invalidate_range((uintptr_t)buf - XIP_BASE, TEST_BYTES);
    free(buf);
    return ok;
}

/* the memories' timing for the CPU clock as it is (504) */
static void set_clocks(unsigned psram, unsigned flash) {
    int rx = -1;   /* the rule; the board's tuned delay at its own clock and flash speed */
#if defined(FRANK_BOARD_FLASH_RXDELAY) && defined(FRANK_BOARD_FLASH_MHZ) && defined(FRANK_BOARD_CPU_MHZ)
    if (clock_get_hz(clk_sys) / 1000000u == FRANK_BOARD_CPU_MHZ && flash >= FRANK_BOARD_FLASH_MHZ)
        rx = FRANK_BOARD_FLASH_RXDELAY;
#endif
    xip_cache_clean_all();   /* nothing written back to the PSRAM at the new timing but new data */
    frank_flash_set_timing(clock_get_hz(clk_sys), flash, rx);
    frank_psram_retime(psram);
}

void speed_apply(void) {
    const uint32_t m = watchdog_hw->scratch[SCRATCH];
    watchdog_hw->scratch[SCRATCH] = 0;
    /* the steps the board can take (a setting from a faster board) */
    if (g_set.psram >= speed_psram_steps()) g_set.psram = (uint8_t)(speed_psram_steps() - 1);
    if (g_set.flash >= speed_flash_steps()) g_set.flash = (uint8_t)(speed_flash_steps() - 1);
    if (m == TRYING) {
        if (defaults()) {   /* (the defaults themselves: the safe clocks for this boot) */
            printf("clocks: the last start at the defaults did not finish: %u / %u MHz this time\n", SAFE_MHZ,
                   SAFE_MHZ);
            return;
        }
        to_defaults("the last start with the chosen clocks did not finish");
    }
    const unsigned psram = set_psram_mhz[g_set.psram], flash = set_flash_mhz[g_set.flash];
    watchdog_hw->scratch[SCRATCH] = TRYING;   /* a hang from here: the defaults next time */
    set_clocks(psram, flash);
    if (!psram_test()) {
        set_clocks(SAFE_MHZ, SAFE_MHZ);
        if (!defaults()) to_defaults("the PSRAM failed its test");
        else printf("clocks: the PSRAM failed its test at the defaults: %u / %u MHz\n", SAFE_MHZ, SAFE_MHZ);
        return;   /* (TRYING kept: a hang at the safe clocks is not the settings') */
    }
    char t[48];
    speed_text(t, sizeof t);
    printf("clocks: %s (CPU / PSRAM / flash)\n", t);
}

void speed_boot_done(void) {
    if (watchdog_hw->scratch[SCRATCH] == TRYING) watchdog_hw->scratch[SCRATCH] = 0;
}

void speed_text(char *out, size_t n) {
    const unsigned clk = clock_get_hz(clk_sys) / 1000000u;
    const unsigned pd = (qmi_hw->m[1].timing & QMI_M1_TIMING_CLKDIV_BITS) >> QMI_M1_TIMING_CLKDIV_LSB;
    const unsigned fd = (qmi_hw->m[0].timing & QMI_M0_TIMING_CLKDIV_BITS) >> QMI_M0_TIMING_CLKDIV_LSB;
    snprintf(out, n, "%u / %u / %u MHz", clk, pd ? clk / pd : 0, fd ? clk / fd : 0);
}

static int steps_to(const uint16_t *steps, int n, unsigned top) {
    int k = 0;
    while (k < n && steps[k] <= top) k++;
    return k ? k : 1;
}
int speed_psram_steps(void) {
#ifdef FRANK_BOARD_PSRAM_MHZ
    return steps_to(set_psram_mhz, PSRAM_STEPS, FRANK_BOARD_PSRAM_MHZ);
#else
    return PSRAM_STEPS;
#endif
}
int speed_flash_steps(void) {
#ifdef FRANK_BOARD_FLASH_MHZ
    return steps_to(set_flash_mhz, FLASH_STEPS, FRANK_BOARD_FLASH_MHZ);
#else
    return 1;
#endif
}
