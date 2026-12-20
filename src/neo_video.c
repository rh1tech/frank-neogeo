/*
 * frank-neogeo — the picture (neo_video.h).
 *
 * One frame buffer, 320x224 BGR555 in SRAM, shown through frank-sdk's line
 * callback as FRANK_PX_RGB555 lines doubled both ways in a window 448 lines
 * tall in the middle of 640x480. The core draws a picture's rows as the
 * 68000 passes their lines (ng_set_row_hook): row r once the display has
 * sent row r of the last picture, so each picture is shown whole, a frame
 * later, as pico-neogeo does. The display's place is frank_video_lines()
 * against the count the line callback saw when it built row 0 (measured,
 * not assumed: a row drawn while the line builder reads it shows half
 * drawn - the player ships of Andro Dunos came and went); a display frame
 * is the mode's v_total (525 at 640x480@60). Not frank_video_frame_lines():
 * in a 60 Hz mode that is the 20 ms of a PAL frame (pico-speccy's pacing).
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

#define WIN_Y ((480 - 2 * NEO_H) / 2)   /* 16 */

extern uint16_t neo_fb[NEO_H * NEO_W];   /* in the arena (neo_arena.S) */
#define fb neo_fb
static volatile uint32_t row0_at;   /* frank_video_lines() when the builder last took row 0 */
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
    ui_on = on;
    frank_video_set_window(on ? &ui_window : &game_window);
    neo_video_wait_vblank();
    neo_video_wait_vblank();
}

bool neo_video_ui(void) { return ui_on; }

void neo_video_set_ui_palette(const uint8_t (*rgb)[3]) { frank_video_set_palette(&rgb[0][0], 3); }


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
        row0_at = frank_video_lines();
        row0_seen = true;
    }
    out->px = &fb[row * NEO_W];
    out->w = NEO_W;
    out->fmt = FRANK_PX_RGB555;
    out->xscale = 2;
}

void neo_video_init(void) {
    frank_video_init();
    if (!frank_video_set_line_callback(line_cb)) printf("video: no line callback on %s\n", frank_video_backend());
    frank_video_set_window(&game_window);
}

static void (*core1_idle)(void);

static void core1_main(void) {
    frank_flash_core1_init();  /* parked while core 0 writes a game into flash (neo_game.c) */
    frank_prof_core1_init();   /* ~C prof1~ */
    frank_video_run(core1_idle);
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
    if (!frame_lines) frame_lines = frank_timing_v_total(frank_video_cur_timing());
    while (!row0_seen) tight_loop_contents();
    const uint32_t fl = frame_lines, now = frank_video_lines(), at = row0_at;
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
    if ((int32_t)(frank_video_lines() - due) >= (int32_t)frame_lines) late_rows++;
    while ((int32_t)(frank_video_lines() - due) < 0) tight_loop_contents();
}

void neo_video_frame_end(void) {
    /* a frame not drawn has no rows to wait for: the display's frame still paces it */
    while ((int32_t)(frank_video_lines() - pic_base) < 0) tight_loop_contents();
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
