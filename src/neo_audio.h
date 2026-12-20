/*
 * frank-neogeo — the sound: the YM2610's register log of each frame, made
 * into samples on core 1 a frame later (ng_synth), out through frank_audio
 * (HDMI, I2S, PWM) at 44.1 kHz (neo_audio.c).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ng.h"

#define NEO_AUDIO_RATE 44100

void neo_audio_init(void);
/* core 0: a frame's log, taken by core 1; waits while two are not made yet */
void neo_audio_post(const ng_ym_log_t *log);
/* core 0: every posted frame made (before the machine or its samples change) */
void neo_audio_sync(void);
/* core 1, between the video's interrupts: a frame's sound if one is posted;
 * true when it made one */
bool neo_audio_core1_poll(void);
void neo_audio_set_volume(int v);   /* 0..16 */
bool neo_audio_switch(int kind);    /* a frank_audio_out_t */
void neo_audio_stat(void);
