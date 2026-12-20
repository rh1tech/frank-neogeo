/*
 * frank-neogeo — the new core (src/geo: Geolith's machine, our renderer and
 * timing) on the host, against Geolith itself (tools/lr_ref.c): the UniBIOS
 * on an AES, no input, frames from power on; every STEP frames the picture
 * as PPM (the 304 columns libretro shows, 8..311) and a CRC of it.
 *
 *   ./nc_host neogeo.zip GAME.neo OUTDIR FRAMES STEP
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <sys/mman.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "geo.h"
#include "geo_m68k.h"
#include "geo_lspc.h"
#include "geo_mixer.h"
#include "geo_neo.h"
#include "geo_rtc.h"

#define W 320
#define H 224

static uint16_t fb[H * W];
static uint16_t scratch_line[LSPC_WIDTH];

uint16_t *geo_line_ptr(unsigned scanline) {
    /* the lines libretro shows: 24..247 (its default top crop of 8 under the 16 of the border) */
    return scanline >= 24 && scanline < 24 + H ? fb + (scanline - 24) * W : scratch_line;
}

static unsigned in_js(unsigned port) { (void)port; return 0xff; }
static unsigned in_stat_a(void) { return 0x1f; }   /* the board's: coin slots 3-4 up, MVS hardware */
static unsigned in_stat_b(void) { return 0x0f | 0x30; }
static unsigned in_systype(void) { return 0xc0; }
static unsigned in_dipsw(void) { return 0xff; }
static int16_t abuf[4096];
#ifdef GEO_ROWSTAT
unsigned long geo_rows, geo_rows0;
#endif
#ifdef GEO_PAGETRACE
/* NC_PAGES: each frame's 4 KB pages of the C ROM (kind 0) and the V ROMs (1 A, 2 B) touched */
static FILE *pagef;
static uint8_t pageseen[3][65536];
static uint32_t pagelist[200000]; static unsigned pagen;
void geo_pagetrace(int kind, uint32_t offset) {
    const uint32_t pg = offset >> 12;
    if (pg >= 65536 || pageseen[kind][pg]) return;
    pageseen[kind][pg] = 1;
    pagelist[pagen++] = (uint32_t)kind << 24 | pg;
}
static void pages_frame(void) {
    if (!pagef) return;
    fwrite(&pagen, 4, 1, pagef); fwrite(pagelist, 4, pagen, pagef);
    for (unsigned i = 0; i < pagen; i++) pageseen[pagelist[i] >> 24][pagelist[i] & 0xffffff] = 0;
    pagen = 0;
}
#endif
/* NC_PAGED=SLOTS: the sprites through a page cache of SLOTS pages, as the
   board's paged games have them (src/nc_main.c cp_page): evictions, packing */
static const uint8_t *pg_c; static uint32_t pg_csz;
static unsigned pg_slots, pg_hand; static uint8_t *pg_cache; static int32_t *pg_tab, *pg_owner;
static uint8_t *pg_ref; static uint32_t *pg_job; static unsigned long pg_miss;
static const uint8_t *host_page(uint32_t page, uint32_t job) {
    const uint32_t PG = 1u << GEO_CPAGE_SHIFT;
    int32_t slot = pg_tab[page];
    if (slot < 0) {
        for (unsigned tries = 0;; tries++) {
            slot = (int32_t)pg_hand; pg_hand = (pg_hand + 1) % pg_slots;
            if (tries > 2 * pg_slots) break;
            if (job - pg_job[slot] <= 1u) continue;
            if (pg_ref[slot]) { pg_ref[slot] = 0; continue; }
            break;
        }
        if (pg_owner[slot] >= 0) pg_tab[pg_owner[slot]] = -1;
        uint8_t *d = pg_cache + (size_t)slot * PG;
        const uint32_t at = page * PG, k = pg_csz - at < PG ? pg_csz - at : PG;
        memset(d, 0, PG); memcpy(d, pg_c + at, k);
        geo_lspc_cpack(d, d, PG);
        pg_owner[slot] = (int32_t)page; pg_tab[page] = slot; pg_miss++;
    }
    pg_ref[slot] = 1; pg_job[slot] = job;
    return pg_cache + (size_t)slot * (1u << GEO_CPAGE_SHIFT);
}
#ifdef GEO_DCSTAT
unsigned long geo_dc_n, geo_dc_miss; unsigned short geo_dc_trace[1u << 22]; unsigned geo_dc_tn;
#endif
uint8_t *nc_saved;
static FILE *wav;   /* NC_WAV: the sound, raw stereo 16-bit at the chip's rate */
#ifdef GEO_YM_SPLIT
#include "geo_ymfm.h"
void neo_ym1_init(void);
void neo_ym1_render(const uint32_t *log, unsigned n, unsigned nsamples, int16_t *out);
static int16_t ybuf[4096];
#include "../src/neo_vpage.h"
/* NC_VPAGED=FLASH_KB,SLOTS: the samples past FLASH_KB paged in, as the
   board's biggest games have them (src/neo_vpage.c): the card is the game */
