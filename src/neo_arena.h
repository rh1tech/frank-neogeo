/*
 * frank-neogeo — the arena (neo_arena.S): 640x480 bytes of SRAM, the menus'
 * screen or the game's machine.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define NEO_UI_W 640
#define NEO_UI_H 480
extern uint8_t neo_arena[], neo_arena_end[];
#define NEO_ARENA_BYTES ((uint32_t)(neo_arena_end - neo_arena))

/* the game's memory in the arena to dst (NEO_ARENA_BYTES of PSRAM) or, dst
 * NULL, to the card, and back, around a menu; false: it could not */
bool neo_arena_game_out(uint8_t *dst);
void neo_arena_game_in(void);
