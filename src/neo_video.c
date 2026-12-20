/*
 * frank-neogeo — the picture (neo_video.h).
 *
 * One frame buffer, 320x224 BGR555 in SRAM, shown through frank-sdk's line
 * callback as FRANK_PX_RGB555 lines doubled both ways in a window 448 lines
 * tall in the middle of 640x480. The core draws a picture's rows as the
 * 68000 passes their lines (ng_set_row_hook): row r once the display has
 * sent row r of the last picture, so each picture is shown whole, a frame
 * later, as pico-neogeo does. The display's place is video_lines()
 * against the count the line callback saw when it built row 0 (measured,
 * not assumed: a row drawn while the line builder reads it shows half
 * drawn - the player ships of Andro Dunos came and went); a display frame
 * is the mode's v_total (525 at 640x480@60). Not frank_video_frame_lines():
 * in a 60 Hz mode that is the 20 ms of a PAL frame (pico-speccy's pacing).
 *
 * The PIO build (NEO_VIDEO_PIO, frank-sdk's hdmi_pio, as frank-genesis's)
 * shows 320x240 rows of colour numbers on one palette a frame, staged before
 * the vertical blank (line 481) and taken in it. A picture's rows are drawn
 * just behind the beam and shown the frame after, so core 1 reads each row's
 * colours once the beam is past it (scan_step) and the picture's palette is
 * staged before the picture is shown: exact while a picture and the one
 * before have no more than 254 colours between them (the test games all but
 * The King of Fighters '98's busiest frames: 407). A colour keeps its number
 * while it is on screen; one with no free number takes the nearest. The row
 * callback turns each row's BGR555 into numbers (pio_row_cb).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "neo_video.h"

#include <stdio.h>
#include <string.h>

#include "frank/flash.h"
#include "frank/platform.h"
#include "frank/video.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"
#include "neo_arena.h"

#include "../frank-sdk/drivers/video/composite/font8x8.h"
#if NEO_VIDEO_PIO
#include "../frank-sdk/drivers/video/pio/hdmi_pio.h"
#endif

#define WIN_Y ((480 - 2 * NEO_H) / 2)   /* 16 */

#if NEO_VIDEO_PIO
static uint32_t video_lines(void);
static volatile bool pio_dirty = true;   /* a number's colour changed: stage the palette */
static volatile bool pio_hold;           /* the arena not the game's: no picture (black) */
#else
#define video_lines frank_video_lines
#endif

extern uint16_t neo_fb[NEO_H * NEO_W];   /* in the arena (neo_arena.S) */
#define fb neo_fb
static volatile uint32_t row0_at;   /* video_lines() when the builder last took row 0 */
static volatile bool row0_seen;

static volatile bool ui_on;   /* the menus' 640x480 in the arena, not the game */

uint16_t *neo_video_fb(void) { return fb; }

/* the 304 columns the Neo-Geo shows (8..311): the LSPC's first and last 8
 * are overscan, which a monitor does not show and the chip leaves as it
 * likes (lines at the edges); black there, as Geolith's libretro crops */
static const frank_window_t game_window = {.x = 16, .y = WIN_Y, .w = 608, .h = 2 * NEO_H, .src_x = 0,
                                           .src_y = 0, .yscale = 2, .border = 0};
static const frank_window_t ui_window = {.x = 0, .y = 0, .w = NEO_UI_W, .h = NEO_UI_H, .src_x = 0,
                                         .src_y = 0, .yscale = 1, .border = 0};

/* the CRT look (neo_video_set_crt): scanlines through the line's dim flag;
 * the grille's rows made here at full width, each pixel's second column at
 * 3/4 (frank-sdk's own column mask takes 26 KB of SRAM on HSTX) */
static volatile uint8_t scan_flags, grille;
static uint32_t grille_row = ~0u;
static uint16_t grille_buf[2 * NEO_W] __attribute__((aligned(4)));

