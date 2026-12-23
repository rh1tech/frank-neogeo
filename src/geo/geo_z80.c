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

#include <stdbool.h>
#include <string.h>
#include <stddef.h>
#include <stdint.h>

#include "geo.h"
#include "geo_ymfm.h"
#include "geo_z80.h"
#include "geo_serial.h"
#include "ymfm/ymfm_opn.h"
#include "z80/z80.h"

z80 z80ctx; // frank-neogeo: seen by geo.c (geo_z80_pc)
#ifdef GEO_Z80EVT
unsigned long geo_z80_total;
#include <stdio.h>
#define Z80EVT(...) fprintf(stderr, "z80evt %lu pc %04x " , geo_z80_total, z80ctx.pc), fprintf(stderr, __VA_ARGS__)
#else
#define Z80EVT(...) ((void)0)
#endif


static romdata_t *romdata = NULL;
uint8_t *mrom = NULL; // frank-neogeo: these three seen by z80.c (geo_z80_mem.h)

static uint8_t nmi_enabled = 0;
static uint8_t busreq = 0;
uint8_t zram[SIZE_2K];
uint32_t zbank[4];

// Neo Geo CD has flat 64K RAM
static uint8_t geo_z80_cd_mem_rd(void *userdata, uint16_t addr) {
    (void)userdata;
    return mrom[addr];
}

static void geo_z80_cd_mem_wr(void *userdata, uint16_t addr, uint8_t data) {
    (void)userdata;
    mrom[addr] = data;
}

/* Z80 Memory Map
 * =====================================================================
 * |  Address Range  | Size | Description                              |
 * =====================================================================
 * | 0x0000 - 0x7fff |  32K | Static main code bank (start of M1 ROM)  |
 * ---------------------------------------------------------------------
 * | 0x8000 - 0xbfff |  16K | Switchable Bank 0                        |
 * ---------------------------------------------------------------------
 * | 0xc000 - 0xdfff |   8K | Switchable Bank 1                        |
 * ---------------------------------------------------------------------
 * | 0xe000 - 0xefff |   4K | Switchable Bank 2                        |
 * ---------------------------------------------------------------------
 * | 0xf000 - 0xf7ff |   2K | Switchable Bank 3                        |
 * ---------------------------------------------------------------------
 * | 0xf800 - 0xffff |   2K | Work RAM                                 |
 * ---------------------------------------------------------------------
 *
 * The NEO-ZMC (Z80 Memory Controller) is a chip on the cartridge which
 * handles memory mapping.
 */
GEO_HOT static uint8_t geo_z80_mem_rd(void *userdata, uint16_t addr) {
    (void)userdata;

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

    // Work RAM
    return zram[addr & 0x07ff];
}

#ifdef GEO_Z80_CORE
/* frank-neogeo: z80-core. The registers are in geo_z80_regs; z80ctx, the
 * old core's, has them for a saved state only. */
#define Z80_LINE_ASSERT 2 /* z80.c's */
z80_t geo_z80_regs;
uint8_t *geo_z80_rpage[32], *geo_z80_wpage[32];
static uint16_t irq_line;       /* the YM2610's, apart: accepting an NMI clears regs.irq */
static unsigned watch;          /* 1: the work RAM's writes take a call */
static int run_for = -1;        /* geo_z80_go's cycles; -1: not in it */
static int run_cut;             /* those a callback took away to end the run */

static void map_pages(void) {
    for (unsigned i = 0; i < 32; ++i) {
        const unsigned a = i << 11;
        uint8_t *p;
        if (ngsys.cdmode) p = mrom ? mrom + a : NULL;
        else if (i == 31) p = zram;
        else if (!mrom) p = NULL;
        else if (a < 0x8000) p = mrom + a;
        else if (a < 0xc000) p = mrom + zbank[0] + (a & 0x3fff);
        else if (a < 0xe000) p = mrom + zbank[1] + (a & 0x1fff);
        else if (a < 0xf000) p = mrom + zbank[2] + (a & 0x0fff);
        else p = mrom + zbank[3];
        geo_z80_rpage[i] = p;
        geo_z80_wpage[i] = NULL;
    }
    if (!ngsys.cdmode && !watch)
        geo_z80_wpage[31] = zram;
}

static void irq_update(void) {
    if (!(geo_z80_regs.irq & Z80_IRQ_NMI))
        geo_z80_regs.irq = irq_line;
}
#else
#define map_pages() ((void)0)
#endif

