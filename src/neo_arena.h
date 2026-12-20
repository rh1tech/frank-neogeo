/*
 * frank-neogeo — the arena (neo_arena.S): 640x480 bytes of SRAM, the menus'
 * screen or the game's machine.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#define NEO_UI_W 640
#define NEO_UI_H 480
/* PIO HDMI (NEO_VIDEO_PIO): the picture's colour tables (neo_video.c), and
 * behind the menus' screen the 640x480 mode's line symbols (hdmi_pio's
 * hires_full_t, lent: frank_video_hires_memory) */
#define NEO_PIO_BYTES 8960
#define NEO_UI_HIRES_BYTES 27200

#ifndef __ASSEMBLER__
#include <stdbool.h>
#include <stdint.h>

extern uint8_t neo_arena[], neo_arena_end[];
#define NEO_ARENA_BYTES ((uint32_t)(neo_arena_end - neo_arena))

/* SRAM for the game's own tables from the arena's bytes past its blocks
 * (the PIO build's: those the menus' 640x480 mode lends hdmi_pio), put
 * aside and back with them around a menu; NULL: none left. Only before the
 * game runs and while it does: the menus overwrite it. */
void *neo_arena_spare(uint32_t n);

/* the game's memory in the arena to dst (NEO_ARENA_BYTES of PSRAM) or, dst
 * NULL, to the card, and back, around a menu; false: it could not */
bool neo_arena_game_out(uint8_t *dst);
void neo_arena_game_in(void);
#endif
