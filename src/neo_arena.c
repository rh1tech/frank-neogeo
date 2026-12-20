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

#include "ff.h"

#define ASIDE_FILE "/neogeo/saves/arena.tmp"   /* where it goes when PSRAM has no room */
static uint8_t *aside;   /* PSRAM, or NULL: the card */
static bool out;

extern uint8_t neo_arena_used[];

void *neo_arena_spare(uint32_t n) {
    static uint8_t *next = neo_arena_used;
    uint8_t *p = (uint8_t *)(((uintptr_t)next + 3) & ~(uintptr_t)3);
    if (p + n > neo_arena_end) return NULL;
    next = p + n;
    return p;
}

bool neo_arena_game_out(uint8_t *dst) {
    if (out) return true;
    aside = dst;
    if (dst) {
        memcpy(dst, neo_arena, NEO_ARENA_BYTES);
    } else {
        f_mkdir("/neogeo/saves");
        FIL f;
        UINT bw = 0;
        if (f_open(&f, ASIDE_FILE, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return false;
        const bool ok = f_write(&f, neo_arena, NEO_ARENA_BYTES, &bw) == FR_OK && bw == NEO_ARENA_BYTES;
        f_close(&f);
        if (!ok) return false;
    }
    out = true;
    return true;
}

void neo_arena_game_in(void) {
    if (!out) return;
    if (aside) {
        memcpy(neo_arena, aside, NEO_ARENA_BYTES);
    } else {
        FIL f;
        UINT br = 0;
        if (f_open(&f, ASIDE_FILE, FA_READ) == FR_OK) {
            f_read(&f, neo_arena, NEO_ARENA_BYTES, &br);
            f_close(&f);
        }
    }
    out = false;
}
