/*
 * frank-neogeo — the picture: the Neo-Geo's 320x224 on frank-sdk's 640x480,
 * each pixel 2x2, from one frame buffer in SRAM drawn a row at a time a
 * frame behind the beam (neo_video.c).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define NEO_W 304   /* the columns shown: the machine's 8..311 (geo_line_ptr) */
#define NEO_H 224

/* frank-sdk's video, the window and the line callback; core 1 runs the
 * output and idle() between its interrupts */
void neo_video_init(void);
void neo_video_start(void (*idle)(void));

/* the frame buffer: NEO_H rows of NEO_W BGR555 pixels */
uint16_t *neo_video_fb(void);

/* the core's row hook (ng_set_row_hook): each picture is drawn while the
 * display shows the last one, row r once the beam has passed it */
/* a frame's start: 0 on time, else how many display frames behind */
int neo_video_frame_begin(void);
void neo_video_count_skipped(void);   /* a frame emulated, not drawn */
void neo_video_row_hook(int row);
/* the frame's end: not more than a frame ahead of the display */
void neo_video_frame_end(void);

uint32_t neo_video_frames(void);
uint32_t neo_video_row0_phase(void);
/* rows the beam had shown before they were drawn (a late frame), and the
 * pictures that started a display frame late */
uint32_t neo_video_late_rows(void);
uint32_t neo_video_skipped(void);

/* a text line on the screen (the 8x8 font, 40 columns, 28 rows), for the
 * messages before a game runs */
/* the menus' screen (neo_arena: 640x480 colour numbers, the palette below)
 * or the game, from the next vertical blank (black meanwhile) */
void neo_video_set_ui(bool on);
/* after neo_video_set_ui(false), once the game's arena is back in place
 * (neo_arena_game_in): the PIO build's picture tables live there */
void neo_video_game_ready(void);
/* core 1 waiting in SRAM, its interrupts on, so the PIO picture goes on
 * while core 0 writes the flash (FRANK_FLASH_CORE1_IDLE); false: not here
 * (the HSTX build, or core 1 did not answer): lock it out instead */
bool neo_video_core1_park(bool on);
bool neo_video_ui(void);
void neo_video_set_ui_palette(const uint8_t (*rgb)[3]);
void neo_video_wait_vblank(void);
/* the CRT look: 0 off, 1 scanlines, 2 a grille */
void neo_video_set_crt(int mode);

void neo_video_clear(uint16_t bgr);
void neo_video_text(int col, int row, const char *s, uint16_t fg, uint16_t bg);
#define NEO_RGB(r, g, b) ((uint16_t)(((b) >> 3) << 10 | ((g) >> 3) << 5 | ((r) >> 3)))