/* frank-neogeo: set by what an idle loop must not do (write, a port, an
   interrupt line): geo.c's idle-loop skip */
unsigned geo_z80_touched = 1;

void geo_z80_mem_wr_out(uint16_t addr, uint8_t data) { // frank-neogeo: (geo_z80_mem.h)
    geo_log(GEO_LOG_DBG, "Z80 write outside RAM: %04x %02x\n", addr, data);
}

GEO_HOT static void geo_z80_mem_wr(void *userdata, uint16_t addr, uint8_t data) {
    (void)userdata;
    geo_z80_touched = 1;

    if (addr > 0xf7ff)
        zram[addr & 0x07ff] = data;
    else
        geo_log(GEO_LOG_DBG, "Z80 write outside RAM: %04x %02x\n", addr, data);
}

/* Z80 Port Map
 * =====================================================================
 * | Address   | Read                          | Write          | Mask |
 * =====================================================================
 * |      0x00 | Read 68K code/NMI Acknowledge | Clear 68K code | 0x0c |
 * ---------------------------------------------------------------------
 * | 0x04-0x07 | YM2610 Read                   | YM2610 Write   | 0x0c |
 * ---------------------------------------------------------------------
 * |      0x08 | Set Switchable Bank 3         | Enable NMIs    | 0x1c |
 * ---------------------------------------------------------------------
 * |      0x09 | Set Switchable Bank 2         | Enable NMIs    | 0x1c |
 * ---------------------------------------------------------------------
 * |      0x0a | Set Switchable Bank 1         | Enable NMIs    | 0x1c |
 * ---------------------------------------------------------------------
 * |      0x0b | Set Switchable Bank 0         | Enable NMIs    | 0x1c |
 * ---------------------------------------------------------------------
 * |      0x0c | SDRD1 (?)                     | Reply to 68K   | 0x0c |
 * ---------------------------------------------------------------------
 * |      0x18 | Address 0x08 (?)              | Disable NMIs   | 0x1c |
 * ---------------------------------------------------------------------
 */
static inline void geo_z80_bankswap(uint8_t bank, uint16_t port) {
    /* The NEO-ZMC switches ROM banks through Z80 IO Port reads. The 8 most
       significant bits of the port address are used to determine the ROM bank
       to swap in.
    */
    switch (bank) {
        case 0:
            zbank[0] = ((port >> 8) & 0x0f) * SIZE_16K;
            break;
        case 1:
            zbank[1] = ((port >> 8) & 0x1f) * SIZE_8K;
            break;
        case 2:
            zbank[2] = ((port >> 8) & 0x3f) * SIZE_4K;
            break;
        case 3:
            zbank[3] = ((port >> 8) & 0x7f) * SIZE_2K;
            break;
    }
    map_pages();
}

GEO_HOT static uint8_t geo_z80_port_rd(z80 *userdata, uint16_t port) {
    if (userdata) { } // Unused
    geo_z80_touched = 1;

    switch (port & 0xff) {
        case 0x00: {
            // Acknowledge NMI - to implement
            Z80EVT("rd code %02x\n", ngsys.sound_code);
            return ngsys.sound_code;
        }
        case 0x04: case 0x05: case 0x06: case 0x07: {
#ifdef GEO_Z80EVT
            { const uint8_t v = ym2610_read(port); if (geo_z80_total > 25472000 && geo_z80_total < 25523300) Z80EVT("rd ym %u %02x\n", port & 3, v); return v; }
#endif
            return ym2610_read(port);
        }
        case 0x08: {
            geo_z80_bankswap(3, port);
            break;
        }
        case 0x09: {
            geo_z80_bankswap(2, port);
            break;
        }
        case 0x0a: {
            geo_z80_bankswap(1, port);
            break;
        }
        case 0x0b: {
            geo_z80_bankswap(0, port);
            break;
        }
        case 0x0c: {
            geo_log(GEO_LOG_DBG, "Z80 port read 0x0c\n");
            break;
        }
        case 0x0e: {
            // Unknown, many games read from this port (and write to 0x0d)
            break;
        }
        case 0x18: {
            geo_log(GEO_LOG_DBG, "Z80 port read 0x18\n");
            break;
        }
        default: {
            geo_log(GEO_LOG_DBG, "Z80 port read 0x%04x\n", port);
            break;
        }
    }
    return 0;
}