/* BGR555 at 3/4: each channel less its quarter */
#define DIM34(c) ((uint16_t)((c) - (((c) >> 2) & 0x1CE7)))

static void __not_in_flash_func(grille_line)(const uint16_t *src) {
    const uint32_t *s2 = (const uint32_t *)src;
    uint32_t *d = (uint32_t *)grille_buf;
    for (int x = 0; x < NEO_W / 2; x++) {
        const uint32_t v = s2[x], a = v & 0xFFFF, b = v >> 16;
        d[2 * x] = a | (uint32_t)DIM34(a) << 16;
        d[2 * x + 1] = b | (uint32_t)DIM34(b) << 16;
    }
}

void neo_video_set_crt(int mode) {
#if NEO_VIDEO_PIO
    (void)mode;   /* hdmi_pio has no CRT look (frank_video_set_crt is HSTX's) */
    return;
#endif
    grille_row = ~0u;
    scan_flags = mode == 1 ? FRANK_LINE_DIM2 : 0;
    grille = mode == 2;
}

void neo_video_wait_vblank(void) {
    const uint32_t f = frank_video_frame_count();
    while (frank_video_frame_count() == f) tight_loop_contents();
}

/* black first: the frame of the change shows the other one's rows */
void neo_video_set_ui(bool on) {
    if (on == ui_on) return;
    static const uint8_t black[256][3];
    frank_video_set_palette(&black[0][0], 3);
    neo_video_wait_vblank();
#if NEO_VIDEO_PIO
    pio_hold = true;   /* (the game's arena back first: neo_video_game_ready) */
#endif
    ui_on = on;
#if NEO_VIDEO_PIO
    frank_video_set_mode(on ? NEO_UI_W : FRANK_VIDEO_W, on ? NEO_UI_H : FRANK_VIDEO_H);
#else
    frank_video_set_window(on ? &ui_window : &game_window);
#endif
    neo_video_wait_vblank();
    neo_video_wait_vblank();
}

bool neo_video_ui(void) { return ui_on; }

#if !NEO_VIDEO_PIO
void neo_video_game_ready(void) {}
#endif

void neo_video_set_ui_palette(const uint8_t (*rgb)[3]) { frank_video_set_palette(&rgb[0][0], 3); }


#if NEO_VIDEO_PIO
/* ---- PIO HDMI: rows of colour numbers on a palette a frame (see the top) ---- */

#define PIO_V_TOTAL 525
#define PIO_VS_LINE 481        /* hdmi_pio takes the staged palette, and calls pio_vsync, here */
#define PIO_ROW0 ((FRANK_VIDEO_H - NEO_H) / 2)   /* 8: the picture's first of the 240 rows */
#define PIO_X0 ((FRANK_VIDEO_W - NEO_W) / 2)     /* 8 */
#define PIO_SCAN_LAG 10        /* lines past a row's first output line before its colours are read */
#define PIO_STAGE_ROW 192      /* the palette staged once this row is read (line 410): its
                                * encoding takes ~0.8 ms, done before line 481 */
#define TAB_N 1024             /* colour -> number: (1 << 31) | colour << 8 | number, 0 empty */
#define TAB_MAX (TAB_N / 2)   /* half full at most: the probes stay short */

/* the tables, in the arena (neo_arena.S neo_pio): the menus' screen over a
 * paused game, put aside with the game's machine */
typedef struct {
    uint32_t tab[TAB_N];
    uint32_t pal_stamp[256];   /* the scan that last saw it (0: none yet) */
    uint32_t pal_gen[256];     /* the first palette its colour is in */
    uint16_t pal_col[256];     /* BGR555; 0 is black, always; 255 never given (cells_make's empty mark) */
    uint16_t alias_c[256];     /* colours given another's number this scan */
    uint8_t alias_i[256];
    uint8_t cells[2][512];     /* (below) */
    uint8_t row[FRANK_VIDEO_W];
} pio_mem_t;
_Static_assert(sizeof(pio_mem_t) <= NEO_PIO_BYTES, "neo_arena.h: NEO_PIO_BYTES");
extern pio_mem_t neo_pio[];
#define tab (neo_pio->tab)
#define pal_stamp (neo_pio->pal_stamp)
#define pal_gen (neo_pio->pal_gen)
#define pal_col (neo_pio->pal_col)
#define alias_c (neo_pio->alias_c)
#define alias_i (neo_pio->alias_i)
#define cells (neo_pio->cells)
#define pio_row (neo_pio->row)

