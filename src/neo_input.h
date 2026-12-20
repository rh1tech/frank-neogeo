/*
 * frank-neogeo — pads and keyboard to the Neo-Geo's inputs (NG_IN_*, ng.h)
 * (neo_input.c).
 *
 * Pads (NES/SNES ports, USB), by position as frank-sdk gives them: A on the
 * left button (WEST), B the bottom (SOUTH), C the top (NORTH), D the right
 * (EAST) - pico-neogeo's layout; Start, Select. The keyboard: the arrows,
 * Z X C V or A S D F for A B C D, Enter Start, Shift or Tab Select, 5 the
 * coin (the MVS), for player 1; player 2 on the second pad.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* HID usage codes (frank_input_key_held) */
#define KEY_A      0x04
#define KEY_C      0x06
#define KEY_D      0x07
#define KEY_F      0x09
#define KEY_S      0x16
#define KEY_V      0x19
#define KEY_X      0x1B
#define KEY_Z      0x1D
#define KEY_5      0x22
#define KEY_ENTER  0x28
#define KEY_ESC    0x29
#define KEY_TAB    0x2B
#define KEY_F12    0x45
#define KEY_RIGHT  0x4F
#define KEY_LEFT   0x50
#define KEY_DOWN   0x51
#define KEY_UP     0x52
#define KEY_LSHIFT 0xE1
#define KEY_RSHIFT 0xE5

/* the inputs of both players, set = pressed: player 1 in bits 0-7 in the
 * order of the hardware's joystick port (REG_P1CNT), player 2 the same in
 * bits 8-15, then Start, Select and the coins */
#define NG_IN_UP 0x01u
#define NG_IN_DOWN 0x02u
#define NG_IN_LEFT 0x04u
#define NG_IN_RIGHT 0x08u
#define NG_IN_A 0x10u
#define NG_IN_B 0x20u
#define NG_IN_C 0x40u
#define NG_IN_D 0x80u
#define NG_IN_P2(b) ((uint32_t)(b) << 8)
#define NG_IN_START1 0x10000u
#define NG_IN_SELECT1 0x20000u
#define NG_IN_START2 0x40000u
#define NG_IN_SELECT2 0x80000u
#define NG_IN_COIN1 0x100000u
#define NG_IN_COIN2 0x200000u

void neo_input_init(void);
/* the frame's inputs: NG_IN_* of both players (frank_input_poll first) */
uint32_t neo_input_frame(void);
/* the console's presses (~C k NAME~), as frank-sdk pad bits */
uint32_t neo_input_injected(void);
