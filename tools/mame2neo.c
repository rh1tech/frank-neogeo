/*
 * frank-neogeo — a MAME set's zip as a NeoSD .neo file, through the core's
 * own loader (src/ng_host/ngmame.c), for running the same game on Geolith
 * (which takes .neo only) as a reference.
 *
 *   cc -O2 -Itools -Isrc/ng -Isrc/ng_host -Ithird_party/miniz -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES \
 *      tools/mame2neo.c src/ng_host/ngmame.c src/ng_host/ngo.c third_party/miniz/miniz.c -o mame2neo
 *   ./mame2neo androdun.zip androdun.neo
 * The header's NGH (Geolith's key to a cartridge's special board) from the
 * core's machine type or MAME's serials (tools/neo_ngh.h: tools/mkngh.py).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ng_games.h"
#include "ngmame.h"
#include "ngo.h"
#include "neo_ngh.h"

/* the .neo header's NGH: Geolith picks a cartridge's special board by it
 * (geo_neo.c). MAME's serials (tools/neo_ngh.h, tools/mkngh.py); for the
 * sets they leave out, the board Geolith keys by the core's machine type;
 * else 0 */
static uint32_t ngh_of(int g) {
    static const struct { uint8_t machine; uint32_t ngh; } boards[] = {
        {NG_M_JOCKEYGP, 0x008}, {NG_M_FATFUR2, 0x047}, {NG_M_IRRMAZE, 0x236}, {NG_M_KOF98, 0x242},
        {NG_M_KOF99, 0x251}, {NG_M_GAROU, 0x253}, {NG_M_KOF2000, 0x257}, {NG_M_MATRIM, 0x266},
        {NG_M_KOF2003, 0x271}, {NG_M_KOF10TH, 0x275},
    };
    for (unsigned i = 0; i < sizeof neo_ngh / sizeof neo_ngh[0]; i++)
        if (!strcmp(neo_ngh[i].set, ng_games[g].name)) return neo_ngh[i].ngh;
    for (unsigned i = 0; i < sizeof boards / sizeof boards[0]; i++)
        if (ng_games[g].machine == boards[i].machine) return boards[i].ngh;
    return 0;
}

/* ngo.c's .NGO maker packs with the old core's video code (src/ng); this
 * tool writes .neo, never .NGO: stand-ins, so it links alone */
__attribute__((weak)) void ng_c_pack(uint8_t *c, uint32_t size) { (void)c, (void)size; abort(); }
__attribute__((weak)) void ng_s_pack(uint8_t *s, uint32_t size) { (void)s, (void)size; abort(); }

static FILE *files[16];

static int fs_open(void *ctx, const char *path, uint32_t *size, uint32_t *stamp) {
    (void)ctx;
    for (int h = 0; h < 16; h++)
        if (!files[h]) {
            if (!(files[h] = fopen(path, "rb"))) return -1;
            struct stat st;
            stat(path, &st);
            *size = (uint32_t)st.st_size;
            *stamp = 0;
            return h;
        }
    return -1;
}

static int fs_read(void *ctx, int h, uint32_t ofs, void *buf, uint32_t n) {
    (void)ctx;
    return fseek(files[h], ofs, SEEK_SET) == 0 && fread(buf, 1, n, files[h]) == n;
}

static void fs_close(void *ctx, int h) {
    (void)ctx;
    fclose(files[h]);
    files[h] = NULL;
}

static int fs_list(void *ctx, const char *dir, void (*each)(void *, const char *, uint32_t, uint32_t), void *arg) {
    (void)ctx, (void)dir, (void)each, (void)arg;
    return 0;
}

static void *fs_alloc(uint32_t n) { return malloc(n); }

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "mame2neo SET.zip OUT.neo\n");
        return 2;
    }
    char set[64];
    const char *b = strrchr(argv[1], '/');
    snprintf(set, sizeof set, "%s", b ? b + 1 : argv[1]);
    if (strchr(set, '.')) *strchr(set, '.') = 0;
    int g = -1;
    for (int i = 0; i < NG_GAME_COUNT; i++)
        if (!strcmp(ng_games[i].name, set)) g = i;
    if (g < 0) {
        fprintf(stderr, "%s: not in the core's table\n", set);
        return 1;
    }
    const ngm_fs_t fs = {NULL, fs_open, fs_read, fs_close, fs_list, fs_alloc, free};
    const char *where[] = {argv[1]};
    char err[256] = "";
    ngm_t *m = ngm_open(&fs, ng_games[g].mame_first, ng_games[g].mame_count, ng_games[g].mame, where, 1, 0, err,
                        sizeof err);
    if (!m) {
        fprintf(stderr, "%s: %s\n", argv[1], err);
        return 1;
    }
    uint32_t size[NGO_REGIONS], stamp[NGO_REGIONS];
    ngm_sizes(m, size, stamp);
    /* .neo: P S M V1 V2 C, the header's sizes in that order */
    static const int order[] = {NGO_P, NGO_S, NGO_M1, NGO_VA, NGO_VB, NGO_C};
    uint8_t hdr[4096] = {'N', 'E', 'O', 1};
    for (int k = 0; k < 6; k++) memcpy(hdr + 4 + 4 * k, &size[order[k]], 4);
    const uint32_t year = ng_games[g].year, ngh = ngh_of(g);
    memcpy(hdr + 28, &year, 4);
    memcpy(hdr + 40, &ngh, 4);
    snprintf((char *)hdr + 0x2c, 33, "%s", ng_games[g].title);
    snprintf((char *)hdr + 0x4d, 17, "%s", ng_games[g].maker);
    FILE *o = fopen(argv[2], "wb");
    fwrite(hdr, 1, sizeof hdr, o);
    for (int k = 0; k < 6; k++) {
        const int r = order[k];
        uint8_t *buf = malloc(size[r] ? size[r] : 1);
        if (size[r] && !ngm_read(m, r, 0, buf, size[r])) {
            fprintf(stderr, "region %d: %s\n", r, ngm_error(m));
            return 1;
        }
        if (r == NGO_C) neo_c_order(buf, size[r]);   /* Darksoft's order to the .neo's (its own inverse) */
        fwrite(buf, 1, size[r], o);
        free(buf);
    }
    fclose(o);
    printf("%s: P %u S %u M %u V1 %u V2 %u C %u\n", argv[2], size[NGO_P], size[NGO_S], size[NGO_M1], size[NGO_VA],
           size[NGO_VB], size[NGO_C]);
    ngm_close(m);
    return 0;
}