GEO_HOT static void geo_z80_port_wr(z80 *userdata, uint16_t port, uint8_t value) {
    if (userdata) { } // Unused
    geo_z80_touched = 1;

    switch (port & 0xff) {
        case 0x00: case 0xc0: { // FIXME: Port decoding can be improved
            ngsys.sound_code = 0;
            break;
        }
        case 0x04: case 0x05: case 0x06: case 0x07: {
            geo_ymfm_write(port, value); // frank-neogeo: logged for the sound (GEO_YM_SPLIT)
            break;
        }
        case 0x08: case 0x09: case 0x0a: case 0x0b: {
            nmi_enabled = 1;
            break;
        }
        case 0x0c: {
            ngsys.sound_reply = value;
            break;
        }
        case 0x0d: {
            // Unknown, many games write to this port (and read from 0x0e)
            break;
        }
        case 0x18: {
            nmi_enabled = 0;
            break;
        }
        default: {
            geo_log(GEO_LOG_DBG, "Z80 port write: %04x, %02x\n", port, value);
            break;
        }
    }
}

#ifdef GEO_Z80_CORE
GEO_HOT uint8_t geo_z80_cb_read(uint16_t addr) {
    return ngsys.cdmode ? mrom[addr] : geo_z80_mem_rd(NULL, addr);
}

GEO_HOT void geo_z80_cb_write(uint16_t addr, uint8_t data) {
    if (ngsys.cdmode)
        mrom[addr] = data;
    else
        geo_z80_mem_wr(NULL, addr, data);
}

/* The YM2610 to the start of the instruction that touches it. What a write
 * does to its timers may bring the next expiry forward: the run ends then,
 * and geo.c looks again how far it may go. */
GEO_HOT static inline void ym_time(void) {
    if (run_for >= 0)
        geo_z80_elapsed((unsigned)(run_for - (geo_z80_regs.left + geo_z80_regs.hold)));
}

GEO_HOT uint8_t geo_z80_cb_in(uint16_t port) {
    if ((port & 0xfc) == 0x04)
        ym_time();
    return geo_z80_port_rd(NULL, port);
}

GEO_HOT void geo_z80_cb_out(uint16_t port, uint8_t value) {
    if ((port & 0xfc) != 0x04) {
        geo_z80_port_wr(NULL, port, value);
        return;
    }
    ym_time();
    const unsigned before = geo_ymfm_samples_to_timer();
    geo_z80_port_wr(NULL, port, value);
    if (run_for >= 0 && geo_ymfm_samples_to_timer() != before) {
        run_cut += geo_z80_regs.left + geo_z80_regs.hold;
        geo_z80_regs.left = geo_z80_regs.hold = 0;
    }
}

/* after EI, DI, RETN: the line again if an NMI has cleared it */
GEO_HOT void geo_z80_cb_iff(z80_t *c) { (void)c; irq_update(); }

GEO_HOT int geo_z80_go(int cycles) {
    if (busreq)
        return cycles;
    irq_update();
    run_for = cycles;
    run_cut = 0;
    const int left = z80_core_run(&geo_z80_regs, cycles);
    run_for = -1;
    return cycles - run_cut - left;
}

void geo_z80_watch(unsigned on) {
    watch = on;
    if (!ngsys.cdmode)
        geo_z80_wpage[31] = on ? NULL : zram;
}

/* the old core's structure <-> z80-core's */
static void regs_store(void) {
    const z80_t *r = &geo_z80_regs;
    z80 *c = &z80ctx;
    c->pc = r->pc.w; c->sp = r->sp.w; c->ix = r->ix.w; c->iy = r->iy.w; c->mem_ptr = r->wz.w;
    c->a = r->af.hi; c->f = r->af.lo; c->b = r->bc.hi; c->c = r->bc.lo;
    c->d = r->de.hi; c->e = r->de.lo; c->h = r->hl.hi; c->l = r->hl.lo;
    c->a_ = r->af_alt.hi; c->f_ = r->af_alt.lo; c->b_ = r->bc_alt.hi; c->c_ = r->bc_alt.lo;
    c->d_ = r->de_alt.hi; c->e_ = r->de_alt.lo; c->h_ = r->hl_alt.hi; c->l_ = r->hl_alt.lo;
    c->i = r->i; c->r = r->r; c->interrupt_mode = r->im;
    c->iff1 = !!(r->state & Z80_IFF1); c->iff2 = !!(r->state & Z80_IFF2);
    c->halted = !!(r->state & Z80_HALTED);
    c->iff_delay = (r->state & Z80_SHIELD) && c->iff1;   /* right after EI */
    c->irq_data = (uint8_t)irq_line;
    c->irq_pending = irq_line ? Z80_LINE_ASSERT : 0;
    c->nmi_pending = r->irq & Z80_IRQ_NMI ? 1 : 0;       /* a pulse */
    c->q = r->q ? r->af.lo : 0;
}

