/*
 * frank-neogeo — the 68000 benchmark, stage 2: frank-amiga's Musashi with
 * its own fast paths (AMIGA_FETCH_WINDOW: the PC a host pointer into a
 * window of big-endian memory, m68k_fast[]'s RAM and ROM read and written
 * by the handlers themselves). The program, the BIOS and the work RAM are
 * big-endian copies here; the fast table is made from the machine's page
 * tables (ng_rd, ng_wr), whose little-endian words it stands for, and made
 * again where a write may switch the program's bank. The machine's own RAM
 * (ng.ram) gets the CPU's copy back before its state CRC (rig_sync_ram).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "m68k.h"
#ifdef PICO_ON_DEVICE
#include "frank/platform.h"
#endif
#include "ng.h"
#include "ng_bus.h"
#include "ng_port.h"
#include "rig.h"

#ifndef AMIGA_HOT
#define AMIGA_HOT
#endif

int m68k_execute_amiga(int cycles);
int rig_execute(int cycles) { return m68k_execute_amiga(cycles); }
const char *rig_name(void) { return "frank-amiga Musashi 4.60, its fetch window and fast table"; }

static const uint8_t *le_p, *le_bios;   /* the machine's (little-endian words) */
static uint32_t p_size;
static uint8_t *be_p, *be_bios, *be_ram;
static uint16_t *le_ram;
static const unsigned char *fetch_rd[256];   /* as m68k_fast[].rd, bank 0's code too */
static const uint16_t *bank_seen[16];        /* ng_rd[0x20..0x2f] as the table was made from them */

unsigned int amiga_bus_instr;

/* the big-endian byte of machine word pointer w, or NULL */
static const uint8_t *be_of(const uint16_t *w) {
    const uint8_t *b = (const uint8_t *)w;
    if (b >= le_p && b < le_p + p_size) return be_p + (b - le_p);
    if (b >= le_bios && b < le_bios + 0x20000) return be_bios + (b - le_bios);
    if (w >= le_ram && w < le_ram + 0x8000) return be_ram + ((const uint8_t *)w - (const uint8_t *)le_ram);
    return NULL;
}

/* bank b's pointer, pre-biased (p[address]); NULL: the machine's (I/O, the palette, the vectors) */
static const unsigned char *bank_rd(unsigned b) {
    const ng_page_t *p = &ng_rd[b];
    if (!p->ptr || p->lo || p->span != 0x10000u || (p->mask & 0xffffu) != 0xffffu) return NULL;
    const uint8_t *be = be_of(p->ptr);
    return be ? be + ((b << 16) & p->mask) - (b << 16) : NULL;
}

static void AMIGA_HOT make_banks(unsigned from, unsigned to) {
    for (unsigned b = from; b <= to; b++) {
        m68k_fast[b].rd = bank_rd(b);
        const ng_wpage_t *w = &ng_wr[b];
        m68k_fast[b].wr = w->ptr && !w->lo && w->span == 0x10000u && (w->mask & 0xffffu) == 0xffffu &&
                                  be_of(w->ptr)
                              ? (unsigned char *)be_of(w->ptr) + ((b << 16) & w->mask) - (b << 16)
                              : NULL;
        fetch_rd[b] = m68k_fast[b].rd;
        if (b >= 0x20 && b <= 0x2f) bank_seen[b - 0x20] = ng_rd[b].ptr;
    }
    /* bank 0: its code from the program (only the vectors move) */
    if (from == 0 && le_p) fetch_rd[0] = be_p;
}

static void AMIGA_HOT banks_check(void) {
    for (unsigned i = 0; i < 16; i++)
        if (ng_rd[0x20 + i].ptr != bank_seen[i]) {
            make_banks(0x20, 0x2f);
            m68k_set_fetch_window(NULL, 0, 0);   /* the code there may have moved */
            return;
        }
}

static void swap_copy(uint8_t *dst, const uint8_t *src, uint32_t n) {
    for (uint32_t i = 0; i < n; i += 2) dst[i] = src[i + 1], dst[i + 1] = src[i];
}

