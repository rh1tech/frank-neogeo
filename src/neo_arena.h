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

/* the game's memory in the arena to PSRAM and back, around a menu; false:
 * no PSRAM for it */
bool neo_arena_game_out(void);
void neo_arena_game_in(void);
/* its PSRAM taken now (before a game's page cache takes the rest) */
void neo_arena_reserve(void);
