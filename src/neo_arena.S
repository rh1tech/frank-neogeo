/*
 * frank-neogeo — the 640x480 arena (neo_arena.h): the menus' frame buffer
 * (640 x 480 colour numbers), or while a game runs the machine's biggest
 * blocks of SRAM: the picture, the 68000's RAM, the LSPC's state, the
 * palette and the 68000's dispatch cache. Laid out here so the order is
 * fixed; around a menu over a paused game they are put aside in PSRAM.
 * The sizes are checked against the C types in neo_arena.c.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
    .section .bss.neo_arena, "aw", %nobits
    .balign 8
    .global neo_arena, neo_fb, geo_m68k_ram, lspc, palette_normal, m68k_dc, neo_arena_end
neo_arena:
neo_fb:          .space 304 * 224 * 2      /* neo_video.h NEO_W x NEO_H, BGR555 */
geo_m68k_ram:    .space 0x10000            /* geo_m68k.c's work RAM */
lspc:            .space 86040              /* geo_lspc.c's lspc_t (neo_arena.c checks it) */
    .balign 4
palette_normal:  .space 0x2000 * 2         /* geo_lspc.c */
m68k_dc:         .space 512 * 8            /* m68kcpu.c's dispatch cache */
neo_arena_used:
    .space (640 * 480 > (neo_arena_used - neo_arena)) * (640 * 480 - (neo_arena_used - neo_arena))
neo_arena_end:
