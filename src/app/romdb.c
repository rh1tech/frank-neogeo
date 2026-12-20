/*
 * frank-neogeo — a game's facts from its .neo header, its box art from
 * /neogeo/metadata.bin (romdb.h).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "romdb.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app/settings.h"
#include "ff.h"
#include "frank/platform.h"

#define META_FILE NEO_DIR "/metadata.bin"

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

/* ---- the box art: /neogeo/metadata.bin (tools/mkmeta.py) ---- */

static uint32_t nmeta;
static uint32_t *meta_index;   /* count * (name offset, cover offset), PSRAM */
static char *meta_names;       /* the names, each ended by a 0, PSRAM */
static bool meta_tried;

static void meta_init(void) {
    meta_tried = true;
    FIL f;
    if (f_open(&f, META_FILE, FA_READ) != FR_OK) return;
    uint8_t h[32];
    UINT got = 0;
    if (f_read(&f, h, sizeof h, &got) == FR_OK && got == sizeof h && !memcmp(h, "FNMN", 4) && (h[4] | h[5] << 8) == 1) {
        const uint32_t n = le32(h + 8), names = le32(h + 12);
        meta_index = n ? frank_psram_malloc(n * 8) : NULL;
        meta_names = names ? frank_psram_malloc(names + 1) : NULL;
        if (meta_index && meta_names && f_read(&f, meta_index, n * 8, &got) == FR_OK && got == n * 8 &&
            f_read(&f, meta_names, names, &got) == FR_OK && got == names) {
            meta_names[names] = 0;
            nmeta = n;
        }
    }
    f_close(&f);
    printf("romdb: %s: %lu covers\n", META_FILE, (unsigned long)nmeta);
}

/* metadata.bin's entry for a header's title: the first name that begins
 * with it, as tools/mkmeta.py compares them (libretro's replaced
 * characters as _, case ignored); -1: none */
static int meta_find(const char *title) {
    char t[sizeof ((rom_info_t *)0)->title];
    size_t l = 0;
    for (const char *p = title; *p && l < sizeof t - 1; p++)
        t[l++] = strchr("&*/:`<>?\\|", *p) ? '_' : *p;
    t[l] = 0;
    if (!l) return -1;
    for (uint32_t i = 0; i < nmeta; i++)
        if (!strncasecmp(meta_names + meta_index[2 * i], t, l)) return (int)i;
    return -1;
}

/* a .neo file's header title (false: not a .neo) */
static bool neo_title(const char *path, char *title, int n) {
    FIL f;
    uint8_t h[96];
    UINT br = 0;
    if (f_open(&f, path, FA_READ) != FR_OK) return false;
    const bool ok = f_read(&f, h, sizeof h, &br) == FR_OK && br == sizeof h && !memcmp(h, "NEO\1", 4);
    f_close(&f);
    if (ok) field(title, n, h + 44, 33);
    return ok;
}

/* the full title of the game metadata.bin has for this one: its name up
 * to its other title (" _ ") or what follows in brackets, _ as / */
static void meta_title(char *title, int n) {
    if (!meta_tried) meta_init();
    const int e = meta_find(title);
    if (e < 0) return;
    const char *name = meta_names + meta_index[2 * e];
    int l = 0;
    while (name[l] && name[l] != '(' && name[l] != '[' && strncmp(name + l, " _ ", 3) && l < n - 1) {
        title[l] = name[l] == '_' ? '/' : name[l];
        l++;
    }
    while (l > 0 && title[l - 1] == ' ') l--;
    title[l] = 0;
}

/* len bytes at off of metadata.bin */
static bool meta_read(uint32_t off, void *buf, UINT len) {
    FIL f;
    if (f_open(&f, META_FILE, FA_READ) != FR_OK) return false;
    UINT got = 0;
    bool ok = f_lseek(&f, off) == FR_OK && f_read(&f, buf, len, &got) == FR_OK && got == len;
    f_close(&f);
    return ok;
}

bool romdb_cover_path(const char *path, art_t *art) {
    if (!meta_tried) meta_init();
    char title[sizeof ((rom_info_t *)0)->title];
    if (!nmeta || !neo_title(path, title, sizeof title)) return false;
    const int e = meta_find(title);
    const uint32_t at = e < 0 ? 0 : meta_index[2 * e + 1];
    uint8_t c[4];
    if (!at || !meta_read(at, c, sizeof c)) return false;
    const int n = c[0], w = c[1], ht = c[2];
    if (!n || n > ART_MAX_COLORS || !w || w > ART_MAX_W || !ht || ht > ART_MAX_H) return false;
    static uint8_t *buf;   /* the palette and the picture as stored: PSRAM */
    if (!buf) buf = frank_psram_malloc(ART_MAX_COLORS * 3 + ART_MAX_W * ART_MAX_H);
    if (!buf || !meta_read(at + 4, buf, (UINT)(n * 3 + w * ht))) return false;
    art->w = w, art->h = ht, art->ncolors = n;
    for (int i = 0; i < n; i++) art->pal[i] = (uint32_t)buf[3 * i] << 16 | buf[3 * i + 1] << 8 | buf[3 * i + 2];
    memcpy(art->px, buf + n * 3, (size_t)(w * ht));
    return true;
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
    meta_title(info->title, sizeof info->title);
    info->known = info->title[0] != 0;
    return info->known;
}
