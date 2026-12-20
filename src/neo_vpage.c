/*
 * frank-neogeo — the samples paged in from the card (neo_vpage.h).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "neo_vpage.h"

#include <stdio.h>
#include <string.h>

#include "geo_ymfm.h"
#ifdef PICO_ON_DEVICE
#include "hardware/regs/addressmap.h"
#include "hardware/sync.h"
#include "hardware/timer.h"
#include "pico/platform.h"
#define VP_HOT __not_in_flash_func
#else
#define VP_HOT(f) f
#define __dmb() __sync_synchronize()
static uint32_t time_us_32(void) { return 0; }
#endif

#define VPG (1u << NEO_VPAGE_SHIFT)
#define NONE 0xffffu
#define RING 64u              /* core 1's asks */
#define LOAD_MAX 8u           /* pages loaded at a frame's end at most (~2.5 ms each) */
#define AHEAD 2u              /* pages asked for ahead of the one playing */

uint32_t neo_vp_flash;
static uint32_t vp_vsz, vp_v2_at, vp_pages;   /* vp_pages: the paged ones, from neo_vp_flash */
static uint8_t *vp_cache;
static unsigned vp_slots, vp_hand;
static uint16_t *vp_tab;      /* each paged page's slot, or NONE */
static uint16_t *vp_owner;    /* each slot's page, or NONE */
static uint8_t *vp_ref;       /* read since the hand passed */
static uint8_t *vp_pend;      /* asked for, not loaded yet */
static neo_vpage_read_fn vp_read;
static volatile uint16_t vp_ring[RING];
static volatile uint32_t vp_head, vp_tail;    /* core 1 writes head, core 0 tail */
static uint16_t vp_todo[RING];                /* core 0's: asked, not yet loaded */
static unsigned vp_ntodo;
static uint32_t vp_misses, vp_loads, vp_load_us, vp_dropped;

bool neo_vpage_setup(uint32_t vsz, uint32_t flash_bytes, uint32_t v2_at, uint8_t *cache, unsigned slots,
                     void *(*alloc)(uint32_t n), neo_vpage_read_fn read) {
    neo_vp_flash = 0;
    if (flash_bytes >= vsz || !cache || slots < 4) return false;
    vp_vsz = vsz, vp_v2_at = v2_at;
    vp_pages = (vsz - flash_bytes + VPG - 1) >> NEO_VPAGE_SHIFT;
    vp_cache = cache, vp_slots = slots, vp_hand = 0, vp_read = read;
    vp_tab = alloc(vp_pages * 2);
    vp_pend = alloc(vp_pages);
    vp_owner = alloc(slots * 2);
    vp_ref = alloc(slots);
    if (!vp_tab || !vp_pend || !vp_owner || !vp_ref) return false;
    memset(vp_tab, 0xff, vp_pages * 2);
    memset(vp_pend, 0, vp_pages);
    memset(vp_owner, 0xff, slots * 2);
    memset(vp_ref, 0, slots);
    vp_head = vp_tail = 0, vp_ntodo = 0;
    vp_misses = vp_loads = vp_load_us = vp_dropped = 0;
    __dmb();
    neo_vp_flash = flash_bytes;
    return true;
}

void neo_vpage_off(void) { neo_vp_flash = 0; }

/* ---- core 1 ---- */

static inline void VP_HOT(ask)(uint32_t pg) {
    if (pg >= vp_pages || vp_pend[pg] || vp_tab[pg] != NONE) return;
    const uint32_t h = vp_head;
    if (h - vp_tail >= RING) {
        vp_dropped++;
        return;
    }
    vp_pend[pg] = 1;
    vp_ring[h % RING] = (uint16_t)pg;
    __dmb();
    vp_head = h + 1;
}

uint8_t VP_HOT(neo_vpage_byte)(uint32_t o) {
    const uint32_t r = o - neo_vp_flash, pg = r >> NEO_VPAGE_SHIFT;
    if (o >= vp_vsz || pg >= vp_pages) return 0;
    const uint32_t slot = vp_tab[pg];
    if (slot == NONE) {   /* not in yet: silence for now, and asked for */
        vp_misses++;
        ask(pg);
        ask(pg + 1);
        return 0;
    }
    vp_ref[slot] = 1;
    if ((r & (VPG - 1)) < 4)   /* a page's start: the next ones asked for, ahead of the playing */
        for (uint32_t k = 1; k <= AHEAD; k++) ask(pg + k);
    uintptr_t a = (uintptr_t)(vp_cache + (slot << NEO_VPAGE_SHIFT) + (r & (VPG - 1)));
#ifdef PICO_ON_DEVICE
    a += XIP_NOCACHE_NOALLOC_BASE - XIP_BASE;   /* past the XIP cache, which core 0 lives on */
#endif
    return *(const volatile uint8_t *)a;
}