static volatile uint32_t vs_frames, vs_time;   /* pio_vsync's count and time */
static volatile uint32_t tab_used;
static uint32_t gen = 1;                       /* the next palette's */
static volatile uint32_t gen_staged, gen_shown;
static int n_alias;
static uint32_t stamp = 2;                     /* this scan's */
static volatile int scan_row = NEO_H;          /* the row to read next (NEO_H: done) */
static int free_at = 1;
uint32_t neo_video_pio_aliased;                /* colours shown as another's (stat) */
static uint32_t pio_missed;                    /* colours a row showed that its scan had not seen */
/* a colour the scan did not see (its row drawn after the scan read it): the
 * number of the nearest on screen, by its RGB333 cell; two maps, the one
 * shown and the one of the palette staged */
static volatile uint8_t cells_shown;
static volatile bool staged_new;
static uint32_t scan_colours;                  /* the last scan's colours (~C pio~) */

/* the display's line count: the vblank's, and the time since (31500 lines a second) */
static uint32_t __not_in_flash_func(video_lines)(void) {
    const uint32_t f = vs_frames, t = vs_time;
    uint32_t d = (time_us_32() - t) * 63u / 2000u;
    if (d >= PIO_V_TOTAL) d = PIO_V_TOTAL - 1;
    return f * PIO_V_TOTAL + PIO_VS_LINE + d;
}

static inline uint32_t tab_hash(uint32_t c) { return (c * 0x9E3779B1u) >> 22; }

/* (never full: a colour more than TAB_MAX is not kept) */
static inline void tab_put(uint32_t c, uint32_t v) {
    uint32_t h = tab_hash(c);
    for (int k = 0; tab[h] && (tab[h] >> 8 & 0x7FFF) != c; k++) {
        if (k == TAB_N) return;   /* (never: but never a loop without end in the IRQ) */
        h = (h + 1) & (TAB_N - 1);
    }
    if (!tab[h]) {
        if (tab_used >= TAB_MAX) return;
        tab_used++;
    }
    tab[h] = 1u << 31 | c << 8 | v;
}

/* the entry of colour c: 0 none */
static inline uint32_t tab_get(uint32_t c) {
    uint32_t h = tab_hash(c);
    for (int k = 0; k < TAB_N; k++) {
        const uint32_t e = tab[h];
        if (!e || (e >> 8 & 0x7FFF) == c) return e;
        h = (h + 1) & (TAB_N - 1);
    }
    return 0;
}

/* the table anew: black, the colours this scan saw and its aliases (IRQs
 * off: the row callback reads it) */
static void __not_in_flash_func(pio_tab_rebuild)(uint32_t st) {
    const uint32_t irq = save_and_disable_interrupts();
    memset(tab, 0, sizeof tab);
    tab_used = 0;
    tab_put(0, 0);
    for (int i = 1; i < 256; i++)
        if (pal_stamp[i] == st) tab_put(pal_col[i], (uint32_t)i);
    for (int k = 0; k < n_alias; k++) tab_put(alias_c[k], alias_i[k]);
    restore_interrupts(irq);
}

/* in the IRQ, at the vertical blank: a new picture's scan */
static void __not_in_flash_func(pio_vsync)(void) {
    vs_time = time_us_32();
    if (staged_new) {   /* (taken by hdmi_pio just before this call) */
        cells_shown ^= 1;
        gen_shown = gen_staged;
        staged_new = false;
    }
    vs_frames++;
    stamp++;
    n_alias = 0;
    scan_row = 0;
}