static const uint8_t *vp_v;
static bool vp_read_host(uint32_t at, void *dst, uint32_t n) { memcpy(dst, vp_v + at, n); return true; }
static void *vp_alloc(uint32_t n) { return malloc(n); }
static unsigned vp_frames;
static void on_audio(size_t n) {
    (void)n;
    unsigned ln, ns;   /* the frame's log, made into sound by the second chip (core 1's on the board) */
    const uint32_t *log = geo_ymfm_take_log(&ln, &ns);
    neo_vpage_frame(log, ln);   /* (core 0's, before core 1 has the log) */
    neo_ym1_render(log, ln, ns, ybuf);
    if (wav) fwrite(ybuf, 4, ns, wav);
    if (getenv("NC_VPAGED") && ++vp_frames % 600 == 0) neo_vpage_stat();
}
#else
static void on_audio(size_t n) {   /* n: int16 values (Geolith's raw mixer counts both channels) */
    if (wav) fwrite(abuf, 2, n, wav);
}
#endif
static void on_log(int level, const char *fmt, ...) { (void)level, (void)fmt; }
/* the calendar from a fixed time, as tools/lr_ref.c gives Geolith */
static int fixed_start(int64_t *localsecs) {
    *localsecs = 1767268800;   /* 2026-01-01 12:00:00 */
    return 1;
}

static void *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb");
    if (!f) return perror(path), exit(1), NULL;
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    void *p = malloc(*n);
    if (fread(p, 1, *n, f) != *n) exit(1);
    fclose(f);
    return p;
}

static uint32_t crc32(const uint8_t *p, size_t n) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xedb88320u & -(c & 1));
    }
    return ~c;
}