static void regs_load(void) {
    z80_t *r = &geo_z80_regs;
    const z80 *c = &z80ctx;
    r->pc.w = c->pc; r->sp.w = c->sp; r->ix.w = c->ix; r->iy.w = c->iy; r->wz.w = c->mem_ptr;
    r->af.hi = c->a; r->af.lo = c->f; r->bc.hi = c->b; r->bc.lo = c->c;
    r->de.hi = c->d; r->de.lo = c->e; r->hl.hi = c->h; r->hl.lo = c->l;
    r->af_alt.hi = c->a_; r->af_alt.lo = c->f_; r->bc_alt.hi = c->b_; r->bc_alt.lo = c->c_;
    r->de_alt.hi = c->d_; r->de_alt.lo = c->e_; r->hl_alt.hi = c->h_; r->hl_alt.lo = c->l_;
    r->i = c->i; r->r = c->r; r->im = c->interrupt_mode;
    r->state = (uint8_t)((c->iff1 || c->iff_delay ? Z80_IFF1 : 0) | (c->iff2 || c->iff_delay ? Z80_IFF2 : 0) |
                         (c->halted ? Z80_HALTED : 0) | (c->iff_delay ? Z80_SHIELD : 0));
    irq_line = c->irq_pending ? Z80_IRQ(c->irq_data) : Z80_IRQ_NONE;
    r->irq = c->nmi_pending ? Z80_IRQ_NMI : irq_line;
    r->q = c->q != 0;
}
#define CPU_RESET() z80_core_reset(&geo_z80_regs)
#else
#define CPU_RESET() z80_reset(&z80ctx)
#define regs_store() ((void)0)
#define regs_load() ((void)0)
#endif

// Reset the Z80
void geo_z80_reset(void) {
    geo_z80_touched = 1;
    CPU_RESET();
    geo_ymfm_reset(); // frank-neogeo: logged for the sound (GEO_YM_SPLIT)
    nmi_enabled = 0;

    if (ngsys.cdmode)
        { mrom = romdata->m; map_pages(); }
    else // Set the M ROM based on system type - AES does not have SM1 ROM
        geo_z80_set_mrom(ngsys.sys == SYSTEM_AES);
}

// Initialize the Z80
void geo_z80_init(void) {
    /* The NEO-ZMC initializes all banks to 0 (verified on hardware):
         https://wiki.neogeodev.org/index.php?title=Z80_bankswitching
       Some games did not do any bankswitching at all, so initial values are
       set to handle such cases.
    */
    //zbank[0] = zbank[1] = zbank[2] = zbank[3] = 0x0000;
    zbank[0] = 0x8000;
    zbank[1] = 0xc000;
    zbank[2] = 0xe000;
    zbank[3] = 0xf000;

#ifndef GEO_Z80_CORE
    z80_init(&z80ctx);
#endif
    z80ctx.read_byte = &geo_z80_mem_rd;
    z80ctx.write_byte = &geo_z80_mem_wr;
    z80ctx.port_in = &geo_z80_port_rd;
    z80ctx.port_out = &geo_z80_port_wr;

    // Get ROM data pointer
    romdata = geo_romdata_ptr();
    CPU_RESET();
    map_pages();
}

// Run at least N Z80 cycles
#ifdef GEO_Z80HIST
unsigned long geo_z80hist[65536];
#endif
GEO_HOT int geo_z80_run(unsigned cycs) {
#ifdef GEO_Z80EVT
    { const unsigned pc0 = z80ctx.pc; int c = busreq ? 1 : (cycs == 1 ? (int)z80_step(&z80ctx) : (int)z80_step_n(&z80ctx, cycs));
      if (geo_z80_total > 25472690 && geo_z80_total < 25523300) fprintf(stderr, "z80tr %lu %04x %d %d a%02x f%02x hl%04x\n", geo_z80_total, pc0, c, busreq, z80ctx.a, z80ctx.f, (z80ctx.h << 8) | z80ctx.l);
      geo_z80_total += c; return c; }
#endif
    if (busreq)
        return 1;
#ifdef GEO_Z80_CORE
    irq_update();
    return (int)cycs - z80_core_run(&geo_z80_regs, (int)cycs);
#endif
#ifndef GEO_Z80_CORE
    if (cycs == 1) // frank-neogeo: an instruction (geo.c's catch-up), straight
        return z80_step(&z80ctx);
#ifdef GEO_Z80HIST
    geo_z80hist[z80ctx.pc]++;
#endif
    return z80_step_n(&z80ctx, cycs);
#endif
}

