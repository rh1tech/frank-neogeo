/*
 * frank-neogeo — the 640x480 arena (neo_arena.h): the menus' frame buffer
 * (640 x 480 colour numbers), or while a game runs the machine's biggest
 * blocks of SRAM: the picture, the 68000's RAM, the LSPC's state, the
 * palette and the 68000's dispatch cache. Laid out here so the order is
 * fixed; around a menu over a paused game they are put aside in PSRAM.
 * The sizes are checked against the C types in neo_arena.c. The PIO build
 * adds its picture's tables to the game's blocks and the 640x480 mode's
 * line symbols to the menus' screen (neo_arena.h).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "neo_arena.h"
/* the blocks below, in all (the padding to UI_BYTES is reckoned here: as's
 * label sums are not constant in a .if, and its true is -1) */
#define GAME_BLOCKS (304 * 224 * 2 + 0x10000 + 86040 + 0x2000 * 2 + 512 * 8)
#if NEO_VIDEO_PIO
#define UI_BYTES (640 * 480 + NEO_UI_HIRES_BYTES)
#define GAME_BYTES (GAME_BLOCKS + NEO_PIO_BYTES)
#else
#define UI_BYTES (640 * 480)
#define GAME_BYTES GAME_BLOCKS
#endif
    .section .bss.neo_arena, "aw", %nobits
    .balign 8
    .global neo_arena, neo_fb, geo_m68k_ram, lspc, palette_normal, m68k_dc, neo_arena_used, neo_arena_end
neo_arena:
neo_fb:          .space 304 * 224 * 2      /* neo_video.h NEO_W x NEO_H, BGR555 */
geo_m68k_ram:    .space 0x10000            /* geo_m68k.c's work RAM */
lspc:            .space 86040              /* geo_lspc.c's lspc_t (neo_arena.c checks it) */
    .balign 4
palette_normal:  .space 0x2000 * 2         /* geo_lspc.c */
m68k_dc:         .space 512 * 8            /* m68kcpu.c's dispatch cache */
#if NEO_VIDEO_PIO
    .global neo_pio
    .balign 4
neo_pio:         .space NEO_PIO_BYTES      /* neo_video.c's pio_mem_t */
#endif
neo_arena_used:
#if UI_BYTES > GAME_BYTES
    .space UI_BYTES - GAME_BYTES
#endif
neo_arena_end:
