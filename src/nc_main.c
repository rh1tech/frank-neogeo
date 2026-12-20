/*
 * frank-neogeo — the SNK Neo-Geo for RP2350 boards with PSRAM, on frank-sdk:
 * the new core (src/geo: Geolith's machine run by events, its 68000 with
 * const tables and fast memory, a packed sprite renderer), first bring-up.
 *
 * Core 0 runs the machine a frame per display frame, each LSPC line drawn
 * straight into the frame buffer as the 68000 passes its render point
 * (geo_line_ptr), a frame behind the beam (neo_video.c's row hook); core 1
 * runs the video output. The YM2610 is made on core 0 for now (Geolith's
 * ymfm and mixer) and sent to frank_audio at 44.1 kHz.
 *
 * The game: /neogeo/<name>.neo (TerraOnion's format, all of it in PSRAM, its
 * sprites packed in place), the BIOS: /neogeo/bios/neogeo.zip (MAME's).
 * Console: ~C run NAME~ (the .neo's name), ~C stat~, ~C k NAME~ (a press),
 * ~C shot~ (the frame buffer to /neogeo/shot.raw), ~C prof US~ (core 0).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "frank/audio.h"
#include "frank/input.h"
#include "frank/platform.h"
#include "frank/storage.h"
#include "frank/video.h"
#include "geo.h"
#include "geo_lspc.h"
#include "geo_mixer.h"
#include "geo_neo.h"
#include "geo_rtc.h"
#include "geo_serial.h"
#include "geo_ymfm.h"
#include "neo_input.h"
#include "app/settings.h"
#include "app/speed.h"
#include "geo_m68k.h"
#include "neo_vpage.h"
#include "neo_arena.h"
#include "ui/browser.h"
#include "ui/ingame.h"
#include "ui/settings_ui.h"
#include "ui/ui_core.h"
#include "ui/welcome.h"
#include "neo_video.h"
#include "frank/flash.h"
#include "hardware/sync.h"
#include "hardware/xip_cache.h"
#include "pico/stdlib.h"

enum { STAGE_BOOT = 1, STAGE_LOAD, STAGE_EMULATE, STAGE_IDLE, STAGE_MENU };

#define FG NEO_RGB(255, 255, 255)
#define BG NEO_RGB(0, 0, 64)
#define LAST_FILE "/neogeo/last.txt"
#define AUTORUN_FILE "/neogeo/autorun.txt"   /* the game the board starts into (the browser's choice) */

/* "mslug" -> "/neogeo/mslug.neo"; a path as it is */
static void game_path_of(const char *name, char *path, size_t n) {
    if (name[0] == '/') snprintf(path, n, "%s", name);
    else snprintf(path, n, "/neogeo/%s.neo", name);
}
static const char *base_name(const char *path) {
    const char *b = strrchr(path, '/');
    return b ? b + 1 : path;
}

/* ---- the picture: Geolith's lines 24..247 (libretro's) are the frame buffer's rows ---- */

static uint16_t scratch_line[LSPC_WIDTH];
static bool pacing;   /* the rows wait for the beam (a game runs) */
static bool frameskip_on = true;   /* ~C fskip 0|1~ */
static bool frameskip_all;         /* ~C fskip 2~: none drawn (to profile the emulation alone) */

uint16_t *__not_in_flash_func(geo_line_ptr)(unsigned scanline) {
    if (scanline < 24 || scanline >= 24 + NEO_H) return scratch_line;
    const int row = (int)scanline - 24;
    if (pacing) neo_video_row_hook(row);
    return neo_video_fb() + row * NEO_W - 8;   /* the machine's column 8 the first shown */
}

/* ---- the inputs (active low) ---- */

static uint32_t in_now;   /* neo_input's bits, read once a frame */
static unsigned in_js(unsigned port) { return ~(in_now >> (8 * port)) & 0xff; }
static unsigned in_stat_a(void) {   /* the MVS's coin slots (active low), the service button up */
    unsigned s = 0x07 | 0x18;   /* slots 3 and 4 up: the Universe BIOS sees MVS hardware (Geolith's default) */
    if (in_now & NG_IN_COIN1) s &= ~0x01u;
    if (in_now & NG_IN_COIN2) s &= ~0x02u;
    return s;
}
static unsigned in_stat_b(void) {
    unsigned s = 0x0f;
    if (in_now & NG_IN_START1) s &= ~0x01u;
    if (in_now & NG_IN_SELECT1) s &= ~0x02u;
    if (in_now & NG_IN_START2) s &= ~0x04u;
    if (in_now & NG_IN_SELECT2) s &= ~0x08u;
    return s | 0x30;   /* no memory card */
}
static unsigned in_systype(void) { return 0xc0; }
static unsigned in_dipsw(void) { return 0xff; }

/* ---- the sound: the YM2610's samples at its own rate (the mixer raw: its
 * float resampler took a third of core 0), made into a display frame's 735
 * by linear interpolation, a few more or fewer to keep the ring half full ---- */

#define FRAME_OUT 735   /* 44100 / 60 */
#ifdef GEO_YM_SPLIT
static int16_t abuf[2];      /* unused: the samples are core 1's */
#else
static int16_t abuf[2048];   /* a frame: ~940 stereo samples at the chip's rate */
#endif
static int aout = -1;
static uint32_t a_pushed, a_dropped;

/* n stereo samples at the chip's rate (src) as a display frame's m or so at
 * 44.1 kHz into w; returns how many */
static int __not_in_flash_func(resample)(const int16_t *src, unsigned n, uint32_t *w) {
    static int cap;
    const int f = (int)frank_audio_free();
    if (f > cap) cap = f;
    const int target = 2 * FRAME_OUT < cap * 3 / 4 ? 2 * FRAME_OUT : cap * 3 / 4, queued = cap - f;
    int m = FRAME_OUT + (target - queued) / 64;
    if (m < FRAME_OUT - 12) m = FRAME_OUT - 12;
    if (m > FRAME_OUT + 12) m = FRAME_OUT + 12;
    const uint32_t step = (uint32_t)(((uint64_t)(n - 1) << 16) / (unsigned)(m - 1));
    uint32_t pos = 0;
    for (int i = 0; i < m; i++, pos += step) {
        const unsigned j = pos >> 16, fr = pos & 0xffff, j1 = j + 1 < n ? j + 1 : j;
        const int l = src[2 * j] + (((src[2 * j1] - src[2 * j]) * (int)fr) >> 16);
        const int r = src[2 * j + 1] + (((src[2 * j1 + 1] - src[2 * j + 1]) * (int)fr) >> 16);
        w[i] = (uint16_t)l | (uint32_t)(uint16_t)r << 16;
    }
    return m;
}

#ifdef GEO_YM_SPLIT
/* the chip of core 0 makes no sound: it logs each frame's writes
 * (geo_ymfm_take_log), queued here for core 1's second chip (neo_ym1.c),
 * which makes the samples a few at a time between the video's line builds,
 * then a frame's 44.1 kHz ones into the audio ring as it takes them */
void neo_ym1_init(void);
void neo_ym1_apply(uint32_t e);
void neo_ym1_sample(int16_t *lr);
void neo_ym1_voices(unsigned fm, bool ssg, bool adpcm_a, bool adpcm_b);
void neo_ym1_state_load(uint8_t *st);

#define YQ_LOG 2048u   /* log entries queued (a ring) */
#define YQ_FRAMES 4u
#ifndef NEO_C1_FETCH
#define NEO_C1_FETCH 1   /* core 1 fetches sprite rows for core 0 */
#endif
#define YQ_CHUNK 1u    /* samples a call of core1_idle: the video builds its lines between */
__attribute__((section(".psram_bss"))) static uint32_t yq_log[YQ_LOG];   /* read in order: PSRAM will do */
static struct { uint32_t at; uint16_t n, ns; } yq_frame[YQ_FRAMES];
static volatile uint32_t yq_log_head, yq_log_tail;     /* core 1 takes from head, core 0 puts at tail */
static volatile uint32_t yq_frame_head, yq_frame_tail;
static volatile bool ym1_on;
static uint32_t yq_lost, yq_waited;