// Assert or clear BUSREQ
void geo_z80_busreq(unsigned b) {
    busreq = b;
    geo_z80_touched = 1;
}

// Pulse the Z80 NMI line
void geo_z80_nmi(void) {
    geo_z80_touched = 1;
    Z80EVT("nmi code %02x en %d\n", ngsys.sound_code, nmi_enabled);
    if (nmi_enabled)
#ifdef GEO_Z80_CORE
        geo_z80_regs.irq = Z80_IRQ_NMI;
#else
        z80_pulse_nmi(&z80ctx);
#endif
}

// Assert the Z80 IRQ line
void geo_z80_assert_irq(unsigned l) {
    geo_z80_touched = 1;
    Z80EVT("irq on\n");
#ifdef GEO_Z80_CORE
    irq_line = Z80_IRQ(l);
    irq_update();
#else
    z80_assert_irq(&z80ctx, l & 0xff);
#endif
}

// Clear the Z80 IRQ line
void geo_z80_clear_irq(void) {
    geo_z80_touched = 1;
    Z80EVT("irq off\n");
#ifdef GEO_Z80_CORE
    irq_line = Z80_IRQ_NONE;
    irq_update();
#else
    z80_clr_irq(&z80ctx);
#endif
}

// Assert the Z80 RESET line
void geo_z80_assert_reset(void) {
    geo_z80_touched = 1;
    // Halt the Z80, and also reset the YM2610
#ifdef GEO_Z80_CORE
    geo_z80_regs.state |= Z80_HALTED;
#else
    z80ctx.halted = 1;
#endif
    geo_ymfm_reset(); // frank-neogeo: logged for the sound (GEO_YM_SPLIT)
}

// Clear the Z80 RESET line
void geo_z80_clear_reset(void) {
    // Reset the Z80, which also clears the halted flag
    CPU_RESET();
}

void geo_z80_set_mrom(unsigned m) {
    Z80EVT("mrom %u\n", m);
    mrom = m ? romdata->m : romdata->sm;
    map_pages();
}

void geo_z80_set_cd_mode(void) {
    mrom = romdata->m;
    busreq = 1; // CD mode should start with busreq set
    z80ctx.read_byte = &geo_z80_cd_mem_rd;
    z80ctx.write_byte = &geo_z80_cd_mem_wr;
    map_pages();
}

// Restore the Z80's state from external data
void geo_z80_state_load(uint8_t *st, unsigned ver) {
    geo_z80_touched = 1;
    z80ctx.pc = geo_serial_pop16(st);
    z80ctx.sp = geo_serial_pop16(st);
    z80ctx.ix = geo_serial_pop16(st);
    z80ctx.iy = geo_serial_pop16(st);
    z80ctx.mem_ptr = geo_serial_pop16(st);
    z80ctx.a = geo_serial_pop8(st);
    z80ctx.f = geo_serial_pop8(st);
    z80ctx.b = geo_serial_pop8(st);
    z80ctx.c = geo_serial_pop8(st);
    z80ctx.d = geo_serial_pop8(st);
    z80ctx.e = geo_serial_pop8(st);
    z80ctx.h = geo_serial_pop8(st);
    z80ctx.l = geo_serial_pop8(st);
    z80ctx.a_ = geo_serial_pop8(st);
    z80ctx.f_ = geo_serial_pop8(st);
    z80ctx.b_ = geo_serial_pop8(st);
    z80ctx.c_ = geo_serial_pop8(st);
    z80ctx.d_ = geo_serial_pop8(st);
    z80ctx.e_ = geo_serial_pop8(st);
    z80ctx.h_ = geo_serial_pop8(st);
    z80ctx.l_ = geo_serial_pop8(st);
    z80ctx.i  = geo_serial_pop8(st);
    z80ctx.r  = geo_serial_pop8(st);
    z80ctx.iff_delay = geo_serial_pop8(st);
    z80ctx.interrupt_mode = geo_serial_pop8(st);
    z80ctx.irq_data = geo_serial_pop8(st);
    z80ctx.iff1 = geo_serial_pop8(st);
    z80ctx.iff2 = geo_serial_pop8(st);
    z80ctx.halted = geo_serial_pop8(st);
    z80ctx.irq_pending = geo_serial_pop8(st);
    z80ctx.nmi_pending = geo_serial_pop8(st);
    // Q was added in state version 0x03; older states start it from 0
    z80ctx.q = ver >= 0x03 ? geo_serial_pop8(st) : 0;
    nmi_enabled = geo_serial_pop8(st);
    if (ngsys.cdmode)
        busreq = geo_serial_pop8(st);
    geo_serial_popblk(zram, st, SIZE_2K);
    for (int i = 0; i < 4; ++i) zbank[i] = geo_serial_pop32(st);
    regs_load();
    map_pages();
}

