/*
 * frank-neogeo — the games on the card and a game's start (neo_game.h).
 *
 * After pico-neogeo's main.cpp (scanGames, planGame, writeFlashPart,
 * startGame), on frank-sdk: FatFs through frank_storage, the PSRAM heap,
 * frank_flash for the flash.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "neo_game.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "frank/flash.h"
#include "frank/platform.h"
#include "frank/storage.h"
#include "hardware/regs/addressmap.h"
#include "hardware/xip_cache.h"
#include "miniz.h"
#include "ng.h"
#include "ng_games.h"
#include "ngo.h"
#include "pico/stdlib.h"

#define BIOS_SIZE 0x20000u

static neo_game_t *games;   /* NEO_MAX_GAMES, PSRAM */
static int ngames;
static int running = -1;
static uint8_t *bios;   /* PSRAM */

static const char *const region_name[NGO_REGIONS] = {"program", "Z80", "fix", "sprites", "ADPCM-A", "ADPCM-B"};

/* ---- the card's games ---- */

static int table_game(const char *set) {
    for (int i = 0; i < NG_GAME_COUNT; i++)
        if (!strcasecmp(ng_games[i].name, set)) return i;
    for (int i = 0; i < NG_ALIAS_COUNT; i++)
        if (!strcasecmp(ng_game_aliases[i].folder, set)) return ng_game_aliases[i].game;
    return -1;
}

static bool read_header(const char *path, ngo_header_t *h) {
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) return false;
    UINT br = 0;
    const bool ok = f_read(&f, h, sizeof *h, &br) == FR_OK && br == sizeof *h && ngo_check(h) && f_size(&f) >= h->total;
    f_close(&f);
    return ok;
}

static void add_game(const char *path) {
    if (ngames >= NEO_MAX_GAMES) return;
    ngo_header_t h;
    if (!read_header(path, &h)) {
        printf("scan: %s: not a whole optimized copy\n", path);
        return;
    }
    neo_game_t *g = &games[ngames];
    memset(g, 0, sizeof *g);
    snprintf(g->set, sizeof g->set, "%.*s", (int)sizeof h.set, h.set);
    snprintf(g->path, sizeof g->path, "%s", path);
    const int t = table_game(g->set);
    snprintf(g->title, sizeof g->title, "%s", t >= 0 ? ng_games[t].title : g->set);
    for (int r = 0; r < NGO_REGIONS; r++) g->bytes += h.size[r];
    for (int i = 0; i < ngames; i++)
        if (!strcasecmp(games[i].set, g->set)) return;   /* the same game twice: the first */
    ngames++;
}

static bool is_ngo(const char *name) {
    const size_t n = strlen(name);
    return n > 4 && !strcasecmp(name + n - 4, ".ngo") && name[0] != '.';
}

int neo_game_scan(void) {
    ngames = 0;
    if (!games && !(games = frank_psram_malloc(NEO_MAX_GAMES * sizeof *games))) return 0;
    FFDIR d;
    FILINFO fi;
    if (f_opendir(&d, NEO_DIR) != FR_OK) return 0;
    char path[200];
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        if (fi.fname[0] == '.') continue;
        if (fi.fattrib & AM_DIR) {
            /* /neogeo/<set>/<set>.NGO (ngoTool's layout) */
            snprintf(path, sizeof path, NEO_DIR "/%s/%s.NGO", fi.fname, fi.fname);
            FILINFO f2;
            if (strcasecmp(fi.fname, "bios") && f_stat(path, &f2) == FR_OK) add_game(path);
        } else if (is_ngo(fi.fname)) {
            snprintf(path, sizeof path, NEO_DIR "/%s", fi.fname);
            add_game(path);
        }
    }
    f_closedir(&d);
    /* by title */
    for (int i = 1; i < ngames; i++)
        for (int j = i; j > 0 && strcasecmp(games[j - 1].title, games[j].title) > 0; j--) {
            neo_game_t t = games[j];
            games[j] = games[j - 1];
            games[j - 1] = t;
        }
    printf("scan: %d games in " NEO_DIR "\n", ngames);
    return ngames;
}

