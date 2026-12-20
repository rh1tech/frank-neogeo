/*
 * frank-neogeo — pads and keyboard (neo_input.h).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "neo_input.h"

#include <stdlib.h>
#include <string.h>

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

/* a pad's bits as a player's NG_IN_* (player 1's places) */
static uint32_t pad_bits(uint32_t p) {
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

static uint32_t keyboard_bits(void) {
    static const struct { uint8_t key; uint32_t bit; } keys[] = {
        {KEY_UP, NG_IN_UP}, {KEY_DOWN, NG_IN_DOWN}, {KEY_LEFT, NG_IN_LEFT}, {KEY_RIGHT, NG_IN_RIGHT},
        {KEY_Z, NG_IN_A}, {KEY_X, NG_IN_B}, {KEY_C, NG_IN_C}, {KEY_V, NG_IN_D},
        {KEY_A, NG_IN_A}, {KEY_S, NG_IN_B}, {KEY_D, NG_IN_C}, {KEY_F, NG_IN_D},
        {KEY_ENTER, NG_IN_START1}, {KEY_LSHIFT, NG_IN_SELECT1}, {KEY_RSHIFT, NG_IN_SELECT1},
        {KEY_TAB, NG_IN_SELECT1}, {KEY_5, NG_IN_COIN1},
    };
    uint32_t j = 0;
    for (unsigned i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (frank_input_key_held(keys[i].key)) j |= keys[i].bit;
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

uint32_t neo_input_frame(void) {
    const uint32_t p1 = frank_input_pad_nes(0) | frank_input_pad_usb_n(0) | neo_input_injected();
    const uint32_t p2 = frank_input_pad_nes(1) | frank_input_pad_usb_n(1);
    return no_opposites(pad_bits(p1) | keyboard_bits() | as_p2(pad_bits(p2)));
}
