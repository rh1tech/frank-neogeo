/*
 * frank-neogeo — a game's facts from its .neo header (romdb.h).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "romdb.h"

#include <stdio.h>
#include <string.h>

#include "ff.h"

void romdb_init(void) {}

/* NeoBuilder's genre numbers */
static const char *const genres[] = {"Other", "Action", "Beat 'em up", "Sports", "Driving", "Platformer",
                                     "Mahjong", "Shooter", "Quiz", "Fighting", "Puzzle"};

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

/* a header's fixed-width text field: trailing blanks and NULs off */
static void field(char *out, int n, const uint8_t *p, int len) {
    int l = len < n - 1 ? len : n - 1;
    memcpy(out, p, (size_t)l);
    out[l] = 0;
    while (l > 0 && (out[l - 1] == ' ' || out[l - 1] == 0)) out[--l] = 0;
}

bool romdb_info_path(const char *path, rom_info_t *info) {
    memset(info, 0, sizeof *info);
    FIL f;
    uint8_t h[96];
    UINT br = 0;
    if (f_open(&f, path, FA_READ) != FR_OK) return false;
    const bool ok = f_read(&f, h, sizeof h, &br) == FR_OK && br == sizeof h && !memcmp(h, "NEO\1", 4);
    const FSIZE_t size = f_size(&f);
    f_close(&f);
    if (!ok) return false;
    field(info->title, sizeof info->title, h + 44, 33);
    field(info->publisher, sizeof info->publisher, h + 77, 17);
    const uint32_t year = le32(h + 28), genre = le32(h + 32), ngh = le32(h + 40);
    if (year) snprintf(info->year, sizeof info->year, "%u", (unsigned)year);
    snprintf(info->genre, sizeof info->genre, "%s",
             genre < sizeof genres / sizeof genres[0] ? genres[genre] : genres[0]);
    const uint32_t p = le32(h + 4), v = le32(h + 16) + le32(h + 20), c = le32(h + 24);
    char n[16] = "";
    if (ngh) snprintf(n, sizeof n, "NGH %03X. ", (unsigned)ngh);
    snprintf(info->desc, sizeof info->desc, "%s%u MB in all: program %u KB, samples %u KB, sprites %u KB.", n,
             (unsigned)((size + (1u << 19)) >> 20), (unsigned)(p >> 10), (unsigned)(v >> 10), (unsigned)(c >> 10));
    info->known = info->title[0] != 0;
    return info->known;
}

bool romdb_cover_path(const char *path, art_t *art) {
    (void)path, (void)art;
    return false;
}