/* a number for c, new to this scan: one that no picture on screen or coming
 * uses, else the nearest colour's */
static int __not_in_flash_func(pio_add)(uint32_t c) {
    const uint32_t prev = stamp - 1;
    for (int k = 0; k < 254; k++) {
        const int i = free_at;
        free_at = free_at == 254 ? 1 : free_at + 1;
        if (pal_stamp[i] != stamp && pal_stamp[i] != prev) {
            pal_col[i] = (uint16_t)c;
            pal_stamp[i] = stamp;
            pal_gen[i] = gen;   /* (shown from the next palette: till then the cell map's) */
            tab_put(c, (uint32_t)i);
            pio_dirty = true;
            return i;
        }
    }
    int best = 0;
    uint32_t bd = ~0u;
    const int r = (int)(c & 31), g = (int)(c >> 5 & 31), b = (int)(c >> 10 & 31);
    for (int i = 0; i < 255; i++) {
        if (i && pal_stamp[i] != stamp) continue;
        const uint32_t p = pal_col[i];
        const int dr = r - (int)(p & 31), dg = g - (int)(p >> 5 & 31), db = b - (int)(p >> 10 & 31);
        const uint32_t d = (uint32_t)(3 * dr * dr + 4 * dg * dg + 2 * db * db);
        if (d < bd) bd = d, best = i;
    }
    if (n_alias < 256) alias_c[n_alias] = (uint16_t)c, alias_i[n_alias++] = (uint8_t)best;
    tab_put(c, (uint32_t)best);
    neo_video_pio_aliased++;
    return best;
}

static inline uint32_t cell_of(uint32_t c) { return (c >> 2 & 7) | (c >> 7 & 7) << 3 | (c >> 12 & 7) << 6; }

/* the cell map of this picture's colours: each colour in its cell, the empty
 * cells from a filled neighbour, outwards */
static void cells_make(uint8_t *m, uint32_t st) {
    static uint8_t next[512];
    memset(m, 0xFF, 512);
    for (int i = 1; i < 255; i++)
        if (pal_stamp[i] == st || pal_stamp[i] == st - 1) m[cell_of(pal_col[i])] = (uint8_t)i;
    m[0] = 0;   /* black: always there, so the fill below has a start */
    for (bool more = true; more;) {
        more = false;
        memcpy(next, m, 512);
        for (int k = 0; k < 512; k++) {
            if (m[k] != 0xFF) continue;
            const int r = k & 7, g = k >> 3 & 7, b = k >> 6;
            int v = 0xFF;
            if (r > 0 && m[k - 1] != 0xFF) v = m[k - 1];
            else if (r < 7 && m[k + 1] != 0xFF) v = m[k + 1];
            else if (g > 0 && m[k - 8] != 0xFF) v = m[k - 8];
            else if (g < 7 && m[k + 8] != 0xFF) v = m[k + 8];
            else if (b > 0 && m[k - 64] != 0xFF) v = m[k - 64];
            else if (b < 7 && m[k + 64] != 0xFF) v = m[k + 64];
            if (v != 0xFF) next[k] = (uint8_t)v;
            else more = true;
        }
        memcpy(m, next, 512);
    }
}

/* the scan's end: the palette staged (taken at line 481), the table kept to
 * this picture's colours */
static uint32_t done_us, done_late;   /* the staging: its time at most, and those past line 481 (~C pio~) */