int main(int argc, char **argv) {
    if (argc != 6) return fprintf(stderr, "nc_host neogeo.zip GAME.neo OUTDIR FRAMES STEP\n"), 2;
    size_t bn, gn;
    void *bios = slurp(argv[1], &bn), *game = slurp(argv[2], &gn);
    geo_log_set_callback(on_log);
    geo_rtc_set_callback(fixed_start);
    geo_mixer_set_buffer(abuf);
    geo_mixer_set_callback(on_audio);
    geo_mixer_init();
    geo_mixer_set_raw(1);
    if (getenv("NC_WAV")) wav = fopen(getenv("NC_WAV"), "wb");
#ifdef GEO_PAGETRACE
    if (getenv("NC_PAGES")) pagef = fopen(getenv("NC_PAGES"), "wb");
#endif
    geo_set_region(REGION_US);
    geo_set_system(SYSTEM_UNI);
    geo_init();
    geo_lspc_set_palette(0);
    if (getenv("NC_PAGED")) {
        const uint8_t *g = game; uint32_t sz[6]; memcpy(sz, g + 4, sizeof sz);
        pg_c = g + 4096 + sz[0] + sz[1] + sz[2] + sz[3] + sz[4]; pg_csz = sz[5];
        const uint32_t pages = (pg_csz + (1u << GEO_CPAGE_SHIFT) - 1) >> GEO_CPAGE_SHIFT;
        pg_slots = (unsigned)atoi(getenv("NC_PAGED"));
        pg_cache = malloc((size_t)pg_slots << GEO_CPAGE_SHIFT);
        pg_tab = malloc(pages * 4); memset(pg_tab, 0xff, pages * 4);
        pg_owner = malloc(pg_slots * 4); memset(pg_owner, 0xff, pg_slots * 4);
        pg_ref = calloc(pg_slots, 1); pg_job = malloc(pg_slots * 4); memset(pg_job, 0xff, pg_slots * 4);
        geo_lspc_set_cpage(host_page);
    }
    if (getenv("NC_PFLASH")) {   /* the board's paged layout: P elsewhere, swapped already */
        uint8_t *g = game; uint32_t psz; memcpy(&psz, g + 4, 4);
        /* read-only, as the flash is: a write into it faults here */
        uint8_t *pp = mmap(NULL, psz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        memcpy(pp, g + 4096, psz);
        for (uint32_t j = 0; j + 1 < psz; j += 2) { const uint8_t t = pp[j]; pp[j] = pp[j + 1]; pp[j + 1] = t; }
        memmove(g + 4096, g + 4096 + psz, gn - 4096 - psz); gn -= psz;
        geo_neo_set_p(pp);
        /* its first 64 KB from a writable copy (KOF '98's protection), as the board's */
        uint8_t *lo = malloc(0x10000); memcpy(lo, pp, 0x10000);
        geo_m68k_set_p_lo(lo);
        mprotect(pp, psz, PROT_READ);
    }
    if (!geo_bios_load_mem(bios, bn) || !geo_neo_load(game, gn)) return fprintf(stderr, "load failed\n"), 1;
    geo_input_set_callback(0, in_js);
    geo_input_set_callback(1, in_js);
    geo_input_sys_set_callback(0, in_stat_a);
    geo_input_sys_set_callback(1, in_stat_b);
    geo_input_sys_set_callback(2, in_systype);
    geo_input_sys_set_callback(3, in_dipsw);
    geo_reset(1);
#ifdef GEO_YM_SPLIT
    neo_ym1_init();
    if (getenv("NC_VPAGED")) {
        unsigned fkb = 0, slots = 0;
        sscanf(getenv("NC_VPAGED"), "%u,%u", &fkb, &slots);
        const uint8_t *g = game; uint32_t sz[6]; memcpy(sz, g + 4, sizeof sz);
        vp_v = g + 4096 + (getenv("NC_PFLASH") ? 0 : sz[0]) + sz[1] + sz[2];
        if (!neo_vpage_setup(sz[3] + sz[4], fkb * 1024u, sz[4] ? sz[3] : 0, malloc((size_t)slots << NEO_VPAGE_SHIFT),
                             slots, vp_alloc, vp_read_host))
            return fprintf(stderr, "NC_VPAGED: no paging\n"), 1;
    }
#endif
    const int frames = atoi(argv[4]), step = atoi(argv[5]);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    static uint8_t rgb[H * 304 * 3];
    for (int f = 0; f < frames; f++) {
        if (getenv("NC_SKIP")) {   /* frames not drawn, as the board's frameskip: all but the dumped and every 3rd */
            static int pat = -1; if (pat < 0) pat = atoi(getenv("NC_SKIP"));
            geo_lspc_set_frameskip((f + 1) % step != 0 && f % pat != 0);
        }
#ifdef GEO_TRACE2
        { extern int geo_trace2_on; geo_trace2_on = getenv("NC_T2") && f == atoi(getenv("NC_T2")); }
#endif
        if (getenv("NC_SAVE") && f == atoi(getenv("NC_SAVE"))) {   /* a state saved here ... */
            static uint8_t *saved; const uint8_t *st = geo_state_save_raw(); size_t n = geo_state_size();
            saved = malloc(n); memcpy(saved, st, n); setenv("NC_SAVED_PTR", "1", 1);
            extern uint8_t *nc_saved; nc_saved = saved;
        }
        if (getenv("NC_LOAD") && f == atoi(getenv("NC_LOAD"))) {   /* ... and loaded back here */
            extern uint8_t *nc_saved;
            geo_state_load_raw(nc_saved);
#ifdef GEO_YM_SPLIT
            { void neo_ym1_state_load(uint8_t *st); neo_ym1_state_load(nc_saved); }
#endif
        }
        geo_exec();
        if (getenv("NC_RAMCRC")) {   /* each frame's work RAM, Z80 RAM, VRAM sums (finding where two builds part) */
            extern const void *geo_m68k_ram_ptr(void), *geo_z80_ram_ptr(void), *geo_lspc_vram_ptr(void);
            uint32_t a = 0, b = 0, c = 0;
            const uint8_t *r = geo_m68k_ram_ptr(); for (int i = 0; i < 65536; i++) a = a * 31 + r[i];
            r = geo_z80_ram_ptr(); for (int i = 0; i < 2048; i++) b = b * 31 + r[i];
            r = geo_lspc_vram_ptr(); for (int i = 0; i < 0x11000; i++) c = c * 31 + r[i];
            fprintf(stderr, "ram %d %08x %08x %08x\n", f, a, b, c);
            if (getenv("NC_RAMDUMP") && f == atoi(getenv("NC_RAMDUMP"))) {
                FILE *d = fopen(getenv("NC_RAMFILE"), "wb");
                fwrite(geo_m68k_ram_ptr(), 1, 65536, d); fwrite(geo_z80_ram_ptr(), 1, 2048, d); fclose(d);
            }
        }
#ifdef GEO_PAGETRACE
        pages_frame();
#endif
        if (f % step) continue;
        /* BGR555 to RGB888 the way the reference's 8-bit levels map onto 5 bits (v << 3) */
        uint8_t *o = rgb;
        for (int y = 0; y < H; y++)
            for (int x = 8; x < 312; x++) {
                const uint16_t v = fb[y * W + x];
                *o++ = (uint8_t)((v & 31) << 3), *o++ = (uint8_t)((v >> 5 & 31) << 3), *o++ = (uint8_t)((v >> 10 & 31) << 3);
            }
        char path[512];
        snprintf(path, sizeof path, "%s/frame_%05d.ppm", argv[3], f);
        FILE *pf = fopen(path, "wb");
        fprintf(pf, "P6\n304 %d\n255\n", H);
        fwrite(rgb, 1, sizeof rgb, pf);
        fclose(pf);
        printf("frame %d crc %08x\n", f, crc32(rgb, sizeof rgb));
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
#ifdef GEO_OPCOUNT
    {   /* the handlers' executions, for tools/gen_geo68k.py's hot list */
        extern unsigned long long geo_opcount[4096];
        FILE *oc = fopen(getenv("GEO_OPCOUNT_FILE"), "w");
        for (int i = 0; i < 4096; i++) if (geo_opcount[i]) fprintf(oc, "%d %llu\n", i, geo_opcount[i]);
        fclose(oc);
    }
#endif
#ifdef GEO_Z80HIST
    { extern unsigned long geo_z80hist[65536]; unsigned long t = 0; for (int i = 0; i < 65536; i++) t += geo_z80hist[i];
      for (int k = 0; k < 12; k++) { int b = 0; for (int i = 1; i < 65536; i++) if (geo_z80hist[i] > geo_z80hist[b]) b = i;
        fprintf(stderr, "z80 %04x %5.1f%%\n", b, 100.0 * geo_z80hist[b] / t); geo_z80hist[b] = 0; }
      fprintf(stderr, "z80 instructions a frame %lu\n", t / frames); }
#endif
#ifdef GEO_ROWSTAT
    { extern unsigned long geo_rows, geo_rows0, geo_sprmake; fprintf(stderr, "rows a frame %lu, transparent %lu, list made %lu a frame\n", geo_rows / frames, geo_rows0 / frames, geo_sprmake / frames); }
#endif
#ifdef GEO_DCSTAT
    fprintf(stderr, "dispatch cache: %lu of %lu missed\n", geo_dc_miss, geo_dc_n);
    { FILE *t = fopen(getenv("NC_DCTRACE"), "wb"); if (t) { fwrite(geo_dc_trace, 2, geo_dc_tn, t); fclose(t); } }
#endif
    { extern unsigned long geo_lines_same, geo_lines_drawn;
      fprintf(stderr, "lines the same %lu, drawn %lu\n", geo_lines_same, geo_lines_drawn); }
    if (pg_slots) fprintf(stderr, "page misses %lu\n", pg_miss);
    fprintf(stderr, "%.3f ms a frame\n", ((t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6) / frames);
    return 0;
}
