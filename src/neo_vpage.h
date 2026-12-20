/*
 * frank-neogeo — the samples of a game too big for the flash, paged in from
 * the card (neo_vpage.c).
 *
 * The first neo_vp_flash bytes of the V ROMs are in flash as before; the
 * rest come in 4 KB pages through a cache in the PSRAM. Core 1's chip reads
 * them (neo_vpage_byte): a page not in yet reads as silence and is asked
 * for, the page after it too, ahead of the playing. Core 0, at each frame's
 * end before core 1 takes its log, reads the ADPCM key-ons in it and loads
 * their samples' first pages, then the pages core 1 asked for: core 1 plays
 * a frame later, so a sample started this frame is there when it is played.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define NEO_VPAGE_SHIFT 12u   /* 4 KB pages */

/* 0: no paging (all of the samples in place) */
extern uint32_t neo_vp_flash;

/* reads one page of the samples from the card: (offset in the V ROMs, where, bytes) */
typedef bool (*neo_vpage_read_fn)(uint32_t v_offset, void *dst, uint32_t n);

/* the samples' vsz bytes, the first flash_bytes in flash; a cache of slots
 * pages in PSRAM at cache; tab and the slots' tables from alloc (SRAM where
 * it can); v2_at: where V2 (ADPCM-B's) starts in them */
bool neo_vpage_setup(uint32_t vsz, uint32_t flash_bytes, uint32_t v2_at, uint8_t *cache, unsigned slots,
                     void *(*alloc)(uint32_t n), neo_vpage_read_fn read);
void neo_vpage_off(void);

/* core 1: the byte at offset o of the V ROMs, o >= neo_vp_flash */
uint8_t neo_vpage_byte(uint32_t o);

/* core 0, a frame's sound log before core 1 has it: its key-ons' pages, and
 * those core 1 asked for, loaded (at most a few: the rest the next frame) */
void neo_vpage_frame(const uint32_t *log, unsigned n);

/* ~C stat~ */
void neo_vpage_stat(void);
