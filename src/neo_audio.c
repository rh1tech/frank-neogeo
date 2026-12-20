/*
 * frank-neogeo — the sound (neo_audio.h).
 *
 * Core 0 runs the machine and copies each frame's YM2610 log into a slot;
 * core 1, between the video's interrupts, makes the frame's samples from it
 * with ng_synth (ng_fm.c, MAME 0.229's YM2610) and writes them to
 * frank_audio. The machine runs a frame per display frame (60 Hz), so a
 * frame is 735 samples at 44.1 kHz: exactly HDMI's rate. An output on its
 * own clock (I2S, PWM) is steered a few samples a frame towards two frames
 * queued (frank-genesis's gen_audio_frame), ng_synth_frame_n() rendering
 * the frame's writes over however many samples are asked for.
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "neo_audio.h"

#include <stdio.h>
#include <string.h>

#include "frank/audio.h"
#include "hardware/sync.h"
#include "ng_synth.h"
#include "pico/stdlib.h"

#define FRAME_OUT (NEO_AUDIO_RATE / 60)   /* 735 */
#define SLOTS 3

static struct {
    uint32_t entry[NG_YM_LOG_MAX];
    int n, samples;
} slot[SLOTS];
static volatile uint32_t posted, made;   /* frames: core 0 counts the first, core 1 the second */
static int out = -1;
static int gain = 256;                   /* Q8 */
static uint32_t pushed, dropped, late;
static int16_t buf[NG_SYNTH_FRAME_MAX * 2];

void neo_audio_init(void) {
    /* HDMI's sound by default (I2S and PWM: ~C aout~); frank-sdk gives the
     * board's own output instead when HDMI is DVI this boot (DEL at power-on) */
    out = frank_audio_init(FRANK_AUDIO_HDMI, NEO_AUDIO_RATE);
    if (out < 0) out = frank_audio_init(FRANK_AUDIO_AUTO, NEO_AUDIO_RATE);
    printf("audio: %s\n", out < 0 ? "none" : frank_audio_name());
}

void neo_audio_post(const ng_ym_log_t *log) {
    while (posted - made >= SLOTS - 1) tight_loop_contents();   /* core 1 two frames behind */
    const uint32_t k = posted % SLOTS;
    int n = log->n < NG_YM_LOG_MAX ? log->n : NG_YM_LOG_MAX;
    memcpy(slot[k].entry, log->entry, (size_t)n * sizeof(uint32_t));
    slot[k].n = n;
    slot[k].samples = log->samples;
    __dmb();
    posted++;
}

void neo_audio_sync(void) {
    while (made != posted) tight_loop_contents();
}

static void send(const uint32_t *w, int n) {
    const unsigned got = frank_audio_write(w, (unsigned)n);   /* a full ring drops the rest */
    pushed += got;
    dropped += (unsigned)n - got;
}

bool __not_in_flash_func(neo_audio_core1_poll)(void) {
    if (made == posted) return false;
    __dmb();
    const uint32_t k = made % SLOTS;
    const ng_ym_log_t log = {.entry = slot[k].entry, .n = slot[k].n, .samples = slot[k].samples};
    /* how many: a frame's, steered towards two frames queued (HDMI plays
     * on the pixel clock: 735 a frame exactly, it stays put) */
    int m = FRAME_OUT;
    if (out >= 0) {
        static int cap;
        const int f = (int)frank_audio_free();
        if (f > cap) cap = f;
        const int target = 2 * FRAME_OUT < cap * 3 / 4 ? 2 * FRAME_OUT : cap * 3 / 4;
        const int queued = cap - f;
        m = FRAME_OUT + (target - queued) / 64;
        if (m < FRAME_OUT - 12) m = FRAME_OUT - 12;
        if (m > FRAME_OUT + 12) m = FRAME_OUT + 12;
        if (queued < FRAME_OUT / 2) late++;
    }
    ng_synth_frame_n(&log, buf, m);
    __dmb();
    made++;
    if (out < 0) return true;
    uint32_t w[128];
    int j = 0;
    for (int i = 0; i < m; i++) {
        const int32_t l = (buf[2 * i] * gain) >> 8, r = (buf[2 * i + 1] * gain) >> 8;
        const uint16_t ls = (uint16_t)(int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
        const uint16_t rs = (uint16_t)(int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        w[j++] = ls | (uint32_t)rs << 16;
        if (j == 128) send(w, j), j = 0;
    }
    if (j) send(w, j);
    return true;
}

void neo_audio_set_volume(int v) {
    if (v < 0) v = 0;
    if (v > 16) v = 16;
    gain = v * 16;
}

bool neo_audio_switch(int kind) {
    neo_audio_sync();
    const int r = frank_audio_switch((frank_audio_out_t)kind, NEO_AUDIO_RATE);
    if (r >= 0) out = r;
    return r >= 0;
}

void neo_audio_stat(void) {
    printf("audio %s: pushed %lu, dropped %lu, played %lu, free %u, late %lu, frames %lu\n",
           out < 0 ? "none" : frank_audio_name(), (unsigned long)pushed, (unsigned long)dropped,
           (unsigned long)frank_audio_consumed(), frank_audio_free(), (unsigned long)late, (unsigned long)made);
}
