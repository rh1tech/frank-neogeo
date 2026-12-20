/*
 * frank-neogeo — the Z80's memory map (geo_z80.c's geo_z80_mem_rd/wr) inline,
 * for z80.c's Z80_READ_BYTE / Z80_WRITE_BYTE: no call through a pointer for
 * each byte the Z80 reads.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */
#pragma once
#include <stdint.h>

extern uint8_t *mrom;
extern uint8_t zram[];
extern uint32_t zbank[4];
extern unsigned geo_z80_touched;
void geo_z80_mem_wr_out(uint16_t addr, uint8_t data);

static inline uint8_t geo_z80_rd(uint16_t addr) {
    if (addr < 0x8000) // Static main code bank
        return mrom[addr];
    else if (addr < 0xc000) // Switchable Bank 0
        return mrom[zbank[0] + (addr & 0x3fff)];
    else if (addr < 0xe000) // Switchable Bank 1
        return mrom[zbank[1] + (addr & 0x1fff)];
    else if (addr < 0xf000) // Switchable Bank 2
        return mrom[zbank[2] + (addr & 0x0fff)];
    else if (addr < 0xf800) // Switchable Bank 3
        return mrom[zbank[3] + (addr & 0x07ff)];
    return zram[addr & 0x07ff]; // Work RAM
}

static inline void geo_z80_wr(uint16_t addr, uint8_t data) {
    geo_z80_touched = 1;
    if (addr > 0xf7ff)
        zram[addr & 0x07ff] = data;
    else
        geo_z80_mem_wr_out(addr, data);
}
