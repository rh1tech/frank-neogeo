/*
 * frank-neogeo — the games on the card and a game's start (neo_game.c).
 *
 * A game is its optimized copy, <set>.NGO (pico-neogeo's ngo.h: the regions
 * in the form the core takes them), in /neogeo or /neogeo/<set>/. Its
 * regions go into PSRAM, the most read first; what does not fit goes into
 * flash after the firmware, written once (the board restarts after it).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define NEO_DIR "/neogeo"
#define NEO_BIOS_DIR NEO_DIR "/bios"
#define NEO_LAST NEO_DIR "/last.txt"   /* the game started last: started at power on */
#define NEO_MAX_GAMES 128

typedef struct {
    char set[16];
    char path[96];     /* its .NGO */
    char title[64];
    uint32_t bytes;    /* all its regions */
} neo_game_t;

/* the PSRAM the machine keeps (its cold video RAM, palette RAM, the BIOS) and
 * the BIOS from the card; false: no UniBIOS (the reason printed) */
bool neo_game_boot(void);
/* the card's games; their number */
int neo_game_scan(void);
int neo_game_count(void);
const neo_game_t *neo_game(int i);
int neo_game_find(const char *set);   /* -1: not on the card */

/* g's regions in place and the machine started: NULL, else why not. A game
 * whose data must first be written into flash writes it and restarts the
 * board (it comes back to the same game: NEO_LAST). progress(done, total)
 * while it reads. */
const char *neo_game_start(int g, void (*progress)(const char *what, uint32_t done, uint32_t total));
int neo_game_running(void);   /* -1: none */
/* the running game's samples, for the synthesis (vb NULL: A's) */
void neo_game_samples(const uint8_t **va, uint32_t *va_size, const uint8_t **vb, uint32_t *vb_size);

/* the last game (NEO_LAST): its index, or -1 */
int neo_game_last(void);
void neo_game_set_last(int g);