static void __not_in_flash_func(on_audio)(size_t vals) {
    (void)vals;
    unsigned ln, ns;
    const uint32_t *log = geo_ymfm_take_log(&ln, &ns);
    neo_vpage_frame(log, ln);   /* the samples this frame starts, paged in before core 1 plays them */
    if (!ym1_on || ns > 1024) return;
    /* core 1 a frame behind at most: wait for it (never long: 100 ms, then a frame lost) */
    const uint32_t t0 = time_us_32();
    while (yq_frame_tail - yq_frame_head >= YQ_FRAMES || YQ_LOG - (yq_log_tail - yq_log_head) < ln) {
        if (time_us_32() - t0 > 100000) {
            yq_lost++;
            return;
        }
    }
    if (time_us_32() - t0 > 50) yq_waited++;
    uint32_t t = yq_log_tail;
    for (unsigned i = 0; i < ln; i++, t++) yq_log[t % YQ_LOG] = log[i];
    const uint32_t fi = yq_frame_tail % YQ_FRAMES;
    yq_frame[fi].at = yq_log_tail, yq_frame[fi].n = (uint16_t)ln, yq_frame[fi].ns = (uint16_t)ns;
    __dmb();
    yq_log_tail = t;
    yq_frame_tail = yq_frame_tail + 1;
}

/* core 1: the frame at the head, made and pushed a piece at a time */
static int16_t y1buf[2 * 1024];
static uint32_t y1out[FRAME_OUT + 16];
static unsigned y1_s, y1_k, y1_m, y1_pos;
static bool y1_pushing;

static volatile uint32_t c1_idle_us;   /* core 1's time with nothing to do (stat) */

static void __not_in_flash_func(core1_idle)(void) {
    if (NEO_C1_FETCH && ym1_on && geo_lspc_fetch_rows()) return;   /* core 0's sprite rows first: it waits for them */
    if (yq_frame_head == yq_frame_tail) {
        static uint32_t was;   /* idle from the last call to this one, if that one was idle too */
        const uint32_t now = time_us_32();
        if (was && now - was < 50) c1_idle_us += now - was;
        was = now;
        return;
    }
    __dmb();
    const uint32_t fi = yq_frame_head % YQ_FRAMES;
    const uint32_t at = yq_frame[fi].at;
    const unsigned n = yq_frame[fi].n, ns = yq_frame[fi].ns;
    if (!y1_pushing) {
        for (unsigned c = 0; c < YQ_CHUNK && y1_s < ns; c++, y1_s++) {
            for (; y1_k < n && GEO_YMLOG_SAMPLE(yq_log[(at + y1_k) % YQ_LOG]) <= y1_s; y1_k++)
                neo_ym1_apply(yq_log[(at + y1_k) % YQ_LOG]);
            neo_ym1_sample(y1buf + 2 * y1_s);
        }
        if (y1_s < ns) return;
        for (; y1_k < n; y1_k++) neo_ym1_apply(yq_log[(at + y1_k) % YQ_LOG]);
        y1_m = ns >= 2 && aout >= 0 ? (unsigned)resample(y1buf, ns, y1out) : 0;
        y1_pos = 0;
        y1_pushing = true;
        return;
    }
    if (y1_pos < y1_m) {
        const unsigned got = frank_audio_write(y1out + y1_pos, y1_m - y1_pos);
        y1_pos += got, a_pushed += got;
        if (y1_pos < y1_m) return;   /* the ring full: the rest when it has room */
    }
    y1_pushing = false;
    y1_s = y1_k = 0;
    __dmb();
    yq_log_head = at + n;
    yq_frame_head = yq_frame_head + 1;
}
#else
static void __not_in_flash_func(on_audio)(size_t vals) {
    const size_t n = vals / 2;   /* Geolith's raw mixer counts int16 values, both channels */
    if (aout < 0 || n < 2) return;
    uint32_t w[FRAME_OUT + 16];
    const int m = resample(abuf, n, w);
    const unsigned got = frank_audio_write(w, (unsigned)m);
    a_pushed += got, a_dropped += (unsigned)m - got;
}

static void __not_in_flash_func(core1_idle)(void) {}
#endif

static void on_log(int level, const char *fmt, ...) { (void)level, (void)fmt; }

/* the calendar from a fixed time (the board has no clock): the same as the
 * host's harness and tools/lr_ref.c give, so that a run can be compared */
static int fixed_start(int64_t *localsecs) {
    *localsecs = 1767268800;   /* 2026-01-01 12:00:00 */
    return 1;
}

/* ---- files ---- */

static void *load_file(const char *path, size_t *size) {
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) return NULL;
    const size_t n = f_size(&f);
    uint8_t *p = frank_psram_malloc(n);
    UINT br = 0;
    const uint32_t CH = 0x10000u;
    bool ok = p != NULL;
    for (size_t at = 0; ok && at < n; at += CH) {
        const UINT k = (UINT)(n - at < CH ? n - at : CH);
        ok = f_read(&f, p + at, k, &br) == FR_OK && br == k;
        frank_watchdog_feed();
    }
    f_close(&f);
    if (!ok) {
        free(p);
        return NULL;
    }
    *size = n;
    return p;
}

/* ---- a game, by its size:
 *   all of the .neo in PSRAM;
 *   or its sprites (the C ROM, the most of it) packed in flash after the
 *   firmware, the rest in PSRAM;
 *   or (a bigger one) the program, fix and Z80 ROMs in PSRAM, the samples
 *   (V) and as much of the sprites as fits in flash, the other sprites read
 *   from the card as they are drawn, 16 KB at a time, into the PSRAM left
 *   (a page cache: geo_lspc_set_cpage).
 * The flash copy: a 4 KB header (written last, so that a copy cut short is
 * never taken for a whole one) naming the .neo by its name, size and date,
 * then what is in flash; written again only when the game is another ---- */

#define CART_MAGIC 0x46434e47u   /* "GNCF" */
#define CART_LAYOUT 3u
#define PSRAM_SPARE (256u * 1024u)   /* kept free for the rest of the firmware */
#define VP_CACHE (1536u * 1024u)     /* the paged samples' cache (neo_vpage.c: 1.5 MB held KOF '98's) */
#define CPAGE 0x4000u                /* the sprites' page (paged games) */

typedef struct {
    uint32_t magic, layout;
    char name[48];
    uint32_t fsize, fdate, csz;
    uint32_t vsz, cflash;   /* paged: the samples' bytes, then the sprites' in flash */
    uint32_t pflash;        /* paged: the program's bytes in flash before them (0: in PSRAM) */
} cart_header_t;

static void screen(const char *l1, const char *l2);

static uint32_t cart_ofs(void) { return (frank_flash_free_offset() + 0xffffu) & ~0xffffu; }   /* a 64 KB block's start */
static uint32_t cart_room(void) {
    const uint32_t o = cart_ofs(), end = frank_flash_free_offset() + frank_flash_free_size();
    const uint32_t r = end > o + 0x10000u ? end - o - 0x10000u : 0;   /* the data after the header's block */
#ifdef NEO_CART_ROOM_MAX   /* (a bench variant: a board with less flash, -DNEO_DEFS="NEO_CART_ROOM_MAX=0") */
    return r < NEO_CART_ROOM_MAX ? r : NEO_CART_ROOM_MAX;
#else
    return r;
#endif
}
static uint8_t *cart_data(void) { return (uint8_t *)(XIP_BASE + cart_ofs() + 0x10000u); }

static bool cart_have(const cart_header_t *want) {
    return !memcmp((const void *)(XIP_BASE + cart_ofs()), want, sizeof *want);
}

static frank_flash_result_t flash_ok(frank_flash_result_t e) { return e == FRANK_FLASH_UNCHANGED ? FRANK_FLASH_OK : e; }

/* the writing's screen: the game's name, the megabytes, a bar (in the
 * screen's own colours: the PIO build's palette is staged before core 1
 * parks, and stays) */