/* ---- core 0 ---- */

static void todo(uint32_t pg) {
    if (pg >= vp_pages || vp_tab[pg] != NONE) return;
    for (unsigned i = 0; i < vp_ntodo; i++)
        if (vp_todo[i] == pg) return;
    if (vp_ntodo < RING) vp_todo[vp_ntodo++] = (uint16_t)pg;
}

static void key_on(uint32_t o) {   /* a sample from offset o: its first pages */
    if (o < neo_vp_flash || o >= vp_vsz) return;
    const uint32_t pg = (o - neo_vp_flash) >> NEO_VPAGE_SHIFT;
    todo(pg);
    todo(pg + 1);
}

static void load(uint32_t pg) {
    unsigned slot = vp_hand;
    for (unsigned tries = 0; tries < 2 * vp_slots; tries++) {   /* CLOCK: a page read since, passed once */
        slot = vp_hand;
        vp_hand = (vp_hand + 1) % vp_slots;
        if (!vp_ref[slot]) break;
        vp_ref[slot] = 0;
    }
    if (vp_owner[slot] != NONE) vp_tab[vp_owner[slot]] = NONE;   /* (core 1 stops reading it first) */
    vp_owner[slot] = NONE;
    __dmb();
    uint8_t *d = vp_cache + (slot << NEO_VPAGE_SHIFT);
    const uint32_t at = neo_vp_flash + (pg << NEO_VPAGE_SHIFT), n = vp_vsz - at < VPG ? vp_vsz - at : VPG;
    if (!vp_read(at, d, n)) return;
    vp_owner[slot] = (uint16_t)pg;
    vp_ref[slot] = 1;
    __dmb();
    vp_tab[pg] = (uint16_t)slot;
    vp_loads++;
}

/* the ADPCM registers as the log writes them (ymfm_opn.c's ports) */
static uint16_t ym_addr;
static uint8_t ym_a[0x30], ym_b[0x10];

void neo_vpage_frame(const uint32_t *log, unsigned n) {
    if (!neo_vp_flash) return;
    for (unsigned i = 0; i < n; i++) {
        const uint32_t e = log[i];
        if (GEO_YMLOG_KIND(e) != GEO_YMLOG_WRITE) continue;
        const uint32_t off = GEO_YMLOG_OFFSET(e), d = GEO_YMLOG_DATA(e);
        if (off == 0) ym_addr = (uint16_t)d;
        else if (off == 2) ym_addr = (uint16_t)(0x100 | d);
        else if (off == 1 && !(ym_addr & 0x100) && ym_addr >= 0x10 && ym_addr < 0x1c) {
            ym_b[ym_addr & 0x0f] = (uint8_t)d;
            if (ym_addr == 0x10 && (d & 0x80))   /* ADPCM-B started */
                key_on(vp_v2_at + ((uint32_t)(ym_b[0x02] | ym_b[0x03] << 8) << 8));
        } else if (off == 3 && (ym_addr & 0x100) && ym_addr < 0x130) {
            const uint32_t r = ym_addr & 0x3f;
            ym_a[r] = (uint8_t)d;
            if (r == 0 && !(d & 0x80))   /* ADPCM-A key-ons */
                for (uint32_t ch = 0; ch < 6; ch++)
                    if (d >> ch & 1) key_on((uint32_t)(ym_a[0x10 + ch] | ym_a[0x18 + ch] << 8) << 8);
        }
    }
    /* core 1's asks */
    while (vp_tail != vp_head) {
        const uint32_t pg = vp_ring[vp_tail % RING];
        vp_tail++;
        if (pg < vp_pages) {
            vp_pend[pg] = 0;
            todo(pg);
        }
    }
    /* the key-ons' first (they are this frame's, core 1 plays them next), a few a frame */
    unsigned k = 0;
    const uint32_t t0 = time_us_32();
    while (k < vp_ntodo && k < LOAD_MAX) load(vp_todo[k++]);
    vp_load_us += time_us_32() - t0;
    memmove(vp_todo, vp_todo + k, (vp_ntodo - k) * sizeof vp_todo[0]);
    vp_ntodo -= k;
}

void neo_vpage_stat(void) {
    if (!neo_vp_flash) return;
    printf("stat: samples paged past %lu KB: %lu loads (%lu ms), %lu read before they were in, %lu asks dropped\n",
           (unsigned long)(neo_vp_flash >> 10), (unsigned long)vp_loads, (unsigned long)(vp_load_us / 1000),
           (unsigned long)vp_misses, (unsigned long)vp_dropped);
    vp_loads = vp_load_us = vp_misses = vp_dropped = 0;
}
