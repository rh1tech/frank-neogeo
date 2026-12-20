/*
 * frank-neogeo — the arena (neo_arena.h, neo_arena.S): its blocks checked
 * against the C types, and the game's memory put aside around a menu.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "neo_arena.h"

#include <string.h>

#include "frank/platform.h"
#include "geo.h"
#include "geo_lspc.h"
#include "neo_video.h"

extern uint16_t neo_fb[], palette_normal[];
extern uint8_t geo_m68k_ram[];
extern lspc_t lspc;
_Static_assert(sizeof(lspc_t) == 86040, "neo_arena.S: the LSPC's size");
_Static_assert(NEO_W * NEO_H * 2 == 304 * 224 * 2, "neo_arena.S: the picture's size");

static uint8_t *aside;   /* PSRAM: the game's memory while a menu is shown */
static bool out;

bool neo_arena_game_out(void) {
    if (out) return true;
    if (!aside) aside = frank_psram_malloc(NEO_ARENA_BYTES);
    if (!aside) return false;
    memcpy(aside, neo_arena, NEO_ARENA_BYTES);
    out = true;
    return true;
}

void neo_arena_game_in(void) {
    if (!out) return;
    memcpy(neo_arena, aside, NEO_ARENA_BYTES);
    out = false;
}

/* the PSRAM for it taken early, before a game's cache takes the rest */
void neo_arena_reserve(void) {
    if (!aside) aside = frank_psram_malloc(NEO_ARENA_BYTES);
}
