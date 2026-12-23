/*
 * frank-neogeo: z80-core's options (Z80_CONFIG_H; the assembler reads it too)
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef NEO_Z80_CONFIG_H
#define NEO_Z80_CONFIG_H

/* 2 KB pages: the NEO-ZMC's smallest bank and the work RAM. Writes to ROM take a call. */
#define Z80_PAGE_SHIFT  11
#define Z80_PAGE_HOLES  1
#define Z80_PAGE_TABLE  geo_z80_rpage
#define Z80_READ_TABLE  geo_z80_rpage
#define Z80_WRITE_TABLE geo_z80_wpage
#define Z80_LIVE        1
#define Z80_SMALL       1               /* 10 KB less SRAM: Z0 needs them */
#define Z80_READ        geo_z80_cb_read
#define Z80_FETCH       geo_z80_cb_read
#define Z80_OPERAND     geo_z80_cb_read
#define Z80_WRITE       geo_z80_cb_write
#define Z80_IN          geo_z80_cb_in
#define Z80_OUT         geo_z80_cb_out
#define Z80_IFF         geo_z80_cb_iff
#define Z80_FAST        __attribute__((section(".time_critical.z80c")))

#endif