/* the palette staged (taken at line 481) with the cell map of its colours */
static void pio_stage(void) {
    if (!pio_dirty) return;
    const uint32_t t0 = time_us_32(), f0 = vs_frames;
    static uint8_t rgb[256][3];
    for (int i = 0; i < 256; i++) {
        const uint32_t p = pal_col[i];
        const uint32_t r = p & 31, g = p >> 5 & 31, b = p >> 10 & 31;
        rgb[i][0] = (uint8_t)(r << 3 | r >> 2);
        rgb[i][1] = (uint8_t)(g << 3 | g >> 2);
        rgb[i][2] = (uint8_t)(b << 3 | b >> 2);
    }
    pio_dirty = false;
    hdmi_pio_load_palette(&rgb[0][0], 3);   /* (waits for the last one to be taken) */
    cells_make(cells[cells_shown ^ 1], stamp);
    /* the palette, its map and its generation taken at the same vblank */
    const uint32_t irq = save_and_disable_interrupts();
    gen_staged = gen++;
    staged_new = true;
    hdmi_pio_show_palette();
    restore_interrupts(irq);
    const uint32_t dt = time_us_32() - t0;
    if (dt > done_us) done_us = dt;
    if (vs_frames != f0) done_late++;
}

/* the scan's end: the table kept to this picture's colours (the picture
 * shown now has had all its rows made) */
static void pio_scan_done(void) {
    const uint32_t st = stamp;   /* (pio_vsync moves it on at line 481) */
    uint32_t n = 0;
    for (int i = 0; i < 256; i++) n += pal_stamp[i] == st;
    scan_colours = n + (uint32_t)n_alias;
    pio_tab_rebuild(st);
}

/* core 1, between the IRQs: the next row of the picture being drawn, once
 * the beam is far enough past it */
static void __not_in_flash_func(scan_step)(void) {
    const int r = scan_row;
    if (ui_on || pio_hold || r >= NEO_H) return;
    const uint32_t line = video_lines() % PIO_V_TOTAL;   /* the beam's: 0 the first picture line */
    if (line >= PIO_VS_LINE || line < 2u * (uint32_t)(r + PIO_ROW0) + PIO_SCAN_LAG) return;
    const uint16_t *src = &fb[r * NEO_W];
    uint32_t last = 0xFFFFFFFFu;
    for (int x = 0; x < NEO_W; x++) {
        const uint32_t c = src[x] & 0x7FFF;
        if (c == last) continue;
        last = c;
        const uint32_t e = tab_get(c);
        if (!e) pio_add(c);
        else if (pal_stamp[e & 0xFF] != stamp) pal_stamp[e & 0xFF] = stamp;
    }
    scan_row = r + 1;
    if (r + 1 == PIO_STAGE_ROW) pio_stage();
    if (r + 1 == NEO_H) pio_scan_done();
}

/* the game's arena back (after a menu): the colours begun anew */
void neo_video_game_ready(void) {
    memset(pal_stamp, 0, sizeof pal_stamp);
    memset(pal_gen, 0, sizeof pal_gen);
    memset(pal_col, 0, sizeof pal_col);
    memset(cells, 0, sizeof cells);
    n_alias = 0;
    pio_tab_rebuild(stamp);
    pio_dirty = true;
    pio_hold = false;
}

/* hdmi_pio's 640x480 mode: behind the menus' screen in the arena */
void *frank_video_hires_memory(size_t n) {
    return n <= NEO_UI_HIRES_BYTES ? neo_arena + NEO_UI_W * NEO_UI_H : NULL;
}

/* ~C pio~: the scan's state */
static void cmd_pio(const char *a) {
    (void)a;
    int used = 0;
    for (int i = 0; i < 256; i++) used += pal_stamp[i] == stamp || pal_stamp[i] == stamp - 1;
    printf("pio: frames %lu, scan row %d, last picture %lu colours, numbers in use %d, aliased %lu, missed %lu, "
           "table %lu, staging %lu us at most, %lu late; gen %lu staged %lu shown %lu, hold %d ui %d\n",
           (unsigned long)vs_frames, scan_row, (unsigned long)scan_colours, used,
           (unsigned long)neo_video_pio_aliased, (unsigned long)pio_missed, (unsigned long)tab_used,
           (unsigned long)done_us, (unsigned long)done_late, (unsigned long)gen, (unsigned long)gen_staged,
           (unsigned long)gen_shown, pio_hold, ui_on);
}

