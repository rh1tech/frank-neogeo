/*
 * frank-neogeo — pads and keyboard (neo_input.h).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "neo_input.h"

#include <stdlib.h>
#include <string.h>

#include "app/settings.h"
#include "frank/input.h"
#include "frank/platform.h"
#include "pico/stdlib.h"

/* ---- presses from the console (frank-genesis's ~C k NAME~): each held
 * 100 ms (or NAME:MS), the next 80 ms after its release ---- */

#define FRANK_PAD_COIN 0x80000000u   /* the console's own: the MVS's coin */
#define INJECT_MAX 32
static uint32_t inject_q[INJECT_MAX];
static uint16_t inject_ms[INJECT_MAX];
static int inject_head, inject_n;
static uint32_t inject_now;
static uint64_t inject_next;
static bool inject_down;

static void cmd_k(const char *a) {
    static const struct { const char *name; uint32_t bit; } names[] = {
        {"up", FRANK_PAD_UP}, {"down", FRANK_PAD_DOWN}, {"left", FRANK_PAD_LEFT}, {"right", FRANK_PAD_RIGHT},
        {"a", FRANK_PAD_WEST}, {"b", FRANK_PAD_SOUTH}, {"c", FRANK_PAD_NORTH}, {"d", FRANK_PAD_EAST},
        {"start", FRANK_PAD_START}, {"select", FRANK_PAD_SELECT}, {"coin", FRANK_PAD_COIN},
    };
    /* "a", "down down a", "start+select", "a:2000" (held 2 s) */
    char b[96];
    strncpy(b, a, sizeof b - 1);
    b[sizeof b - 1] = 0;
    char *save = NULL;
    for (char *w = strtok_r(b, " ", &save); w; w = strtok_r(NULL, " ", &save)) {
        uint32_t bits = 0;
        int ms = 100;
        char *colon = strchr(w, ':');
        if (colon) *colon = 0, ms = atoi(colon + 1);
        char *s2 = NULL;
        for (char *p = strtok_r(w, "+", &s2); p; p = strtok_r(NULL, "+", &s2))
            for (unsigned i = 0; i < sizeof names / sizeof names[0]; i++)
                if (!strcmp(p, names[i].name)) bits |= names[i].bit;
        if (bits && inject_n < INJECT_MAX) {
            const int at = (inject_head + inject_n++) % INJECT_MAX;
            inject_q[at] = bits;
            inject_ms[at] = (uint16_t)(ms < 20 ? 20 : ms > 10000 ? 10000 : ms);
        }
    }
}

uint32_t neo_input_injected(void) {
    const uint64_t t = time_us_64();
    if (t < inject_next) return inject_now;
    if (inject_down) {
        inject_now = 0;
        inject_down = false;
        inject_next = t + 80000;
    } else if (inject_n) {
        inject_now = inject_q[inject_head];
        inject_next = t + inject_ms[inject_head] * 1000ull;
        inject_head = (inject_head + 1) % INJECT_MAX;
        inject_n--;
        inject_down = true;
    }
    return inject_now;
}

void neo_input_init(void) {
    frank_console_add("k", cmd_k, "NAME...: press (up down left right a b c d start select coin; a+b; a:2000)");
}

/* the console's pad bits as player 1's NG_IN_* (fixed: the bench's scripts
 * press them, whatever the mapping) */
static uint32_t injected_bits(uint32_t p) {
    uint32_t j = 0;
    if (p & FRANK_PAD_UP) j |= NG_IN_UP;
    if (p & FRANK_PAD_DOWN) j |= NG_IN_DOWN;
    if (p & FRANK_PAD_LEFT) j |= NG_IN_LEFT;
    if (p & FRANK_PAD_RIGHT) j |= NG_IN_RIGHT;
    if (p & FRANK_PAD_WEST) j |= NG_IN_A;
    if (p & FRANK_PAD_SOUTH) j |= NG_IN_B;
    if (p & FRANK_PAD_NORTH) j |= NG_IN_C;
    if (p & FRANK_PAD_EAST) j |= NG_IN_D;
    if (p & FRANK_PAD_START) j |= NG_IN_START1;
    if (p & FRANK_PAD_SELECT) j |= NG_IN_SELECT1;
    if (p & FRANK_PAD_COIN) j |= NG_IN_COIN1;
    return j;
}

uint32_t neo_input_raw(int dev, int port) {
    switch (dev) {
    case DEV_PAD: return frank_input_pad_nes(port);
    case DEV_USB: return port < 0 ? frank_input_pad_usb() : frank_input_pad_usb_n(port);   /* -1: every pad */
    default: return 0;
    }
}

static bool held(int dev, int port, uint8_t m) {
    if (m == MAP_NONE) return false;
    if (dev == DEV_KBD) return frank_input_key_held(m);
    return (neo_input_raw(dev, port) >> m) & 1;
}

/* a device's inputs through its mapping, as player 1's NG_IN_* */
static uint32_t device_bits(int dev, int port) {
    static const uint32_t map_bit[MAP_COUNT] = {NG_IN_A, NG_IN_B, NG_IN_C, NG_IN_D, NG_IN_START1,
                                                NG_IN_SELECT1, NG_IN_COIN1, NG_IN_UP, NG_IN_DOWN,
                                                NG_IN_LEFT, NG_IN_RIGHT};
    uint32_t j = 0;
    for (int i = 0; i < MAP_COUNT; i++)
        if (held(dev, port, g_set.map[dev][i])) j |= map_bit[i];
    return j;
}

/* player 2's places: the direction and buttons a byte up, Start, Select and
 * the coin their own bits */
static uint32_t as_p2(uint32_t j) {
    uint32_t r = NG_IN_P2(j & 0xffu);
    if (j & NG_IN_START1) r |= NG_IN_START2;
    if (j & NG_IN_SELECT1) r |= NG_IN_SELECT2;
    if (j & NG_IN_COIN1) r |= NG_IN_COIN2;
    return r;
}

/* a D-pad cannot press opposite directions */
static uint32_t no_opposites(uint32_t j) {
    for (int p = 0; p < 2; p++) {
        const uint32_t ud = (NG_IN_UP | NG_IN_DOWN) << (8 * p), lr = (NG_IN_LEFT | NG_IN_RIGHT) << (8 * p);
        if ((j & ud) == ud) j &= ~ud;
        if ((j & lr) == lr) j &= ~lr;
    }
    return j;
}

/* what the inputs given to player n (0, 1) press, in player 1's places */
static uint32_t player_bits(int n) {
    const uint8_t me = (uint8_t)(PLAYER_1 + n);
    uint32_t j = 0;
    if (g_set.player[IN_NES1] == me) j |= device_bits(DEV_PAD, 0);
    if (g_set.player[IN_NES2] == me) j |= device_bits(DEV_PAD, 1);
    for (int u = 0; u < IN_USB_PADS; u++)
        if (g_set.player[IN_USB1 + u] == me) j |= device_bits(DEV_USB, u);
    if (g_set.player[IN_KBD] == me) j |= device_bits(DEV_KBD, 0);
    return j;
}

uint32_t neo_input_frame(void) {
    return no_opposites(player_bits(0) | injected_bits(neo_input_injected()) | as_p2(player_bits(1)));
}