#define BAR_W 200
#define BAR_Y 132
static void cart_progress(const char *name, uint32_t done, uint32_t total, bool whole) {
    char line[40];
    snprintf(line, sizeof line, "Into flash: %lu of %lu MB", (unsigned long)(done >> 20),
             (unsigned long)((total + 0xfffffu) >> 20));
    if (whole) screen(name, line);
    else neo_video_text(-1, 14, line, FG, BG);
    uint16_t *fb = neo_video_fb();
    const int x0 = (NEO_W - BAR_W) / 2, fill = total ? (int)((uint64_t)done * (BAR_W - 4) / total) : 0;
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < BAR_W; x++) {
            const bool edge = y == 0 || y == 9 || x == 0 || x == BAR_W - 1;
            const bool in = y >= 2 && y <= 7 && x >= 2 && x - 2 < fill;
            fb[(BAR_Y + y) * NEO_W + x0 + x] = edge ? NEO_RGB(160, 160, 200) : in ? FG : BG;
        }
}

/* parts of the .neo into flash, one after another from the data's start:
 * n of them, each `len[i]` bytes from `at[i]` in f, packed as sprites if
 * `pack[i]`; then the header */
static bool cart_write(FIL *f, int n, const uint32_t *at, const uint32_t *len, const bool *pack,
                       const bool *swap, const cart_header_t *h, const char *name) {
    const uint32_t base = cart_ofs(), BLK = 0x10000u, PG = 4096u;
    uint8_t *buf = frank_sram_malloc(PG);   /* SRAM: the flash takes no PSRAM while written */
    if (!buf) return false;
    uint32_t total = 0;
    for (int i = 0; i < n; i++) total += (len[i] + PG - 1) & ~(PG - 1);
    printf("flash: %s, %lu KB at 0x%08lx\n", name, (unsigned long)(total / 1024),
           (unsigned long)(XIP_BASE + base + BLK));
    /* core 1 parked in SRAM, so its line IRQ keeps the picture (locked out,
     * it has none: HSTX and PIO alike); the PIO screen's palette staged first */
    cart_progress(name, 0, total, true);
    for (int k = 0; k < 4; k++) neo_video_wait_vblank();
    const frank_flash_mode_t mode = neo_video_core1_park(true) ? FRANK_FLASH_CORE1_IDLE : FRANK_FLASH_CORE1_LOCKOUT;
    frank_flash_result_t e = flash_ok(frank_flash_erase(base, BLK, mode));
    bool ok = e == FRANK_FLASH_OK;
    uint32_t to = base + BLK, done = 0;
    for (int i = 0; ok && i < n; i++) {
        ok = f_lseek(f, at[i]) == FR_OK;
        for (uint32_t o = 0; ok && o < len[i]; o += PG, to += PG, done += PG) {
            if (((to - base) & (BLK - 1)) == 0) {
                e = flash_ok(frank_flash_erase(to, BLK, mode));
                ok = e == FRANK_FLASH_OK;
                frank_watchdog_feed();
                cart_progress(name, done, total, false);
            }
            const uint32_t k = len[i] - o < PG ? len[i] - o : PG;
            UINT br = 0;
            ok = ok && f_read(f, buf, k, &br) == FR_OK && br == k;
            if (!ok) break;
            memset(buf + k, 0, PG - k);
            if (pack[i]) geo_lspc_cpack(buf, buf, k);
            if (swap[i])   /* the program as geo_m68k_postload leaves it: 16-bit words swapped */
                for (uint32_t j = 0; j + 1 < PG; j += 2) {
                    const uint8_t t = buf[j];
                    buf[j] = buf[j + 1], buf[j + 1] = t;
                }
            e = flash_ok(frank_flash_program(to, buf, PG, mode));
            ok = e == FRANK_FLASH_OK;
        }
    }
    if (ok) {
        memset(buf, 0xff, PG);
        memcpy(buf, h, sizeof *h);
        e = flash_ok(frank_flash_program(base, buf, FRANK_FLASH_PAGE_SIZE, mode));
        ok = e == FRANK_FLASH_OK;
    }
    cart_progress(name, total, total, false);
    neo_video_core1_park(false);
    free(buf);
    if (e != FRANK_FLASH_OK) printf("flash: %s\n", frank_flash_result_text(e));
    xip_cache_invalidate_range(base, BLK + total);
    printf("flash: %s\n", ok && cart_have(h) ? "written" : "FAILED");
    return ok && cart_have(h);
}

/* ---- the sprites' page cache (paged games) ---- */

static FIL cp_file;              /* the .neo, open while the game runs */
static uint32_t cp_c_at;         /* the C ROM's start in it */
static uint32_t cp_flash_pages;  /* the first pages, in flash */
static const uint8_t *cp_flash;
static uint16_t *cp_tab;         /* SRAM: each other page's slot, or 0xffff */
static uint8_t *cp_cache;        /* PSRAM: the slots */
static uint16_t *cp_owner;       /* SRAM: each slot's page (0xffff: none) */
static uint8_t *cp_ref;          /* SRAM: used since the hand passed */
static uint32_t *cp_job;         /* SRAM: the line job that used it last */
static unsigned cp_slots, cp_hand;
static uint32_t cp_misses, cp_miss_us, cp_read_us;

static const uint8_t *__not_in_flash_func(cp_page)(uint32_t page, uint32_t job) {
    if (page < cp_flash_pages) return cp_flash + page * CPAGE;
    const uint32_t q = page - cp_flash_pages;
    unsigned slot = cp_tab[q];
    if (slot == 0xffffu) {
        /* a miss: the clock's next slot not used lately nor by this line */
        const uint32_t t0 = time_us_32();
        for (unsigned tries = 0;; tries++) {
            slot = cp_hand;
            cp_hand = cp_hand + 1 == cp_slots ? 0 : cp_hand + 1;
            if (tries > 2 * cp_slots) break;   /* (never: more slots than a line's sprites) */
            if (job - cp_job[slot] <= 1u) continue;   /* this line's, or the one waiting to be drawn */
            if (cp_ref[slot]) { cp_ref[slot] = 0; continue; }
            break;
        }
        if (cp_owner[slot] != 0xffffu) cp_tab[cp_owner[slot]] = 0xffffu;
        uint8_t *d = cp_cache + slot * CPAGE;
        UINT br = 0;
        const uint32_t r0 = time_us_32();
        if (f_lseek(&cp_file, cp_c_at + page * CPAGE) != FR_OK || f_read(&cp_file, d, CPAGE, &br) != FR_OK)
            br = 0;
        cp_read_us += time_us_32() - r0;
        memset(d + br, 0, CPAGE - br);
        geo_lspc_cpack(d, d, CPAGE);
        cp_owner[slot] = (uint16_t)q;
        cp_tab[q] = (uint16_t)slot;
        cp_misses++;
        cp_miss_us += time_us_32() - t0;
    }
    cp_ref[slot] = 1;
    cp_job[slot] = job;
    return cp_cache + slot * CPAGE;
}

/* ---- the plan ---- */

enum { GAME_NONE, GAME_PSRAM, GAME_CFLASH, GAME_PAGED };

typedef struct {
    int mode;
    FILINFO fi;
    uint32_t sz[6];       /* P S M V1 V2 C */
    uint32_t v_at, c_at;  /* in the .neo */
    uint32_t vsz;         /* V1 + V2 */
    size_t psram;         /* what goes into PSRAM (the .neo's first bytes; with pflash its header, S and M) */
    uint32_t cflash;      /* paged: the sprites' bytes in flash */
    bool pflash;          /* paged: the program in flash too */
    uint32_t vflash;      /* paged: the samples' bytes in flash, if not all of them (the rest
                           * paged in from the card: neo_vpage.c) */
    uint32_t ngh;
    bool noflash;         /* paged: nothing in flash (a board with little of it: M1, PC), all
                           * but the sprites in PSRAM, the sprites all from the card */
} plan_t;