/* in the IRQ: row `row` of 240 (320x240) or of 480 (the menus' 640x480) */
static const uint8_t *__not_in_flash_func(pio_row_cb)(uint32_t row) {
    if (ui_on) return row < NEO_UI_H ? neo_arena + row * NEO_UI_W : NULL;
    if (pio_hold) return NULL;
    if (row < PIO_ROW0 || row >= PIO_ROW0 + NEO_H) return NULL;   /* number 0: black */
    const uint32_t r = row - PIO_ROW0;
    if (r == 0) {
        row0_at = video_lines();
        row0_seen = true;
    }
    const uint16_t *src = &fb[r * NEO_W];
    uint8_t *d = pio_row + PIO_X0;
    const uint8_t *cm = cells[cells_shown];
    uint32_t last = 0xFFFFFFFFu;
    int n = 0;
    for (int x = 0; x < NEO_W; x++) {
        const uint32_t c = src[x] & 0x7FFF;
        if (c != last) {
            last = c;
            const uint32_t e = tab_get(c);
            if (e && pal_gen[e & 0xFF] <= gen_shown) n = (int)(e & 0xFF);
            else n = cm[cell_of(c)], pio_missed++;
        }
        d[x] = (uint8_t)n;
    }
    return pio_row;
}
#endif

/* in the line IRQ on core 1: a row of the frame buffer, or of the menus' screen */
static void __not_in_flash_func(line_cb)(uint32_t row, uint32_t sub, frank_line_t *out) {
    if (ui_on) {
        if (row >= NEO_UI_H) return;
        out->px = neo_arena + row * NEO_UI_W;
        out->w = NEO_UI_W;
        out->fmt = FRANK_PX_PAL8;
        out->xscale = 1;
        return;
    }
    if (row >= NEO_H) return;   /* px NULL: the border */
    if (sub) out->flags = scan_flags;   /* scanlines: each row's second line */
    if (grille) {   /* the row at full width, once for its two lines */
        if (row != grille_row) grille_line(&fb[row * NEO_W]), grille_row = row;
        out->px = grille_buf;
        out->w = 2 * NEO_W;
        out->fmt = FRANK_PX_RGB555;
        out->xscale = 1;
        return;
    }
    if (row == 0 && sub == 0) {
        row0_at = video_lines();
        row0_seen = true;
    }
    out->px = &fb[row * NEO_W];
    out->w = NEO_W;
    out->fmt = FRANK_PX_RGB555;
    out->xscale = 2;
}

void neo_video_init(void) {
    frank_video_init();
#if NEO_VIDEO_PIO
    (void)line_cb;
    frank_video_set_row_callback(pio_row_cb);
    frank_video_set_vsync_callback(pio_vsync);
    pio_tab_rebuild(stamp);
    frank_console_add("pio", cmd_pio, "the PIO picture's colour scan");
#else
    if (!frank_video_set_line_callback(line_cb)) printf("video: no line callback on %s\n", frank_video_backend());
    frank_video_set_window(&game_window);
#endif
}

static void (*core1_idle)(void);

/* core 1 parked in SRAM while core 0 writes the flash (neo_video_core1_park):
 * its line IRQ goes on (all of it in SRAM, on HSTX as on PIO: checked by
 * the call graph of dma_irq_handler and hdmi_pio's), so the picture does */
static volatile bool park_req, park_ack;

static void __not_in_flash_func(idle_step)(void) {
    if (park_req) {   /* (nothing of flash or PSRAM here: only the line IRQ runs, from SRAM) */
        park_ack = true;
        while (park_req) tight_loop_contents();
        park_ack = false;
    }
#if NEO_VIDEO_PIO
    scan_step();
#endif
    core1_idle();
}

bool neo_video_core1_park(bool on) {
    if (!on) {
        park_req = false;
        while (park_ack) tight_loop_contents();
        return true;
    }
    park_req = true;
    const uint32_t t0 = time_us_32();
    while (!park_ack)
        if (time_us_32() - t0 > 200000u) {
            park_req = false;
            while (park_ack) tight_loop_contents();
            return false;
        }
    return true;
}