int neo_game_count(void) { return ngames; }
const neo_game_t *neo_game(int i) { return i >= 0 && i < ngames ? &games[i] : NULL; }
int neo_game_running(void) { return running; }

int neo_game_find(const char *set) {
    for (int i = 0; i < ngames; i++)
        if (!strcasecmp(games[i].set, set)) return i;
    return -1;
}

int neo_game_last(void) {
    FIL f;
    char set[32] = "";
    if (f_open(&f, NEO_LAST, FA_READ) != FR_OK) return -1;
    UINT br = 0;
    f_read(&f, set, sizeof set - 1, &br);
    f_close(&f);
    set[br] = 0;
    for (char *p = set; *p; p++)
        if (isspace((unsigned char)*p)) *p = 0;
    return neo_game_find(set);
}

void neo_game_set_last(int g) {
    if (g < 0 || g >= ngames || neo_game_last() == g) return;
    FIL f;
    if (f_open(&f, NEO_LAST, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return;
    UINT bw = 0;
    f_write(&f, games[g].set, strlen(games[g].set), &bw);
    f_close(&f);
}

/* ---- the BIOS ---- */

static bool load_bios(void) {
    static const char *const paths[] = {NEO_BIOS_DIR "/uni-bios.rom", NEO_DIR "/uni-bios.rom", "/bios/uni-bios.rom"};
    for (unsigned i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        FIL f;
        if (f_open(&f, paths[i], FA_READ) != FR_OK) continue;
        UINT br = 0;
        const bool ok = f_size(&f) == BIOS_SIZE && f_read(&f, bios, BIOS_SIZE, &br) == FR_OK && br == BIOS_SIZE;
        f_close(&f);
        if (ok) {
            printf("bios: %s\n", paths[i]);
            return true;
        }
    }
    printf("bios: no uni-bios.rom (128 KB) in " NEO_BIOS_DIR "\n");
    return false;
}

static void cmd_check(const char *a);

bool neo_game_boot(void) {
    frank_console_add("check", cmd_check, "the running game's regions' CRC-32, as in memory");
    /* what the machine keeps in PSRAM for as long as it runs */
    ng_set_vram_cold(frank_psram_malloc(NG_VRAM_COLD * sizeof(uint16_t)));
    ng_set_palette_ram(frank_psram_malloc(NG_PALETTE_WORDS * sizeof(uint16_t)));
    bios = frank_psram_malloc(BIOS_SIZE);
    return bios && load_bios();
}

/* ---- the flash: the regions that do not fit PSRAM ----
 *
 * After the firmware (frank_flash_free_offset): a 4 KB header naming the
 * game, its copy (the .NGO's data CRC) and what of each region is here,
 * then the regions, each from a 4 KB boundary. Written only when that
 * changes; the header last, so that a copy cut short is never taken for a
 * whole one. */

#define PART_MAGIC 0x4f45474eu   /* "NGEO" */
#define PART_LAYOUT 1u
#define PART_HEADER 4096u

typedef struct {
    uint32_t magic, layout;
    char set[16];
    uint32_t ngo_crc, ngo_total;   /* the copy it came from */
    uint32_t flen[NGO_REGIONS];    /* each region's first flen[r] bytes here */
    uint32_t crc;                  /* the data as written */
} part_header_t;

static uint32_t part_ofs, part_room;   /* from XIP_BASE; the bytes after the header */

static void part_open(void) {
    const uint32_t ofs = frank_flash_free_offset(), size = frank_flash_free_size();
    if (!ofs || size <= PART_HEADER) return;
    part_ofs = ofs;
    part_room = (size - PART_HEADER) & ~0xfffu;
}

static uint32_t region_ofs(const uint32_t *flen, int region) {
    uint32_t o = 0;
    for (int r = 0; r < region; r++) o += (flen[r] + 0xfff) & ~0xfffu;
    return o;
}

static void part_header_for(part_header_t *h, const neo_game_t *g, const ngo_header_t *n, const uint32_t *flen) {
    memset(h, 0, sizeof *h);
    h->magic = PART_MAGIC;
    h->layout = PART_LAYOUT;
    memcpy(h->set, g->set, sizeof h->set);
    h->ngo_crc = n->data_crc;
    h->ngo_total = n->total;
    memcpy(h->flen, flen, sizeof h->flen);
}

static const uint8_t *part_data(void) { return (const uint8_t *)(XIP_BASE + part_ofs + PART_HEADER); }

static bool part_valid(const neo_game_t *g, const ngo_header_t *n, const uint32_t *flen) {
    if (!part_ofs) return false;
    part_header_t want;
    part_header_for(&want, g, n, flen);
    const part_header_t *have = (const part_header_t *)(XIP_BASE + part_ofs);
    if (memcmp(have, &want, offsetof(part_header_t, crc))) return false;
    return (uint32_t)mz_crc32(MZ_CRC32_INIT, part_data(), region_ofs(flen, NGO_REGIONS)) == have->crc;
}

/* The regions' first flen[r] bytes from the copy into flash, 64 KB at a
 * time through the machine's work RAM (SRAM: frank_flash takes no PSRAM).
 * Core 1 is parked while a block is erased or programmed, so the picture
 * stops; the board restarts after it. */
static const char *part_write(const neo_game_t *g, const ngo_header_t *n, const uint32_t *flen,
                              void (*progress)(const char *, uint32_t, uint32_t)) {
    const uint32_t size = region_ofs(flen, NGO_REGIONS);
    if (!part_ofs || size > part_room) return "It needs more flash than this board has.";
    uint32_t scratch_size;
    uint8_t *const blk = ng_scratch(&scratch_size);   /* 64 KB */
    const uint32_t BLK = 0x10000u;
    if (scratch_size < BLK) return "No room to copy it into flash.";
    FIL f;
    if (f_open(&f, g->path, FA_READ) != FR_OK) return "Its copy could not be read.";
    printf("flash: %s, %lu KB at 0x%08lx\n", g->set, (unsigned long)(size / 1024),
           (unsigned long)(XIP_BASE + part_ofs));
    mz_ulong crc = MZ_CRC32_INIT;
    const char *failed = NULL;
    const uint32_t base = part_ofs + PART_HEADER;
    uint32_t done = 0;
    /* the header's sector first: an old header gone before any data changes */
    if (frank_flash_erase(part_ofs, PART_HEADER, FRANK_FLASH_CORE1_LOCKOUT) != FRANK_FLASH_OK)
        failed = "The flash could not be erased.";
    for (int r = 0; r < NGO_REGIONS && !failed; r++) {
        if (!flen[r]) continue;
        const uint32_t at0 = region_ofs(flen, r), padded = (flen[r] + 0xfff) & ~0xfffu;
        if (f_lseek(&f, n->ofs[r]) != FR_OK) {
            failed = "Its copy could not be read.";
            break;
        }
        for (uint32_t w = 0; w < padded && !failed; w += BLK) {
            const uint32_t len = padded - w < BLK ? padded - w : BLK;
            const uint32_t have = w >= flen[r] ? 0 : flen[r] - w < len ? flen[r] - w : len;
            UINT br = 0;
            if (have && (f_read(&f, blk, have, &br) != FR_OK || br != have)) {
                failed = "Its copy could not be read.";
                break;
            }
            memset(blk + have, 0xff, len - have);
            crc = mz_crc32(crc, blk, len);
            const uint32_t to = base + at0 + w;
            frank_flash_result_t e = frank_flash_erase(to, len, FRANK_FLASH_CORE1_LOCKOUT);
            if (e == FRANK_FLASH_OK) e = frank_flash_program(to, blk, len, FRANK_FLASH_CORE1_LOCKOUT);
            if (e != FRANK_FLASH_OK) {
                printf("flash: at 0x%08lx: %s\n", (unsigned long)to, frank_flash_result_text(e));
                failed = "It could not be written into flash.";
                break;
            }
            done += len;
            frank_watchdog_feed();
            if ((done & 0xfffffu) == 0 || done == size) {
                printf("flash: %lu of %lu KB\n", (unsigned long)(done / 1024), (unsigned long)(size / 1024));
                if (progress) progress("Copying into flash", done, size);
            }
        }
    }
    f_close(&f);
    if (!failed) {
        part_header_t h;
        part_header_for(&h, g, n, flen);
        h.crc = (uint32_t)crc;
        memset(blk, 0xff, FRANK_FLASH_PAGE_SIZE);
        memcpy(blk, &h, sizeof h);
        if (frank_flash_program(part_ofs, blk, FRANK_FLASH_PAGE_SIZE, FRANK_FLASH_CORE1_LOCKOUT) != FRANK_FLASH_OK)
            failed = "It could not be written into flash.";
    }
    xip_cache_invalidate_range(part_ofs, PART_HEADER + size);
    if (!failed && !part_valid(g, n, flen)) failed = "Its copy in flash does not check.";
    return failed;
}

/* ---- where the regions go ---- */

/* in PSRAM the most read first; what does not fit, in flash */
static const int region_order[NGO_REGIONS] = {NGO_P, NGO_M1, NGO_S, NGO_C, NGO_VA, NGO_VB};
#define PSRAM_SPARE (96 * 1024)   /* kept free for the rest of the firmware */

static uint8_t *psram_region[NGO_REGIONS];
static uint16_t *cart_ram;
static struct { const uint8_t *va, *vb; uint32_t va_size, vb_size; } samples;   /* the running game's */
/* the running game's regions as the machine reads them: lo[r] (flash or
 * PSRAM) for lo_n[r] bytes, then hi[r] (PSRAM) for hi_n[r] (~C check~) */
static const uint8_t *chk_lo[NGO_REGIONS], *chk_hi[NGO_REGIONS];
static uint32_t chk_lo_n[NGO_REGIONS], chk_hi_n[NGO_REGIONS];

/* ~C check~: each region's CRC-32 as the machine has it (the same as the
 * .NGO's region: python3 tools/ngo_crc.py FILE) */
static void cmd_check(const char *a) {
    (void)a;
    if (running < 0) {
        printf("check: no game running\n");
        return;
    }
    for (int r = 0; r < NGO_REGIONS; r++) {
        if (!chk_lo_n[r] && !chk_hi_n[r]) continue;
        mz_ulong c = mz_crc32(MZ_CRC32_INIT, chk_lo[r], chk_lo_n[r]);
        if (chk_hi_n[r]) c = mz_crc32(c, chk_hi[r], chk_hi_n[r]);
        printf("check: %-8s %8lu bytes  crc %08lx\n", region_name[r], (unsigned long)(chk_lo_n[r] + chk_hi_n[r]),
               (unsigned long)c);
    }
}

static void free_regions(void) {
    for (int r = 0; r < NGO_REGIONS; r++) {
        free(psram_region[r]);   /* frank-sdk's heap takes PSRAM blocks back through free() */
        psram_region[r] = NULL;
    }
    free(cart_ram);
    cart_ram = NULL;
}

typedef struct {
    uint32_t flash[NGO_REGIONS], psram[NGO_REGIONS];
    uint32_t missing;   /* the samples' bytes in neither: silence */
} plan_t;

/* whole regions in PSRAM while they go, the rest in flash; when that is more
 * flash than there is, the program, the Z80's and the fix layer in PSRAM,
 * the sprites in flash as far as they go and their rest in PSRAM, the
 * samples in what PSRAM is left (the rest silent). The blocks are kept. */
static bool plan_game(const uint32_t *size, plan_t *pl) {
    memset(pl, 0, sizeof *pl);
    void *spare = frank_psram_malloc(PSRAM_SPARE);
    if (!spare) return false;
    for (int k = 0; k < NGO_REGIONS; k++) {
        const int r = region_order[k];
        if (!size[r]) continue;
        if ((psram_region[r] = frank_psram_malloc(size[r])))
            pl->psram[r] = size[r];
        else
            pl->flash[r] = size[r];
    }
    if (region_ofs(pl->flash, NGO_REGIONS) <= part_room) {
        free(spare);
        return true;
    }
    free_regions();
    memset(pl, 0, sizeof *pl);
    bool ok = true;
    for (int r = NGO_P; r <= NGO_S && ok; r++)
        if (size[r]) ok = (psram_region[r] = frank_psram_malloc(size[r])) != NULL, pl->psram[r] = size[r];
    const uint32_t p_flash = 0;
    pl->flash[NGO_C] = size[NGO_C] < part_room - p_flash ? size[NGO_C] : (part_room - p_flash) & ~0xfffu;
    pl->psram[NGO_C] = size[NGO_C] - pl->flash[NGO_C];
    if (ok && pl->psram[NGO_C]) ok = (psram_region[NGO_C] = frank_psram_malloc(pl->psram[NGO_C])) != NULL;
    /* the samples: as much as is left, A first, in 64 KB steps */
    for (int r = NGO_VA; r <= NGO_VB && ok; r++) {
        uint32_t n = size[r];
        while (n && !(psram_region[r] = frank_psram_malloc(n))) n = n > 0x10000u ? (n - 0x10000u) & ~0xffffu : 0;
        pl->psram[r] = n;
        pl->missing += size[r] - n;
    }
    free(spare);
    if (!ok) free_regions();
    return ok;
}

/* bytes from..from+len-1 of region r of the copy into dst (PSRAM) */
static bool load_region(FIL *f, const ngo_header_t *n, int r, uint8_t *dst, uint32_t from, uint32_t len,
                        uint32_t *done, uint32_t total, void (*progress)(const char *, uint32_t, uint32_t)) {
    if (f_lseek(f, n->ofs[r] + from) != FR_OK) return false;
    const uint32_t CHUNK = 0x10000u;
    for (uint32_t at = 0; at < len; at += CHUNK) {
        const uint32_t k = len - at < CHUNK ? len - at : CHUNK;
        UINT br = 0;
        if (f_read(f, dst + at, k, &br) != FR_OK || br != k) return false;
        *done += k;
        frank_watchdog_feed();
        if (progress && ((*done & 0x3fffffu) < CHUNK || *done == total)) progress("Loading", *done, total);
    }
    return true;
}

const char *neo_game_start(int gi, void (*progress)(const char *, uint32_t, uint32_t)) {
    if (gi < 0 || gi >= ngames) return "No such game.";
    if (!bios) return "No UniBIOS on the card.";
    const neo_game_t *g = &games[gi];
    running = -1;
    free_regions();
    if (!part_room) part_open();
    ngo_header_t n;
    if (!read_header(g->path, &n)) return "Its optimized copy is damaged.";
    plan_t pl;
    if (!plan_game(n.size, &pl)) return "It does not fit this board's PSRAM.";
    neo_game_set_last(gi);   /* also what a restart after the flash's copy comes back to */
    if (region_ofs(pl.flash, NGO_REGIONS) && !part_valid(g, &n, pl.flash)) {
        const char *why = part_write(g, &n, pl.flash, progress);
        if (why) {
            free_regions();
            return why;
        }
        printf("flash: done, restarting\n");
        frank_reboot_clean(false);   /* the picture stopped with core 1: start again, with this game */
    }
    FIL f;
    if (f_open(&f, g->path, FA_READ) != FR_OK) {
        free_regions();
        return "Its copy could not be read.";
    }
    const uint8_t *data[NGO_REGIONS] = {0}, *hi[NGO_REGIONS] = {0};
    uint32_t total = 0, done = 0;
    for (int r = 0; r < NGO_REGIONS; r++) total += pl.psram[r];
    bool ok = true;
    for (int k = 0; k < NGO_REGIONS && ok; k++) {
        const int r = region_order[k];
        if (pl.flash[r]) {
            data[r] = part_data() + region_ofs(pl.flash, r);
            printf("  %s: %lu KB in flash\n", region_name[r], (unsigned long)(pl.flash[r] / 1024));
        }
        if (!pl.psram[r]) continue;
        ok = load_region(&f, &n, r, psram_region[r], pl.flash[r], pl.psram[r], &done, total, progress);
        (pl.flash[r] ? hi : data)[r] = psram_region[r];
        printf("  %s: %lu KB in PSRAM%s\n", region_name[r], (unsigned long)(pl.psram[r] / 1024),
               pl.flash[r] + pl.psram[r] < n.size[r] ? " (the rest does not fit: silence)" : "");
    }
    f_close(&f);
    if (!ok) {
        free_regions();
        return "Its copy could not be read.";
    }
    ng_rom_t rom = {0};
    rom.bios = (const uint16_t *)bios;
    rom.p = (const uint16_t *)data[NGO_P];
    rom.p_size = n.size[NGO_P];
    rom.m1 = data[NGO_M1];
    rom.m1_size = n.size[NGO_M1];
    rom.s = data[NGO_S];
    rom.s_size = n.size[NGO_S];
    rom.c = data[NGO_C];
    rom.c_size = n.size[NGO_C];
    rom.c_hi = hi[NGO_C];
    rom.c_split = pl.flash[NGO_C];
    rom.va = data[NGO_VA];
    rom.va_size = pl.flash[NGO_VA] + pl.psram[NGO_VA];
    rom.vb = data[NGO_VB];
    rom.vb_size = pl.flash[NGO_VB] + pl.psram[NGO_VB];
    const int id = table_game(g->set);
    rom.prot = id >= 0 ? ng_protection(ng_machine_names[ng_games[id].machine]) : NG_PROT_NONE;
    rom.fix_bank = id >= 0 ? ng_fix_banking(ng_machine_names[ng_games[id].machine]) : NG_FIX_BANK_NONE;
    if (rom.prot == NG_PROT_PVC) rom.cart_ram = cart_ram = frank_psram_malloc(NG_CART_RAM_WORDS * sizeof(uint16_t));
    ng_set_memcard(NULL);
    if (!ng_start(&rom)) {
        free_regions();
        return "Its files do not make a cartridge.";
    }
    if (pl.missing) printf("  %lu KB of its samples do not fit: they play as silence\n", (unsigned long)(pl.missing / 1024));
    for (int r = 0; r < NGO_REGIONS; r++) {
        chk_lo[r] = data[r] ? data[r] : hi[r];
        chk_lo_n[r] = data[r] ? (pl.flash[r] ? pl.flash[r] : pl.psram[r]) : pl.psram[r];
        chk_hi[r] = data[r] && pl.flash[r] ? hi[r] : NULL;
        chk_hi_n[r] = chk_hi[r] ? pl.psram[r] : 0;
    }
    samples.va = rom.va, samples.va_size = rom.va_size, samples.vb = rom.vb, samples.vb_size = rom.vb_size;
    running = gi;
    printf("started %s (%s)\n", g->title, g->set);
    return NULL;
}

void neo_game_samples(const uint8_t **va, uint32_t *va_size, const uint8_t **vb, uint32_t *vb_size) {
    *va = samples.va, *va_size = samples.va_size, *vb = samples.vb, *vb_size = samples.vb_size;
}