static bool game_plan(const char *path, size_t reserve, plan_t *pl) {
    memset(pl, 0, sizeof *pl);
    FIL f;
    uint8_t h[44];
    UINT br = 0;
    if (f_stat(path, &pl->fi) != FR_OK || f_open(&f, path, FA_READ) != FR_OK) return false;
    const bool ok = f_read(&f, h, sizeof h, &br) == FR_OK && br == sizeof h && !memcmp(h, "NEO\1", 4);
    f_close(&f);
    if (!ok) return false;
    memcpy(pl->sz, h + 4, sizeof pl->sz);
    pl->v_at = 4096u + pl->sz[0] + pl->sz[1] + pl->sz[2];
    pl->vsz = pl->sz[3] + pl->sz[4];
    pl->c_at = pl->v_at + pl->vsz;
    const size_t room = frank_psram_free() > reserve + PSRAM_SPARE ? frank_psram_free() - reserve - PSRAM_SPARE : 0;
    if ((size_t)pl->fi.fsize <= room) {
        pl->mode = GAME_PSRAM, pl->psram = (size_t)pl->fi.fsize;
        return true;
    }
    if (pl->sz[5] <= cart_room() && pl->c_at <= room) {
        pl->mode = GAME_CFLASH, pl->psram = pl->c_at;
        return true;
    }
    /* paged: the samples into flash, and at least 2 MB of PSRAM for the cache */
    const uint32_t vpad = (pl->vsz + 0xffffu) & ~0xffffu;
    if (vpad <= cart_room() && pl->v_at + 2048u * 1024u <= room) {
        pl->mode = GAME_PAGED, pl->psram = pl->v_at;
        const uint32_t left = (cart_room() - vpad) & ~(CPAGE - 1);
        pl->cflash = pl->sz[5] < left ? pl->sz[5] : left;
        return true;
    }
    /* the program too into flash: not for a game that writes into it
     * (Super Bubble Pop's patch); KOF '98's protection writes into its first
     * 64 KB, which get a copy of their own (geo_m68k_set_p_lo) */
    uint32_t ngh;
    memcpy(&ngh, h + 40, 4);
    pl->ngh = ngh;
    const uint32_t ppad = (pl->sz[0] + 4095u) & ~4095u;
    const size_t small = 4096u + pl->sz[1] + pl->sz[2];
    if (ngh != 0xfedc && ppad + vpad <= cart_room() && small + 2048u * 1024u <= room) {
        pl->mode = GAME_PAGED, pl->psram = small, pl->pflash = true;
        const uint32_t left = (cart_room() - ppad - vpad) & ~(CPAGE - 1);
        pl->cflash = pl->sz[5] < left ? pl->sz[5] : left;
        return true;
    }
    /* the samples too big for the flash (KOF '98's 16 MB): the program and as
     * many samples as fit in flash, the rest paged in (VP_CACHE of PSRAM),
     * the sprites all paged in */
    if (ngh != 0xfedc && ppad + 0x100000u <= cart_room() && small + VP_CACHE + 2048u * 1024u <= room) {
        pl->mode = GAME_PAGED, pl->psram = small, pl->pflash = true;
        pl->vflash = (cart_room() - ppad) & ~0xffffu;
        return true;
    }
    /* nothing in flash: the samples too in PSRAM, 2 MB at least left for the cache */
    if (pl->c_at + 2048u * 1024u <= room) {
        pl->mode = GAME_PAGED, pl->psram = pl->c_at, pl->noflash = true;
        return true;
    }
    return false;
}

static int game_mode;
static plan_t game_pl;
static char game_path[96];

/* the cache's tables: the arena's spare bytes first (the PIO build's), then
 * the SRAM heap while it keeps CP_SRAM_KEEP for the rest of the run, then
 * the PSRAM (slower: a board with little SRAM, a second USB host on HSTX) */
#define CP_SRAM_KEEP 2048u
static void *cp_sram(size_t n) {
    void *p = neo_arena_spare((uint32_t)n);
    if (p) return p;
    p = frank_sram_malloc(n + CP_SRAM_KEEP);   /* (room for it and the margin) */
    if (p) {
        free(p);
        p = frank_sram_malloc(n);
    }
    if (p) return p;
    printf("run: a cache table of %u bytes in PSRAM (no SRAM left)\n", (unsigned)n);
    return frank_psram_malloc(n);
}

static uint32_t cp_v_at;   /* the samples' start in the .neo (neo_vpage.c's reads) */
static bool vp_read_card(uint32_t at, void *dst, uint32_t n) {
    UINT br = 0;
    return f_lseek(&cp_file, cp_v_at + at) == FR_OK && f_read(&cp_file, dst, n, &br) == FR_OK && br == n;
}
static void *vp_sram(uint32_t n) { return cp_sram(n); }

static bool cp_setup(void) {
    const plan_t pl = game_pl;
    const char *path = game_path;
    /* the paged samples' cache first: the sprites' takes the PSRAM left */
    uint8_t *vcache = pl.vflash ? frank_psram_malloc(VP_CACHE) : NULL;
    if (pl.vflash && !vcache) {
        printf("run: %s: no room for its samples' cache\n", path);
        return false;
    }
    {
        /* the cache: the PSRAM left, its tables in SRAM */
        const uint32_t pages = (pl.sz[5] + CPAGE - 1) / CPAGE, fpages = pl.cflash / CPAGE;
        const size_t left = frank_psram_free() > PSRAM_SPARE ? frank_psram_free() - PSRAM_SPARE : 0;
        cp_slots = (unsigned)(left / CPAGE);
        if (cp_slots > 0xfff0u) cp_slots = 0xfff0u;
        cp_cache = frank_psram_malloc((size_t)cp_slots * CPAGE);
        cp_tab = cp_sram((pages - fpages) * sizeof *cp_tab + 2);
        cp_owner = cp_sram(cp_slots * sizeof *cp_owner);
        cp_ref = cp_sram(cp_slots);
        cp_job = cp_sram(cp_slots * sizeof *cp_job);
        if (!cp_cache || !cp_tab || !cp_owner || !cp_ref || !cp_job || f_open(&cp_file, path, FA_READ) != FR_OK) {
            printf("run: %s: no room for its sprites' cache\n", path);
            return false;
        }
        memset(cp_tab, 0xff, (pages - fpages) * sizeof *cp_tab);
        memset(cp_owner, 0xff, cp_slots * sizeof *cp_owner);
        memset(cp_ref, 0, cp_slots);
        for (unsigned i = 0; i < cp_slots; i++) cp_job[i] = 0xffffffffu;
        cp_hand = 0;
        cp_c_at = pl.c_at;
        cp_flash_pages = fpages;
        geo_lspc_set_cpage(cp_page);
        printf("run: %s: sprites %lu KB in flash, a cache of %u KB for the other %lu KB\n", path,
               (unsigned long)(pl.cflash / 1024), cp_slots * (CPAGE / 1024),
               (unsigned long)((pl.sz[5] - pl.cflash) / 1024));
    }
    if (pl.vflash) {   /* the samples past the flash's: paged in too */
        cp_v_at = pl.v_at;
        if (!neo_vpage_setup(pl.vsz, pl.vflash, pl.sz[4] ? pl.sz[3] : 0, vcache, VP_CACHE >> NEO_VPAGE_SHIFT,
                             vp_sram, vp_read_card)) {
            printf("run: %s: no room for its samples' tables\n", path);
            return false;
        }
        printf("run: %s: samples %lu KB in flash, a cache of %u KB for the other %lu KB\n", path,
               (unsigned long)(pl.vflash / 1024), VP_CACHE / 1024, (unsigned long)((pl.vsz - pl.vflash) / 1024));
    }
    return true;
}