static void core1_main(void) {
    frank_flash_core1_init();  /* parked while core 0 writes a game into flash (neo_game.c) */
    frank_prof_core1_init();   /* ~C prof1~ */
    frank_video_run(idle_step);
}

void neo_video_start(void (*idle)(void)) {
    core1_idle = idle;
    frank_launch_core1(core1_main);
}

/* ---- the drawing in step with the display ---- */

static uint32_t pic_base;   /* the line count at which the display shows the last picture's row 0 */
static uint32_t frame_lines;   /* the display frame's lines */
static bool based;
static uint32_t late_rows, skipped;

/* The picture being drawn is shown from the display frame after pic_base's:
 * pic_base is the frame the display is in now, or the one after the last
 * picture's when this one is early */
int neo_video_frame_begin(void) {
#if NEO_VIDEO_PIO
    if (!frame_lines) frame_lines = PIO_V_TOTAL;
#else
    if (!frame_lines) frame_lines = frank_timing_v_total(frank_video_cur_timing());
#endif
    while (!row0_seen) tight_loop_contents();
    const uint32_t fl = frame_lines, now = video_lines(), at = row0_at;
    /* the display frame the beam is in: its row 0's build */
    const uint32_t cur = (int32_t)(now - at) < 0 ? at - fl : at + (now - at) / fl * fl;
    if (!based) {
        pic_base = cur;
        based = true;
        return 0;
    }
    /* one emulated frame a display frame, so the sound comes at its rate:
     * a frame begun late is behind by how many display frames; only far
     * behind (the card read for long) does the schedule start again */
    const uint32_t next = pic_base + fl;
    const int32_t late = (int32_t)(cur - next);
    if (late > 6 * (int32_t)fl) {
        pic_base = cur;
        return 0;
    }
    pic_base = next;
    return late > 0 ? late / (int32_t)fl + 1 : 0;
}

void neo_video_count_skipped(void) { skipped++; }

void __not_in_flash_func(neo_video_row_hook)(int row) {
    /* both of its output lines built (the builder takes a row once, for both) */
    const uint32_t due = pic_base + 2u * (uint32_t)row + 3u;
    if ((int32_t)(video_lines() - due) >= (int32_t)frame_lines) late_rows++;
    while ((int32_t)(video_lines() - due) < 0) tight_loop_contents();
}

void neo_video_frame_end(void) {
    /* a frame not drawn has no rows to wait for: the display's frame still paces it */
    while ((int32_t)(video_lines() - pic_base) < 0) tight_loop_contents();
}

/* ~C vphase~: where row 0 is built, in lines mod the frame */
uint32_t neo_video_row0_phase(void) { return frame_lines ? row0_at % frame_lines : row0_at; }

uint32_t neo_video_frames(void) { return frank_video_frame_count(); }
uint32_t neo_video_late_rows(void) { return late_rows; }
uint32_t neo_video_skipped(void) { return skipped; }

/* ---- text ---- */

void neo_video_clear(uint16_t bgr) {
    const uint32_t w = bgr | (uint32_t)bgr << 16;
    uint32_t *d = (uint32_t *)fb;
    for (int i = 0; i < NEO_W * NEO_H / 2; i++) d[i] = w;
}

void neo_video_text(int col, int row, const char *s, uint16_t fg, uint16_t bg) {
    if (col < 0) col = (NEO_W / 8 - (int)strlen(s)) / 2;   /* centred */
    for (; *s && col < NEO_W / 8; s++, col++) {
        if (row < 0 || row >= NEO_H / 8 || col < 0) continue;
        const uint8_t *g = &font_8x8[(uint8_t)*s * 8];
        for (int y = 0; y < 8; y++) {
            uint16_t *d = &fb[(row * 8 + y) * NEO_W + col * 8];
            for (int x = 0; x < 8; x++) d[x] = (g[y] >> x) & 1 ? fg : bg;   /* bit 0 the leftmost */
        }
    }
}