void rig_after_start(const void *r) {
    const ng_rom_t *rom = r;
    if (!rom) return;   /* the game is over (its program was converted in place: the caller frees it) */
    le_p = (const uint8_t *)rom->p, p_size = rom->p_size, le_bios = (const uint8_t *)rom->bios;
    uint32_t n;
    le_ram = ng_scratch(&n);
    /* the program converted in place: one copy (KOF '98's 6 MB twice is more PSRAM than there is). The
     * machine's page tables still point into it - as addresses only: the fast table is made from them,
     * and bank 0, which the machine would serve itself (the vectors), is served here. */
    be_p = (uint8_t *)rom->p;
    if (!be_bios) be_bios = malloc(0x20000);
#ifdef PICO_ON_DEVICE
    if (!be_ram) be_ram = frank_sram_malloc(0x10000);   /* the work RAM in SRAM (malloc: PSRAM above 14 KB) */
#else
    if (!be_ram) be_ram = malloc(0x10000);
#endif
#ifdef PICO_ON_DEVICE
    printf("rig: P %lu bytes: copy %p, PSRAM free %u, SRAM free %u\n", (unsigned long)p_size, be_p,
           (unsigned)frank_psram_free(), (unsigned)frank_sram_free());
#endif
    if (!be_bios || !be_ram) {
        printf("rig: no memory for the copies\n");
        for (;;) {}
    }
    for (uint32_t i = 0; i < p_size; i += 2) {
        const uint8_t t = be_p[i];
        be_p[i] = be_p[i + 1], be_p[i + 1] = t;
    }
    swap_copy(be_bios, le_bios, 0x20000);
    swap_copy(be_ram, (const uint8_t *)le_ram, 0x10000);
    memset(m68k_fast_wmap, 0, M68K_FAST_WMAP);
    make_banks(0, 255);
    m68k_set_fetch_window(NULL, 0, 0);
}

/* the CPU's RAM into the machine's, for its state CRC */
void rig_sync_ram(void) { swap_copy((uint8_t *)le_ram, be_ram, 0x10000); }

/* ---- what the core calls (m68kf_*_slow, m68kcpu.c) ---- */

/* bank 0's bytes: the BIOS's vectors while they are in (the machine's page
 * starts at 0x80 then), else the program's */
static inline const unsigned char *bank0(unsigned a) {
    return a < 0x80 && ng_rd[0].lo ? be_bios : fetch_rd[0];
}

AMIGA_HOT unsigned int m68k_read_memory_8(unsigned int a) {
    a &= 0xffffff;
    const unsigned char *p = a < 0x10000 ? bank0(a) : m68k_fast[a >> 16].rd;
    return p ? p[a] : ng_m68k_read8(a);
}
AMIGA_HOT unsigned int m68k_read_memory_16(unsigned int a) {
    a &= 0xffffff;
    const unsigned char *p = a < 0x10000 ? bank0(a) : m68k_fast[a >> 16].rd;
    return p ? (unsigned)p[a] << 8 | p[a + 1] : ng_m68k_read16(a);
}
AMIGA_HOT unsigned int m68k_read_memory_32(unsigned int a) {
    return m68k_read_memory_16(a) << 16 | m68k_read_memory_16(a + 2);
}
AMIGA_HOT void m68k_write_memory_8(unsigned int a, unsigned int v) {
    a &= 0xffffff;
    unsigned char *p = m68k_fast[a >> 16].wr;
    if (p) {
        p[a] = (unsigned char)v;
        return;
    }
    ng_m68k_write8(a, v);
    if (a >= 0x200000 && a < 0x300000) banks_check();
}
AMIGA_HOT void m68k_write_memory_16(unsigned int a, unsigned int v) {
    a &= 0xffffff;
    unsigned char *p = m68k_fast[a >> 16].wr;
    if (p) {
        p[a] = (unsigned char)(v >> 8), p[a + 1] = (unsigned char)v;
        return;
    }
    ng_m68k_write16(a, v);
    if (a >= 0x200000 && a < 0x300000) banks_check();
}
AMIGA_HOT void m68k_write_memory_32(unsigned int a, unsigned int v) {
    m68k_write_memory_16(a, v >> 16);
    m68k_write_memory_16(a + 2, v & 0xffff);
}

/* the window: the run of banks the same memory follows on in (pre-biased pointers equal) */
AMIGA_HOT void m68k_fetch_window(unsigned int a) {
    a &= 0xffffff;
    const unsigned b = a >> 16;
    const unsigned char *p = fetch_rd[b];
    if (!p) {
        m68k_set_fetch_window(NULL, 0, 0);
        return;
    }
    unsigned first = b, last = b;
    while (first > 0 && fetch_rd[first - 1] == p) first--;
    while (last < 255 && fetch_rd[last + 1] == p) last++;
    m68k_set_fetch_window(p + (first << 16), first << 16, (last - first + 1) << 16);
}

void m68k_fetch_stage(unsigned int a, unsigned char *buf, unsigned int n) {
    for (unsigned i = 0; i < n; i++) {
        const unsigned x = (a + i) & 0xffffff;
        const unsigned char *p = fetch_rd[x >> 16];
        buf[i] = p ? p[x] : (unsigned char)ng_m68k_read8(x);
    }
}

AMIGA_HOT unsigned int m68ki_fetch_slow16(unsigned int a) {
    m68k_fetch_window(a);
    a &= 0xffffff;
    const unsigned char *p = fetch_rd[a >> 16];
    return p ? (unsigned)p[a] << 8 | p[a + 1] : ng_m68k_read16(a);
}

void m68k_fast_mirror(unsigned int a, unsigned int v, unsigned int size) { (void)a, (void)v, (void)size; }