/* the game into memory (and flash): what geo_neo_load takes, NULL if not */
static void *game_load(const char *name, size_t reserve, size_t *n) {
    char path[96];
    game_path_of(name, path, sizeof path);
    plan_t pl;
    if (!game_plan(path, reserve, &pl)) {
        printf("run: %s: not there, or too big (%lu KB; PSRAM free %u KB, flash %lu KB)\n", path,
               (unsigned long)(pl.fi.fsize / 1024), (unsigned)(frank_psram_free() / 1024),
               (unsigned long)(cart_room() / 1024));
        return NULL;
    }
    geo_neo_set_c(NULL);
    geo_m68k_set_p_lo(NULL);
    neo_vpage_off();
    geo_neo_set_p(NULL);
    geo_neo_set_v(NULL, NULL);
    geo_lspc_set_cpack(NULL);
    geo_lspc_set_cpage(NULL);
    if (pl.mode == GAME_PAGED && pl.noflash) {   /* the sprites all paged in, none in flash */
        cp_flash = NULL;
    } else if (pl.mode != GAME_PSRAM) {
        cart_header_t h = {CART_MAGIC, CART_LAYOUT, {0}, (uint32_t)pl.fi.fsize,
                           (uint32_t)pl.fi.fdate << 16 | pl.fi.ftime, pl.sz[5], 0, 0};
        snprintf(h.name, sizeof h.name, "%s", base_name(path));
        uint32_t at[3], len[3];
        bool pack[3] = {false, false, false}, swap[3] = {false, false, false};
        int parts = 0;
        if (pl.mode == GAME_CFLASH) {
            at[0] = pl.c_at, len[0] = pl.sz[5], pack[0] = true, parts = 1;
        } else {
            const uint32_t vin = pl.vflash ? pl.vflash : pl.vsz;   /* the samples' bytes in flash */
            h.vsz = vin, h.cflash = pl.cflash, h.pflash = pl.pflash ? pl.sz[0] : 0;
            if (pl.pflash) at[parts] = 4096u, len[parts] = pl.sz[0], swap[parts++] = true;
            at[parts] = pl.v_at, len[parts++] = vin;
            if (pl.cflash) at[parts] = pl.c_at, len[parts] = pl.cflash, pack[parts++] = true;
        }
        if (!cart_have(&h)) {
            FIL f;
            if (f_open(&f, path, FA_READ) != FR_OK) return NULL;
            const bool ok = cart_write(&f, parts, at, len, pack, swap, &h, name);
            f_close(&f);
            if (!ok) return NULL;
            /* the picture does not come back from so many flash writes (core 1
             * parked for each): the board starts again, and finds it in flash */
            if (f_open(&f, AUTORUN_FILE, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {   /* back into it */
                UINT bw = 0;
                f_write(&f, path, strlen(path), &bw);
                f_close(&f);
            }
            printf("run: %s is in flash; starting again\n", name);
            speed_boot_done();   /* (a restart of our own: the clocks worked) */
            frank_reboot_clean(false);
        }
        if (pl.mode == GAME_CFLASH) {
            geo_neo_set_c(cart_data());
            geo_lspc_set_cpack(cart_data());
        } else {
            uint8_t *v = cart_data();   /* cart_write: each part from a 4 KB boundary */
            if (pl.pflash) {
                geo_neo_set_p(v);
                if (pl.ngh == 0x242) {   /* KOF '98: its protection writes into the first 64 KB: a copy */
                    uint8_t *lo = frank_psram_malloc(0x10000);
                    if (lo) memcpy(lo, v, 0x10000);
                    geo_m68k_set_p_lo(lo);
                }
                v += (pl.sz[0] + 4095u) & ~4095u;
            }
            geo_neo_set_v(v, pl.sz[4] ? v + pl.sz[3] : v);
            cp_flash = v + (((pl.vflash ? pl.vflash : pl.vsz) + 4095u) & ~4095u);
            geo_neo_set_c((uint8_t *)cp_flash);
        }
    }
    FIL f;
    if (f_open(&f, path, FA_READ) != FR_OK) return NULL;
    uint8_t *p = frank_psram_malloc(pl.psram);
    UINT br = 0;
    const uint32_t CH = 0x10000u;
    bool ok = p != NULL;
    /* the .neo's first bytes; with the program in flash, its header then S and M */
    const size_t first = pl.pflash ? 4096u : pl.psram;
    for (size_t at = 0; ok && at < pl.psram;) {
        if (at == first) ok = f_lseek(&f, 4096u + pl.sz[0]) == FR_OK;
        const size_t end = at < first ? first : pl.psram;
        const UINT k = (UINT)(end - at < CH ? end - at : CH);
        ok = ok && f_read(&f, p + at, k, &br) == FR_OK && br == k;
        at += k;
        frank_watchdog_feed();
    }
    f_close(&f);
    if (!ok) {
        free(p);
        return NULL;
    }
    *n = pl.psram;
    game_mode = pl.mode;
    game_pl = pl;
    snprintf(game_path, sizeof game_path, "%s", path);
    printf("run: %s: %lu KB in PSRAM (%s)\n", path, (unsigned long)(pl.psram / 1024),
           pl.mode == GAME_PSRAM ? "all of it" : pl.mode == GAME_CFLASH ? "its sprites in flash"
           : pl.noflash ? "paged, nothing in flash" : "paged");
    return p;
}

/* ---- the screen before a game runs ---- */

static void screen(const char *l1, const char *l2) {
    neo_video_clear(BG);
    neo_video_text(-1, 2, "frank-neogeo " FW_VERSION, NEO_RGB(160, 160, 200), BG);
    if (l1) neo_video_text(-1, 12, l1, FG, BG);
    if (l2) neo_video_text(-1, 14, l2, FG, BG);
}

/* ---- the state ---- */

static char game_name[48];
static bool running;
static char pending_run[300];
static bool pending_shot;
static uint32_t played0, skip_sum, skip_n, draw_sum, draw_n;
static uint32_t frames_run, stat_frames, emu_sum, emu_max, stat_since, late0, skip0;

static void *pre_neo;
static size_t pre_n;

static char cur_game[300];   /* the game started (a restart for new clocks goes back to it) */

static bool start(const char *name) {
    snprintf(cur_game, sizeof cur_game, "%s", name);
    char path[96];
    game_path_of(name, path, sizeof path);
    screen(name, "Loading");
    frank_crumb(STAGE_LOAD, 0);
    running = pacing = false;
    size_t n = pre_n;
    void *neo = pre_neo;   /* loaded before the BIOS (main): its zip's hole not in the way */
    pre_neo = NULL;
    if (!neo) neo = game_load(name, 0, &n);
    if (!neo) {
        printf("run: %s: cannot load\n", path);
        screen(name, "Cannot load it");
        return false;
    }
    if (game_mode == GAME_PAGED && !cp_setup()) {
        screen(name, "No room for it");
        return false;
    }
    if (!geo_neo_load(neo, n)) {
        printf("run: %s: not a .neo\n", path);
        free(neo);
        return false;
    }
    geo_reset(1);
#ifdef GEO_YM_SPLIT
    neo_ym1_init();
    __dmb();
    ym1_on = true;
#endif
    snprintf(game_name, sizeof game_name, "%s", base_name(name));
    FIL f;
    UINT bw = 0;
    if (f_open(&f, LAST_FILE, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        f_write(&f, name, strlen(name), &bw);
        f_close(&f);
    }
    neo_video_clear(0);
    printf("run: %s, %u bytes; SRAM free %u, PSRAM free %u\n", path, (unsigned)n, (unsigned)frank_sram_free(),
           (unsigned)frank_psram_free());
    frames_run = 0;
    running = pacing = true;
    return true;
}

/* ---- the console ---- */

static void cmd_run(const char *a) {
    while (*a == ' ') a++;
    snprintf(pending_run, sizeof pending_run, "%s", a);
}

static void cmd_stat(const char *a) {
    (void)a;
    const uint32_t now = time_us_32(), us = now - stat_since;
    const uint32_t late = neo_video_late_rows(), skipped = neo_video_skipped();
    printf("stat: %s: %lu frames in %lu ms (%lu.%lu fps), emulation avg %lu us max %lu us, late rows %lu, "
           "frames not drawn %lu; audio pushed %lu dropped %lu free %u, played %lu Hz\n",
           game_name, (unsigned long)stat_frames, (unsigned long)(us / 1000),
           (unsigned long)(us ? (uint64_t)stat_frames * 1000000u / us : 0),
           (unsigned long)(us ? ((uint64_t)stat_frames * 10000000u / us) % 10 : 0),
           (unsigned long)(stat_frames ? emu_sum / stat_frames : 0), (unsigned long)emu_max,
           (unsigned long)(late - late0), (unsigned long)(skipped - skip0), (unsigned long)a_pushed,
           (unsigned long)a_dropped, aout >= 0 ? frank_audio_free() : 0,
           (unsigned long)(us && aout >= 0 ? (uint64_t)(frank_audio_consumed() - played0) * 1000000u / us : 0));
    played0 = aout >= 0 ? frank_audio_consumed() : 0;
    printf("stat: core 1 idle %lu%%\n", (unsigned long)(us ? (uint64_t)c1_idle_us * 100 / us : 0));
    c1_idle_us = 0;
    printf("stat: frames drawn %lu avg %lu us, not drawn %lu avg %lu us\n", (unsigned long)draw_n,
           (unsigned long)(draw_n ? draw_sum / draw_n : 0), (unsigned long)skip_n, (unsigned long)(skip_n ? skip_sum / skip_n : 0));
    skip_sum = skip_n = draw_sum = draw_n = 0;
    {
        extern unsigned long geo_lines_same, geo_lines_drawn;
        printf("stat: lines as before %lu, drawn %lu\n", geo_lines_same, geo_lines_drawn);
        geo_lines_same = geo_lines_drawn = 0;
    }
    if (game_mode == GAME_PAGED) {
        printf("stat: sprite cache: %lu misses, %lu ms (%lu ms of it the card's)\n", (unsigned long)cp_misses,
               (unsigned long)(cp_miss_us / 1000), (unsigned long)(cp_read_us / 1000));
        neo_vpage_stat();
        cp_misses = cp_miss_us = cp_read_us = 0;
    }
#ifdef GEO_YM_SPLIT
    printf("stat: ym1: frames queued %lu, waited for %lu, lost %lu, log lost %u\n",
           (unsigned long)(yq_frame_tail - yq_frame_head), (unsigned long)yq_waited, (unsigned long)yq_lost,
           geo_ymfm_log_lost());
#endif
    stat_frames = emu_sum = emu_max = 0;
    late0 = late, skip0 = skipped, stat_since = now;
}

static void cmd_shot(const char *a) {
    (void)a;
    pending_shot = true;
}

static void shot_save(void) {
    FIL f;
    UINT bw = 0;
    if (f_open(&f, "/neogeo/shot.raw", FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        f_write(&f, neo_video_fb(), NEO_W * NEO_H * 2, &bw);
        f_close(&f);
    }
    printf("shot: frame %lu, %u bytes\n", (unsigned long)frames_run, bw);
}

static void cmd_prof(const char *a) { frank_prof_start((uint32_t)atoi(a)); }
static void cmd_fskip(const char *a) {
    frameskip_on = atoi(a) != 0;
    frameskip_all = atoi(a) == 2;
    printf("fskip: %s\n", frameskip_on ? "on" : "off");
}
static void cmd_crt(const char *a) {   /* the CRT look for now (not saved) */
    const int c = atoi(a);
    neo_video_set_crt(c);
    printf("crt: %d\n", c);
}
static void cmd_prof1(const char *a) { frank_prof_start_core1((uint32_t)atoi(a)); }

static void run_frame(void) {
    frank_crumb(STAGE_EMULATE, frames_run);
    in_now = neo_input_frame();
    const uint32_t t0 = time_us_32();
    /* behind the display: the frame emulated (its sound made) but not drawn,
     * up to 3 in a row, so the picture still moves */
    static int skips;
    const bool skip = ((neo_video_frame_begin() > 0 && frameskip_on && skips < 3) || frameskip_all) && !pending_shot;
    skips = skip ? skips + 1 : 0;
    if (skip) neo_video_count_skipped();
    geo_lspc_set_frameskip(skip);
    geo_exec();
    const uint32_t us = time_us_32() - t0;
    neo_video_frame_end();
    if (us > emu_max) emu_max = us;
    emu_sum += us;
    if (skip) skip_sum += us, skip_n++;
    else draw_sum += us, draw_n++;
    stat_frames++;
    if (++frames_run == 600) speed_boot_done();   /* 10 s of a game at the chosen clocks: they work */
}

/* ---- the menus (src/ui, after frank-genesis) ---- */

/* the in-game menu's memory (menu_lend): its two screens, its small things */
#define MENU_SCREENS (2u * 640u * 480u)
#define MENU_SMALL (INGAME_SLOTS * THUMB_W * THUMB_H + THUMB_W * THUMB_H + 16u * 1024u)

/* the sound output and volume of the settings */
static void apply_audio_out(void) {
    static const int outs[AOUT_COUNT] = {FRANK_AUDIO_AUTO, FRANK_AUDIO_HDMI, FRANK_AUDIO_I2S, FRANK_AUDIO_PWM,
                                         FRANK_AUDIO_HAT, -1};
    const int o = outs[g_set.audio_out < AOUT_COUNT ? g_set.audio_out : 0];
    if (o < 0) {
        aout = -1;
        return;
    }
    aout = aout < 0 ? frank_audio_init((frank_audio_out_t)o, 44100) : frank_audio_switch((frank_audio_out_t)o, 44100);
    if (aout < 0) aout = frank_audio_init(FRANK_AUDIO_AUTO, 44100);
}

static void settings_apply(void) {
    frameskip_on = g_set.frameskip == SKIP_AUTO;
    neo_video_set_crt(g_set.crt);
    neo_ym1_voices((unsigned)(g_set.channel[CH_FM1] | g_set.channel[CH_FM2] << 1 | g_set.channel[CH_FM3] << 2 |
                              g_set.channel[CH_FM4] << 3),
                   g_set.channel[CH_SSG], g_set.channel[CH_ADPCMA], g_set.channel[CH_ADPCMB]);
    if (aout < 0 && g_set.audio_out != AOUT_OFF) apply_audio_out();
    if (aout >= 0) frank_audio_set_volume(g_set.volume ? (unsigned)(10 - g_set.volume) : 16u);
}

static bool aout_available(int a) {
    static const int outs[AOUT_COUNT] = {FRANK_AUDIO_AUTO, FRANK_AUDIO_HDMI, FRANK_AUDIO_I2S, FRANK_AUDIO_PWM,
                                         FRANK_AUDIO_HAT, -1};
    return outs[a] < 0 || outs[a] == FRANK_AUDIO_AUTO || frank_audio_available((frank_audio_out_t)outs[a]);
}

static void save_settings(void) { settings_save(); }

static int input_present(int in) {
    if (in == IN_KBD) return frank_input_keyboard() != FRANK_KBD_NONE;
    return -1;
}

static void __attribute__((noreturn)) restart_into(const char *path);

/* ~C clocks P F~: the memory clocks (MHz, the nearest step not above),
 * saved, and a restart into them */
static void cmd_clocks(const char *a) {
    int p = 0, f = 0;
    char t[48];
    speed_text(t, sizeof t);
    if (sscanf(a, "%d %d", &p, &f) != 2) {
        printf("clocks: %s now; clocks PSRAM FLASH (MHz) to change\n", t);
        return;
    }
    char line[48];
    snprintf(line, sizeof line, "psram_freq = %d", p);
    settings_apply_line(line);
    snprintf(line, sizeof line, "flash_mhz = %d", f);
    settings_apply_line(line);
    printf("clocks: %u / %u MHz from the restart\n", set_psram_mhz[g_set.psram], set_flash_mhz[g_set.flash]);
    restart_into(running && cur_game[0] ? cur_game : NULL);
}

static void run_settings(void) {
    settings_ui_ctx_t c = {
        .board = FRANK_BOARD_ID, .version = FW_VERSION, .apply = settings_apply,
        .apply_audio_out = apply_audio_out, .aout_available = aout_available, .save = save_settings,
        .input_present = input_present, .psram_steps = speed_psram_steps(), .flash_steps = speed_flash_steps(),
    };
    const uint8_t psram = g_set.psram, flash = g_set.flash;
    settings_ui_run(&c);
    /* new memory clocks: from a fresh start (speed_apply), into the game again */
    if (g_set.psram != psram || g_set.flash != flash) {
        printf("clocks: changed, restarting\n");
        restart_into(running && cur_game[0] ? cur_game : NULL);
    }
}

/* the board starts again into a game (path), or the browser (NULL) */
static void __attribute__((noreturn)) restart_into(const char *path) {
    if (path) {
        char p[300];
        game_path_of(path, p, sizeof p);
        FIL f;
        UINT bw = 0;
        if (f_open(&f, AUTORUN_FILE, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
            f_write(&f, p, strlen(p), &bw);
            f_close(&f);
        }
        printf("run: %s after a restart\n", p);
    }
    settings_save();
    speed_boot_done();   /* (a restart of our own: the clocks worked) */
    frank_reboot_clean(false);
}

static bool console_run_pending(void) { return pending_run[0] != 0; }

/* the welcome screen, then the browser until a game is chosen (the board
 * then starts again into it) */
static void __attribute__((noreturn)) menus(void) {
    neo_video_set_ui(true);
    ui_init();
    if (g_set.welcome) {
        char clocks[48];
        speed_text(clocks, sizeof clocks);
        welcome_run(FRANK_BOARD_ID, FW_VERSION, clocks);
    }
    speed_boot_done();   /* the browser up at the chosen clocks: they work */
    char path[300];
    for (;;) {
        frank_crumb(STAGE_MENU, 0);
        const browser_result_t r = browser_run(path, sizeof path, FRANK_BOARD_ID, FW_VERSION, console_run_pending);
        if (r == BROWSER_SETTINGS) {
            run_settings();
            continue;
        }
        restart_into(r == BROWSER_PLAY ? path : pending_run);
    }
}

/* F12 on a keyboard, Select + Start or Home on a pad: the in-game menu */
static bool menu_pressed(void) {
    const uint32_t p = frank_input_pad(0) | frank_input_pad(1) | neo_input_injected();
    const bool now = frank_input_key_held(KEY_F12) || (p & FRANK_PAD_HOME) ||
                     (p & (FRANK_PAD_SELECT | FRANK_PAD_START)) == (FRANK_PAD_SELECT | FRANK_PAD_START);
    static bool was;
    const bool edge = now && !was;
    was = now;
    return edge;
}

/* the paused picture for the menu's backdrop: 64 colours (4 levels a channel) */
static uint8_t *shot_px;   /* PSRAM: SHOT_W x SHOT_H */
static uint8_t shot_rgb[64][3];

static void take_shot(void) {
    if (!shot_px) shot_px = frank_psram_malloc(SHOT_W * SHOT_H);
    if (!shot_px) return;
    for (int i = 0; i < 64; i++) {
        shot_rgb[i][0] = (uint8_t)((i >> 4 & 3) * 85);
        shot_rgb[i][1] = (uint8_t)((i >> 2 & 3) * 85);
        shot_rgb[i][2] = (uint8_t)((i & 3) * 85);
    }
    memset(shot_px, 0, SHOT_W * SHOT_H);
    const uint16_t *fb = neo_video_fb();
    const int ox = (SHOT_W - NEO_W) / 2, oy = (SHOT_H - NEO_H) / 2;
    for (int y = 0; y < NEO_H; y++)
        for (int x = 0; x < NEO_W; x++) {
            const uint16_t v = fb[y * NEO_W + x];   /* BGR555 */
            const unsigned r = (v & 31) >> 3, g = (v >> 5 & 31) >> 3, b = (v >> 10 & 31) >> 3;
            shot_px[(oy + y) * SHOT_W + ox + x] = (uint8_t)(r << 4 | g << 2 | b);
        }
}

/* ---- save states: /neogeo/saves/<game>.s<N>: "NGS1", the slot's picture
 * (THUMB_W x THUMB_H of the 64 shot colours), the state's size and the
 * state (Geolith's). Made and taken with the game back in the arena for the
 * moment (the screen showing it), the state's buffer the menu's screens ---- */

#define SAVE_MAGIC 0x3153474Eu   /* "NGS1" */
static uint8_t *menu_arena_dst;   /* where the game's arena is put aside (menu_lend) */

static void slot_path(int slot, char *p, size_t n) {
    char base[96];
    snprintf(base, sizeof base, "%s", game_name);
    char *dot = strrchr(base, '.');
    if (dot) *dot = 0;
    snprintf(p, n, "/neogeo/saves/%s.s%d", base, slot + 1);
}

static bool slot_thumb(int slot, uint8_t *thumb) {
    char p[160];
    slot_path(slot, p, sizeof p);
    FIL f;
    UINT br = 0;
    uint32_t magic = 0;
    if (f_open(&f, p, FA_READ) != FR_OK) return false;
    const bool ok = f_read(&f, &magic, 4, &br) == FR_OK && br == 4 && magic == SAVE_MAGIC &&
                    f_read(&f, thumb, THUMB_W * THUMB_H, &br) == FR_OK && br == THUMB_W * THUMB_H;
    f_close(&f);
    return ok;
}

/* the game in the arena for a moment, shown; back aside after */
static void game_borrow(void) {
    neo_video_set_ui(false);
    neo_arena_game_in();
    neo_video_game_ready();
}
static void game_return(void) {
    neo_arena_game_out(menu_arena_dst);
    geo_set_state_buffer(NULL);
    neo_video_set_ui(true);
    ingame_refresh();
}

static bool save_slot(int slot) {
    static uint8_t *thumb;
    if (!thumb) thumb = ui_hal_alloc(THUMB_W * THUMB_H);
    if (!thumb) return false;
    ingame_make_thumb(shot_px, thumb);
    f_mkdir("/neogeo/saves");
    char p[160];
    slot_path(slot, p, sizeof p);
    game_borrow();
    geo_set_state_buffer(ui_bg);   /* the menu's screens: free while the game is shown */
    const uint8_t *st = geo_state_save_raw();
    const uint32_t size = (uint32_t)geo_serial_size();
    FIL f;
    UINT bw = 0;
    const uint32_t magic = SAVE_MAGIC;
    bool ok = size <= MENU_SCREENS && f_open(&f, p, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK;
    if (ok) {
        ok = f_write(&f, &magic, 4, &bw) == FR_OK && f_write(&f, thumb, THUMB_W * THUMB_H, &bw) == FR_OK &&
             f_write(&f, &size, 4, &bw) == FR_OK && f_write(&f, st, size, &bw) == FR_OK && bw == size;
        ok = f_close(&f) == FR_OK && ok;
    }
    printf("save: %s, %lu bytes: %s\n", p, (unsigned long)size, ok ? "ok" : "FAILED");
    game_return();
    return ok;
}

/* core 1's sound chip paused (its queue run out), so it can be given a state */
static void ym1_pause(void) {
    ym1_on = false;
    const uint32_t t0 = time_us_32();
    while (yq_frame_head != yq_frame_tail && time_us_32() - t0 < 500000) tight_loop_contents();
}
static void ym1_resume(void) {
    y1_s = y1_k = 0, y1_pushing = false;
    __dmb();
    ym1_on = true;
}

static bool load_slot(int slot) {
    char p[160];
    slot_path(slot, p, sizeof p);
    FIL f;
    UINT br = 0;
    uint32_t magic = 0, size = 0;
    if (f_open(&f, p, FA_READ) != FR_OK) return false;
    bool ok = f_read(&f, &magic, 4, &br) == FR_OK && magic == SAVE_MAGIC &&
              f_lseek(&f, 4 + THUMB_W * THUMB_H) == FR_OK && f_read(&f, &size, 4, &br) == FR_OK &&
              size <= MENU_SCREENS && size > 16;
    if (ok) ok = f_read(&f, ui_bg, size, &br) == FR_OK && br == size;   /* (before the game takes the screen) */
    f_close(&f);
    if (!ok) return false;
    game_borrow();
    ym1_pause();
    ok = geo_state_load_raw(ui_bg) != 0;
    if (ok) neo_ym1_state_load(ui_bg);   /* the chip that makes the sound: the same state */
    ym1_resume();
    printf("load: %s, %lu bytes: %s\n", p, (unsigned long)size, ok ? "ok" : "FAILED");
    game_return();
    return ok;
}

/* the in-game menu's memory, lent only while it is shown: its two screens,
 * its small things (the save slots' pictures) and the game's arena put
 * aside - from the end of a paged game's sprite cache (those pages read
 * from the card again after it), else from free PSRAM (the arena to the
 * card when there is not room for it too). The same place each time: the
 * menus keep pointers into it. */
extern uint8_t *ui_pool;
extern size_t ui_pool_size, ui_pool_used;

static uint8_t *menu_lend(uint8_t **arena_dst) {
    static uint8_t *base;
    static bool with_arena;
    const size_t need = MENU_SCREENS + MENU_SMALL + NEO_ARENA_BYTES;
    if (game_mode == GAME_PAGED) {
        const unsigned k = (unsigned)((need + CPAGE - 1) / CPAGE);
        if (k >= cp_slots) return NULL;
        for (unsigned i = cp_slots - k; i < cp_slots; i++) {   /* those pages out of the cache */
            if (cp_owner[i] != 0xffffu) cp_tab[cp_owner[i]] = 0xffffu;
            cp_owner[i] = 0xffffu, cp_ref[i] = 0, cp_job[i] = 0xffffffffu;
        }
        base = cp_cache + (size_t)(cp_slots - k) * CPAGE;
        with_arena = true;
    } else if (!base) {
        base = frank_psram_malloc(need), with_arena = base != NULL;
        if (!base) base = frank_psram_malloc(MENU_SCREENS + MENU_SMALL);
    }
    if (!base) return NULL;
    *arena_dst = with_arena ? base + MENU_SCREENS + MENU_SMALL : NULL;
    ui_bg = base, ui_back = base + 640 * 480;
    ui_pool = base + MENU_SCREENS, ui_pool_size = MENU_SMALL, ui_pool_used = 0;
    return base;
}

/* the game paused under its menu: its memory aside, the menus in the arena */
static void ingame(void) {
    frank_crumb(STAGE_MENU, 1);
    take_shot();
    uint8_t *arena_dst = NULL;
    if (!menu_lend(&arena_dst)) {
        printf("menu: no memory for it\n");
        return;
    }
    menu_arena_dst = arena_dst;
    if (!neo_arena_game_out(arena_dst)) {
        printf("menu: the game could not be put aside\n");
        ui_pool = NULL;
        return;
    }
    ui_init();
    neo_video_set_ui(true);
    ingame_ctx_t ic = {.shot = shot_px, .rgb = (const uint8_t (*)[3])shot_rgb, .title = game_name,
                       .slot_thumb = slot_thumb, .save = save_slot, .load = load_slot};
    for (;;) {
        const ig_result_t r = ingame_menu(&ic);
        if (r == IG_SETTINGS) {
            run_settings();
            continue;
        }
        if (r == IG_QUIT) restart_into(NULL);
        neo_video_set_ui(false);
        neo_arena_game_in();
        neo_video_game_ready();
        ui_pool = NULL;
        if (r == IG_RESET) geo_reset(1);
        break;
    }
    menu_pressed();   /* the press that opened it is not a new one */
}

int main(void) {
    frank_init(FW_NAME, FW_VERSION);
    frank_crumb(STAGE_BOOT, 0);
    frank_console_add("run", cmd_run, "NAME: start /neogeo/NAME.neo");
    frank_console_add("stat", cmd_stat, "frame timing (since the last stat)");
    frank_console_add("shot", cmd_shot, "the next drawn frame to /neogeo/shot.raw (304x224 BGR555)");
    frank_console_add("prof", cmd_prof, "US: sample core 0's PC every US microseconds");
    frank_console_add("fskip", cmd_fskip, "0|1: frames behind the display emulated but not drawn");
    frank_console_add("crt", cmd_crt, "N: the CRT look, 0 off, 1 scanlines, 2 grille (not saved)");
    frank_console_add("clocks", cmd_clocks, "[PSRAM FLASH]: the memory clocks now, or new ones (MHz) and a restart");
    frank_console_add("prof1", cmd_prof1, "US: sample core 1's PC every US microseconds");
    const FRESULT sd = frank_sd_mount();
    printf("sd: %s\n", sd == FR_OK ? "mounted" : "no card");
    settings_load();
    /* the clocks the settings choose come before everything that sets its
     * dividers from them (the video, the sound); a hang at them restarts, and
     * speed_apply goes back to the defaults */
    frank_watchdog_start(4000);
    speed_apply();

    neo_video_init();
    neo_video_start(core1_idle);
    frank_input_init();
    neo_input_init();
    screen("Starting", NULL);
    frank_boot_ok();

    settings_apply();
    char autorun[300] = "";
    FIL f;
    UINT br = 0;
    if (sd == FR_OK && f_open(&f, AUTORUN_FILE, FA_READ) == FR_OK) {
        f_read(&f, autorun, sizeof autorun - 1, &br);
        f_close(&f);
        autorun[br] = 0;
        for (char *p = autorun; *p; p++)
            if (*p == '\r' || *p == '\n') *p = 0;
        f_unlink(AUTORUN_FILE);   /* once: a game that hangs leaves the board to the browser */
    }
    if (!autorun[0]) menus();   /* the welcome screen and the browser: a game chosen restarts the board */

    /* a game, before the BIOS when both fit (the BIOS zip, freed, leaves no
     * hole in front of it), else after. The BIOS: /neogeo/bios/neogeo_min.zip
     * (its four files: uni-bios_4_0.rom, 000-lo.lo, sfix.sfix, sm1.sm1) or
     * MAME's neogeo.zip; its unpacking needs the zip and ~640 KB more */
    const char *bios_path = "/neogeo/bios/neogeo_min.zip";
    FILINFO fi;
    if (sd != FR_OK || f_stat(bios_path, &fi) != FR_OK) bios_path = "/neogeo/bios/neogeo.zip";
    if (sd == FR_OK && f_stat(bios_path, &fi) == FR_OK) {
        pre_neo = game_load(autorun, (size_t)fi.fsize + 640 * 1024, &pre_n);
    }
    size_t bn = 0;
    void *bios = sd == FR_OK ? load_file(bios_path, &bn) : NULL;
    geo_log_set_callback(on_log);
    geo_rtc_set_callback(fixed_start);
    geo_mixer_set_buffer(abuf);
    geo_mixer_set_callback(on_audio);
    geo_mixer_init();
    geo_mixer_set_raw(1);
    geo_set_region(REGION_US);
    geo_set_system(SYSTEM_UNI);
    geo_init();
    geo_lspc_set_palette(0);
    if (!bios || !geo_bios_load_mem(bios, bn)) {
        screen("No BIOS", bios_path);
        printf("bios: %s did not load\n", bios_path);
    } else {
        free(bios);   /* the BIOS's files are on the heap now */
        geo_input_set_callback(0, in_js);
        geo_input_set_callback(1, in_js);
        geo_input_sys_set_callback(0, in_stat_a);
        geo_input_sys_set_callback(1, in_stat_b);
        geo_input_sys_set_callback(2, in_systype);
        geo_input_sys_set_callback(3, in_dipsw);
        start(autorun);
    }
    stat_since = time_us_32();

    for (;;) {
        frank_prof_dump_if_done();
        frank_crumb_tick();
        frank_watchdog_feed();
        frank_console_poll(NULL, NULL);
        frank_input_poll();
        settings_dvi_check();
        if (pending_run[0]) restart_into(pending_run);   /* one game in PSRAM at a time */
        if (running) {
            if (menu_pressed()) {
                ingame();
                continue;
            }
            const bool shot = pending_shot;   /* the frame drawn (not skipped), then saved */
            run_frame();
            if (shot) {
                pending_shot = false;
                shot_save();
            }
        }
        else {
            frank_crumb(STAGE_IDLE, 0);
            sleep_ms(10);
            if (menu_pressed()) restart_into(NULL);   /* no game: back to the browser */
        }
    }
}
