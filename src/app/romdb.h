/*
 * frank-neogeo — what is known about a game: the facts its .neo header
 * gives (TerraOnion's NeoBuilder format: name, manufacturer, year, genre,
 * NGH number, the ROMs' sizes); its box art from /neogeo/metadata.bin
 * (tools/mkmeta.py: libretro's thumbnails, found by the header's title).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "ui/art.h"

typedef struct {
    bool known;   /* the header was read */
    char title[96];
    char year[8];
    char publisher[64];
    char genre[80];
    char players[12];
    char desc[1200];
} rom_info_t;

void romdb_init(void);
/* a .neo file's facts; false (info->known false) when it is none */
bool romdb_info_path(const char *path, rom_info_t *info);
/* The box art; false: none (no metadata.bin, or no cover for the game) */
bool romdb_cover_path(const char *path, art_t *art);
