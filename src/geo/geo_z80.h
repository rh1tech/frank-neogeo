/*
Copyright (c) 2022-2026 Rupert Carmichael
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

3. Neither the name of the copyright holder nor the names of its
   contributors may be used to endorse or promote products derived from
   this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#ifndef GEO_Z80_H
#define GEO_Z80_H

int geo_z80_run(unsigned);
void geo_z80_busreq(unsigned);
void geo_z80_nmi(void);
void geo_z80_assert_irq(unsigned);
void geo_z80_clear_irq(void);
void geo_z80_assert_reset(void);
void geo_z80_clear_reset(void);
void geo_z80_init(void);
void geo_z80_reset(void);
void geo_z80_set_mrom(unsigned);
void geo_z80_set_cd_mode(void);
void geo_z80_state_load(uint8_t*, unsigned);
void geo_z80_state_save(uint8_t*);
const void* geo_z80_ram_ptr(void);

/* frank-neogeo: the idle-loop skip (geo.c) */
#include <stddef.h>
#include "z80/z80.h"
extern unsigned geo_z80_touched;
#ifdef GEO_Z80_CORE
#define z80 z80_core_s   /* (both have a struct z80) */
#include "z80_core.h"   /* z80-core (z80_core/) in place of z80/z80.c */
#undef z80
typedef struct { uint8_t b[offsetof(z80_t, irq) + 2]; } geo_z80_snap_t;
extern z80_t geo_z80_regs;
static inline unsigned geo_z80_pc(void) { return geo_z80_regs.pc.w; }
void geo_z80_watch(unsigned on);      /* 1: each write sets geo_z80_touched */
int geo_z80_go(int cycles);           /* run at least so many; the cycles run */
void geo_z80_elapsed(unsigned cycs);  /* geo.c's: the run is so far, before a YM2610 access */
#else
typedef struct { uint8_t b[sizeof(z80) - offsetof(z80, pc)]; } geo_z80_snap_t;
extern z80 z80ctx;
static inline unsigned geo_z80_pc(void) { return z80ctx.pc; }
#endif
void geo_z80_snap(geo_z80_snap_t*);
int geo_z80_same(const geo_z80_snap_t*, unsigned*);
void geo_z80_add_r(unsigned);

#endif