// Export the Z80's state
void geo_z80_state_save(uint8_t *st) {
    regs_store();
    geo_serial_push16(st, z80ctx.pc);
    geo_serial_push16(st, z80ctx.sp);
    geo_serial_push16(st, z80ctx.ix);
    geo_serial_push16(st, z80ctx.iy);
    geo_serial_push16(st, z80ctx.mem_ptr);
    geo_serial_push8(st, z80ctx.a);
    geo_serial_push8(st, z80ctx.f);
    geo_serial_push8(st, z80ctx.b);
    geo_serial_push8(st, z80ctx.c);
    geo_serial_push8(st, z80ctx.d);
    geo_serial_push8(st, z80ctx.e);
    geo_serial_push8(st, z80ctx.h);
    geo_serial_push8(st, z80ctx.l);
    geo_serial_push8(st, z80ctx.a_);
    geo_serial_push8(st, z80ctx.f_);
    geo_serial_push8(st, z80ctx.b_);
    geo_serial_push8(st, z80ctx.c_);
    geo_serial_push8(st, z80ctx.d_);
    geo_serial_push8(st, z80ctx.e_);
    geo_serial_push8(st, z80ctx.h_);
    geo_serial_push8(st, z80ctx.l_);
    geo_serial_push8(st, z80ctx.i);
    geo_serial_push8(st, z80ctx.r);
    geo_serial_push8(st, z80ctx.iff_delay);
    geo_serial_push8(st, z80ctx.interrupt_mode);
    geo_serial_push8(st, z80ctx.irq_data);
    geo_serial_push8(st, z80ctx.iff1);
    geo_serial_push8(st, z80ctx.iff2);
    geo_serial_push8(st, z80ctx.halted);
    geo_serial_push8(st, z80ctx.irq_pending);
    geo_serial_push8(st, z80ctx.nmi_pending);
    geo_serial_push8(st, z80ctx.q);
    geo_serial_push8(st, nmi_enabled);
    if (ngsys.cdmode)
        geo_serial_push8(st, busreq);
    geo_serial_pushblk(st, zram, SIZE_2K);
    for (int i = 0; i < 4; ++i) geo_serial_push32(st, zbank[i]);
}

// Return a pointer to Z80 RAM
const void* geo_z80_ram_ptr(void) {
    return zram;
}

/* frank-neogeo: the Z80's state for geo.c's idle-loop skip - all of it from
   PC on, R (the refresh counter, which the loop moves) aside */
#ifdef GEO_Z80_CORE
#define SNAP_AT 0
#define SNAP_OF geo_z80_regs
#define SNAP_R offsetof(z80_t, r)
#else
#define SNAP_AT offsetof(z80, pc)
#define SNAP_OF z80ctx
#define SNAP_R offsetof(z80, r)
#endif

GEO_HOT void geo_z80_snap(geo_z80_snap_t *s) {
    memcpy(s->b, (const uint8_t*)&SNAP_OF + SNAP_AT, sizeof s->b);
}

GEO_HOT int geo_z80_same(const geo_z80_snap_t *s, unsigned *rdelta) {
    geo_z80_snap_t now;
    geo_z80_snap(&now);
    const unsigned r = SNAP_R - SNAP_AT;
    *rdelta = (unsigned)(now.b[r] - s->b[r]) & 0x7f;
    now.b[r] = s->b[r];
    return !memcmp(now.b, s->b, sizeof now.b);
}

GEO_HOT void geo_z80_add_r(unsigned n) {
    SNAP_OF.r = (SNAP_OF.r & 0x80) | ((SNAP_OF.r + n) & 0x7f);
}
