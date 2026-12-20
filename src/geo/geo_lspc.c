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

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "geo.h"
#include "geo_cd.h"
#include "geo_m68k.h"
#include "geo_lspc.h"
#include "geo_serial.h"

#define M68K_CYC_PER_LINE 768

static void (*geo_lspc_fixline)(void);

#ifdef GEO_ARENA   /* frank-neogeo: the board's arena (src/neo_arena.S) */
extern lspc_t lspc;
#else
static lspc_t lspc;
#endif
static romdata_t *romdata = NULL;

static uint32_t *vbuf = NULL;
/* frank-neogeo's speed test: 16-bit BGR555 pixels, each line where the host
 * says (its frame buffer's row, or a scratch line for the borders) */
extern uint16_t *geo_line_ptr(unsigned scanline);

// Hacks
static unsigned sprlimit = 96; // Sprites-per-line limit
static unsigned skip_render; // Skip rendering during CD loading fast-forward

// Line buffering
static uint16_t linebuf[2][LSPC_WIDTH] __attribute__((aligned(4))); // Line buffers for sprite pixels
static uint16_t *lineptr; // frank-neogeo: this scanline's pixels (geo_line_ptr once a line)
/* frank-neogeo: a line drawn as the last time is not drawn again (its row of
   the frame buffer holds it still): a hash of all that goes into it - the
   sprite rows (by their place in the C ROM), the fix map's row, the palette's
   version, the bank... - against the one it was drawn with. 0: not known. */
static uint32_t palver = 1, fixver = 1;   // bumped by any change of a colour / of dynamic fix data
static uint32_t sh[2];                    // each line buffer's sprites (SH_EMPTY: none)
static uint32_t lh[264];                  // what each scanline was drawn with
static uint32_t lsh[264];                 // and its sprites (sh) then
static unsigned sdefer[2];                // (the jobs', below)
#define SH_EMPTY 0x5bd1e995u
static inline uint32_t hmix(uint32_t h, uint32_t v) {
    h ^= v;
    h *= 0x9e3779b1u;
    return h ^ (h >> 15);
}
unsigned long geo_lines_same, geo_lines_drawn;
void geo_lspc_fixver_bump(void) {
    ++fixver;
}
/* frank-neogeo: the columns drawn (the 8 at each side are not shown) */
#ifndef GEO_COL_FIRST
#define GEO_COL_FIRST 8
#define GEO_COL_END (LSPC_WIDTH - 8)
#endif
static unsigned lbactive = 0; // Active line buffer

static uint8_t *fixdata = NULL;

static unsigned fixbanksw = 0;
static uint32_t crommask = 0;

// Dynamic output palette with values converted from palette RAM
#ifdef GEO_ARENA
extern uint16_t palette_normal[SIZE_8K];
#else
static uint16_t palette_normal[SIZE_8K];
#endif
#ifdef PICO_ON_DEVICE
__attribute__((section(".psram_bss")))   /* frank-neogeo: the shadow's, seldom on: out of SRAM */
#endif
static uint16_t palette_shadow[SIZE_8K];
static uint16_t *palette = palette_normal;

// Palette lookup tables
static unsigned lut_normal[64];
static unsigned lut_shadow[64];

static unsigned reg_disblspr = 0;
static unsigned reg_disblfix = 0;
static unsigned reg_envideo = 0;

// Horizontal Shrink LUT -- from neogeodev
static unsigned lut_hshrink[0x10][0x10] = {
    { 0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0 }, // (15 pixel skipped, 1 remaining)
    { 0,0,0,0,1,0,0,0,1,0,0,0,0,0,0,0 }, // (14 pixels skipped...)
    { 0,0,0,0,1,0,0,0,1,0,0,0,1,0,0,0 },
    { 0,0,1,0,1,0,0,0,1,0,0,0,1,0,0,0 },
    { 0,0,1,0,1,0,0,0,1,0,0,0,1,0,1,0 },
    { 0,0,1,0,1,0,1,0,1,0,0,0,1,0,1,0 },
    { 0,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0 },
    { 1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0 },
    { 1,0,1,0,1,0,1,0,1,1,1,0,1,0,1,0 },
    { 1,0,1,1,1,0,1,0,1,1,1,0,1,0,1,0 },
    { 1,0,1,1,1,0,1,0,1,1,1,0,1,0,1,1 },
    { 1,0,1,1,1,0,1,1,1,1,1,0,1,0,1,1 },
    { 1,0,1,1,1,0,1,1,1,1,1,0,1,1,1,1 },
    { 1,1,1,1,1,0,1,1,1,1,1,0,1,1,1,1 },
    { 1,1,1,1,1,0,1,1,1,1,1,1,1,1,1,1 }, // (...1 pixel skipped)
    { 1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1 }, // (no pixels skipped, full size)
};
/* frank-neogeo: the same as bits (pixel p kept: bit p) */
static const uint16_t hmask[0x10] = {
    0x0100, 0x0110, 0x1110, 0x1114, 0x5114, 0x5154, 0x5554, 0x5555, 0x5755, 0x575d, 0xd75d, 0xd7dd, 0xf7dd, 0xf7df, 0xffdf, 0xffff
};

// Generate the "Raw" palette LUT
static void geo_lspc_palgen_raw(void) {
    // 6 bits means 64 iterations, as we include the "dark" bit as the LSB here
    for (unsigned i = 0; i < (1 << 6); ++i) {
        // Invert the "dark" bit
        unsigned raw = i ^ 0x01;

        /* Scale the 6-bit values to 8-bit values as percentages of a maximum.
           This is an integer equivalent of "((colour * 255.0) / 63.0) + 0.5",
           which results in the same integer value in all possible cases.
        */
        unsigned val = (raw * 259 + 33) >> 6;

        // Populate normal palette entry
        lut_normal[i] = val;

        /* Populate shadow palette entry by dividing original values in half
           to approximate a 150 ohm pulldown.
        */
        lut_shadow[i] = val >> 1;
    }
}

// Generate the "Resistor Network" palette LUT
static void geo_lspc_palgen_resnet(void) {
    /* The Neo Geo uses a resistor ladder DAC to convert digital palette values
       to analog RGB output. Each colour channel has 5 bits driving resistors
       connected to either VCC or GND based on the bit value. The output
       voltage is determined by the voltage divider formed by resistors to VCC
       versus resistors to GND.

       Additionally, a "dark" bit and "shadow" register can activate pulldown
       resistors to GND, reducing the output voltage (darkening the colour).

       Resistor Values (from schematic):
       Bit 0 (LSB): 220 ohms
       Bit 1:       470 ohms
       Bit 2:       1000 ohms
       Bit 3:       2200 ohms
       Bit 4 (MSB): 3900 ohms

       Dark bit pulldown: 8200 ohms (from Palette RAM entry)
       Shadow pulldown:   150 ohms (activated by REG_SHADOW)

       The dark bit signal passes through a 74LS05 open collector inverter
       before reaching the pulldown resistor on each RGB channel.
    */
    double resistance[5] = { 3900.0, 2200.0, 1000.0, 470.0, 220.0 };
    double pd_dark = 8200.0;
    double pd_shadow = 150.0;

    /* First pass: compute raw resistor network voltages for all 32 values.
       For each bit pattern, resistors with their bit set connect to VCC, while
       resistors with their bit clear connect to GND. Resistors in parallel
       combine as: Rtotal = (R1 * R2) / (R1 + R2).

       The output voltage is determined by the voltage divider:
       VOUT = VCC * (r_to_gnd / (r_to_vcc + r_to_gnd))

       When all bits are 1, r_to_gnd is infinite (open circuit), so VOUT = VCC
       (maximum brightness, normalized to 1.0). When all bits are 0, r_to_vcc
       is infinite, so VOUT = 0.
    */
    double v_raw[32];
    for (unsigned i = 0; i < (1 << 5); ++i) {
        double r_to_vcc = 0.0;
        double r_to_gnd = 0.0;

        for (int b = 0; b < 5; ++b) {
            double r = resistance[b];
            if (i & (1 << b)) {
                r_to_vcc =
                    (r_to_vcc == 0.0) ? r : (r_to_vcc * r) / (r_to_vcc + r);
            }
            else {
                r_to_gnd =
                    (r_to_gnd == 0.0) ? r : (r_to_gnd * r) / (r_to_gnd + r);
            }
        }

        if (r_to_vcc == 0.0)
            v_raw[i] = 0.0;
        else if (r_to_gnd == 0.0)
            v_raw[i] = 1.0;
        else
            v_raw[i] = r_to_gnd / (r_to_vcc + r_to_gnd);
    }

    /* Second pass: smooth the raw voltages using weighted neighbour averaging.
       The schematic resistor values do not produce perfectly linear steps,
       which results in visible banding in colour gradients. A weighted average
       with neighbouring values smooths the curve while retaining the overall
       characteristics of the resistor network. Neighbours are weighted more
       heavily than the current value for optimal smoothing.
    */
    double v_smooth[32];
    v_smooth[0] = v_raw[0];
    v_smooth[31] = v_raw[31];
    for (unsigned i = 1; i < 31; ++i) {
        v_smooth[i] =
            (v_raw[i - 1] * 1.6 + v_raw[i] + v_raw[i + 1] * 1.6) / 4.2;
    }

    /* Normalize the smoothed voltages to the 0.0-1.0 range. The endpoints are
       used as the minimum and maximum values for normalization.
    */
    double v_min = v_smooth[0];
    double v_max = v_smooth[31];

    /* Third pass: generate LUT entries using the smoothed base values with
       dark and shadow attenuation factors calculated from the resistor network.
    */
    for (unsigned i = 0; i < (1 << 5); ++i) {
        double r_to_vcc = 0.0;
        double r_to_gnd = 0.0;

        for (unsigned b = 0; b < 5; ++b) {
            double r = resistance[b];
            if (i & (1 << b)) {
                r_to_vcc =
                    (r_to_vcc == 0.0) ? r : (r_to_vcc * r) / (r_to_vcc + r);
            }
            else {
                r_to_gnd =
                    (r_to_gnd == 0.0) ? r : (r_to_gnd * r) / (r_to_gnd + r);
            }
        }

        // Scale the normalized voltage to 8-bit output range (0-255)
        double v_normalized = (v_smooth[i] - v_min) / (v_max - v_min);
        double base = v_normalized * 255.0;

        double factor_dark = 1.0;
        double factor_shad = 1.0;
        double factor_darkshad = 1.0;

        if (r_to_vcc > 0.0) {
            double v_normal =
                (r_to_gnd == 0.0) ? 1.0 : r_to_gnd / (r_to_vcc + r_to_gnd);

            /* The dark pulldown resistor is added in parallel with r_to_gnd,
               providing an additional path to ground and reducing VOUT.
            */
            double r_gnd_dark = (r_to_gnd == 0.0) ? pd_dark :
                (r_to_gnd * pd_dark) / (r_to_gnd + pd_dark);
            double v_dark = r_gnd_dark / (r_to_vcc + r_gnd_dark);

            /* The shadow pulldown works the same way as dark, but with a much
               lower resistance (150 ohms), causing a stronger darkening effect.
            */
            double r_gnd_shadow = (r_to_gnd == 0.0) ?
                pd_shadow : (r_to_gnd * pd_shadow) / (r_to_gnd + pd_shadow);
            double v_shadow = r_gnd_shadow / (r_to_vcc + r_gnd_shadow);

            /* When both are active, the two pulldown resistors are in parallel
               with each other and with r_to_gnd.
            */
            double combined = (pd_dark * pd_shadow) / (pd_dark + pd_shadow);
            double r_gnd_both = (r_to_gnd == 0.0) ?
                combined : (r_to_gnd * combined) / (r_to_gnd + combined);
            double v_both = r_gnd_both / (r_to_vcc + r_gnd_both);

            /* The ratio of darkened voltage to normal voltage gives us the
               factor by which the base colour value should be multiplied.
            */
            if (v_normal > 0.0) {
                factor_dark = v_dark / v_normal;
                factor_shad = v_shadow / v_normal;
                factor_darkshad = v_both / v_normal;
            }
        }

        /* The 6-bit LUT index has the 5-bit colour value in bits 5-1 and the
           dark bit in bit 0. When the dark bit is 1, the dark pulldown is
           active (darker output), otherwise we have normal brightness.
        */
        unsigned light = (i << 1) | 0;
        unsigned dark = (i << 1) | 1;

        lut_normal[light] = (uint8_t)(base + 0.5);
        lut_normal[dark] = (uint8_t)(base * factor_dark + 0.5);

        lut_shadow[light] = (uint8_t)(base * factor_shad + 0.5);
        lut_shadow[dark] = (uint8_t)(base * factor_darkshad + 0.5);
    }
}

static inline void geo_lspc_palconv(uint16_t addr, uint16_t data) {
    /* Colour Format
       =================================================
       |D0|R1|G1|B1|R5|R4|R3|R2|G5|G4|G3|G2|B5|B4|B3|B2|
       =================================================
       Colour values are 5 bits, accompanied by a global "dark" bit, which
       enables an 8200 ohm pulldown on each colour channel when set. For the
       "Raw" palette LUT, this bit is simply treated as the least significant
       bit for 6-bit R, G, and B values.

       An important note is that the "dark" bit is inverted, since in hardware
       this line is connected to a 74LS05 per colour channel, which inverts the
       signal -- this inversion is handled inside the LUT generators.

       Similarly, when REG_SHADOW is set, a 150 ohm pulldown is enabled on each
       colour channel. The REG_SHADOW values are stored in a separate LUT for
       simplicity.
    */
    unsigned r = (((data >> 6) & 0x3c) | ((data >> 13) & 0x02) |
        ((data >> 15) & 0x01));
    unsigned g = (((data >> 2) & 0x3c) | ((data >> 12) & 0x02) |
        ((data >> 15) & 0x01));
    unsigned b = (((data << 2) & 0x3c) | ((data >> 11) & 0x02) |
        ((data >> 15) & 0x01));

    const uint16_t c = (uint16_t)((lut_normal[b] >> 3) << 10 |
        (lut_normal[g] >> 3) << 5 | lut_normal[r] >> 3);   /* BGR555 */
    if (palette_normal[addr] != c) { // frank-neogeo: the lines drawn with it are not the same any more
        palette_normal[addr] = c;
        ++palver;
    }

    palette_shadow[addr] = (uint16_t)((lut_shadow[b] >> 3) << 10 |
        (lut_shadow[g] >> 3) << 5 | lut_shadow[r] >> 3);
}

// Set the pointer to the video buffer
void geo_lspc_set_buffer(uint32_t *ptr) {
    vbuf = ptr;
}

// Set the sprites-per-line limit
void geo_lspc_set_sprlimit(unsigned limit) {
    sprlimit = limit;
}

void geo_lspc_set_palette(unsigned p) {
    if (p) // Raw
        geo_lspc_palgen_raw();
    else // Resistor Network
        geo_lspc_palgen_resnet();

    // Set output palette entries to match newly selected palette
    for (unsigned i = 0; i < (SIZE_16K >> 1); ++i)
        geo_lspc_palconv(i, lspc.palram[i]);
}

/* frank-neogeo: a frame emulated and not drawn (the board's frameskip, set
   between frames): nothing that is drawn feeds back into the machine */
static unsigned frameskip;
void geo_lspc_set_frameskip(unsigned s) {
    frameskip = s;
}

void geo_lspc_set_skip_render(unsigned s) {
    skip_render = s;
}

// Handle behaviour related to the Neo Geo CD REG_DISBLSPR register
void geo_lspc_disblspr_wr(unsigned e) {
    reg_disblspr = e; // Writing non-zero disables sprite layer rendering
}

// Handle behaviour related to the Neo Geo CD REG_DISBLFIX register
void geo_lspc_disblfix_wr(unsigned e) {
    reg_disblfix = e; // Writing non-zero disables FIX layer rendering
}

// Handle behaviour related to the Neo Geo CD REG_ENVIDEO register
void geo_lspc_envideo_wr(unsigned e) {
    reg_envideo = e; // 0 = Disable, 1 = Enable
}

/* frank-neogeo: the sprites' graphics packed - each 128-byte tile as 16
   rows of 8 bytes, a row's 16 pixels left to right in nibbles from bit 0 -
   so a row is one 64-bit load (geo_lspc_sprcalc). The board's loader gives
   them packed (geo_lspc_set_cpack); without, they are packed here from the
   C ROM as Geolith has it (the .neo's interleaved bitplanes). */
static const uint8_t *cpack = NULL;

/* frank-neogeo: the sprites that can be on a line at all (their chain's
   height not 0), in order, with what geo_lspc_sprcalc's loop works out for
   each from SCB2-4 before it looks at the line: made again after a write
   there (spr_dirty), so a line looks at these only. */
typedef struct {
    uint16_t i, xpos, ypos;
    uint8_t sprsize, vshrink, hshrink;
} spr_t;
static spr_t spr_list[382];              // by sprite number
static uint16_t spr_key[382];             // each one's Y and height in the bands (+1; 0: none)
static unsigned spr_dirty = 1;
static unsigned spr_dmin = 1, spr_dmax = 381; // the sprites changed since it was made
/* and for each 16 lines (of the 512 the sprites' Y wraps in), which of the
   list can have a row on them: a line looks at those only */
#define SPR_WORDS 12
static uint32_t spr_band[32][SPR_WORDS];
static uint32_t spr_all[SPR_WORDS]; // those on every line (512 or more high)
static unsigned l0_plain; // L0's table 0xff is 0..255
#define L0C_N 8
static uint8_t l0c[L0C_N][256] __attribute__((aligned(4))); // L0's tables last used
static int l0c_tag[L0C_N] = {-1, -1, -1, -1, -1, -1, -1, -1};
static const uint8_t *l0c_src; // the L0 they are from

#ifdef GEO_ROWSTAT
unsigned long geo_sprmake;
#endif
/* a sprite's bands (by its number i): set or cleared for its Y and height */
static void spr_bands(unsigned i, unsigned key, int on) {
    const unsigned ypos = key >> 6, sprsize = key & 0x3f;
    const uint32_t bit = 1u << (i & 31);
    /* its rows: lines (0x200 - ypos) .. + sprsize * 16, wrapping at 512 */
    const unsigned len = sprsize << 4, first = (0x200 - ypos) & 0x1ff;
    if (len >= 0x200) {
        if (on) spr_all[i >> 5] |= bit; else spr_all[i >> 5] &= ~bit;
        return;
    }
    const unsigned nb = ((first + len - 1) >> 4) - (first >> 4) + 1;
    for (unsigned b = 0, at = first >> 4; b < nb; ++b, at = (at + 1) & 31) {
        if (on) spr_band[at][i >> 5] |= bit; else spr_band[at][i >> 5] &= ~bit;
    }
}

static void spr_make(void) {
#ifdef GEO_ROWSTAT
    geo_sprmake++;
#endif
    unsigned xpos = 0, ypos = 0, sprsize = 0, hshrink = 0x0f, vshrink = 0xff;
    if (spr_dmin > 1) { // the chain as it was before the first changed sprite
        const spr_t *p = &spr_list[spr_dmin - 1];
        xpos = p->xpos, ypos = p->ypos, sprsize = p->sprsize, vshrink = p->vshrink, hshrink = p->hshrink;
    }
    if (l0c_src != (romdata ? romdata->l0 : NULL)) { // another L0: looked at again
        l0c_src = romdata ? romdata->l0 : NULL;
        for (unsigned c = 0; c < L0C_N; ++c)
            l0c_tag[c] = -1;
        l0_plain = romdata && romdata->l0 && romdata->l0sz >= 0x10000;
        for (unsigned i = 0; i < 256 && l0_plain; ++i)
            l0_plain = romdata->l0[0xff00 + i] == i;
    }
    /* the list by sprite number; the bands changed only for the sprites whose
       Y or height did (a scroll moves X only) */
    for (unsigned i = spr_dmin; i < 382; ++i) {
        /* past the changed ones, the rest as before from the first not
           chained to the one before it */
        if (i > spr_dmax && !(lspc.vram[0x8200 + i] & 0x40))
            break;
        if (lspc.vram[0x8200 + i] & 0x40) {
            xpos += (hshrink + 1);
        }
        else {
            xpos = (lspc.vram[0x8400 + i] >> 7) & 0x1ff;
            ypos = (lspc.vram[0x8200 + i] >> 7) & 0x1ff;
            sprsize = lspc.vram[0x8200 + i] & 0x3f;
            vshrink = lspc.vram[0x8000 + i] & 0xff;
        }
        hshrink = (lspc.vram[0x8000 + i] >> 8) & 0x0f;
        const unsigned key = sprsize ? (ypos << 6 | sprsize) + 1 : 0;
        if (key != spr_key[i]) {
            if (spr_key[i]) spr_bands(i, spr_key[i] - 1, 0);
            if (key) spr_bands(i, key - 1, 1);
            spr_key[i] = (uint16_t)key;
        }
        spr_t *e = &spr_list[i]; // (every one: the chain state for the next make)
        e->i = i, e->xpos = xpos, e->ypos = ypos, e->sprsize = sprsize;
        e->vshrink = vshrink, e->hshrink = hshrink;
    }
    spr_dirty = 0;
    spr_dmin = 382, spr_dmax = 0;
}
static uint8_t *cpack_own = NULL;

void geo_lspc_set_cpack(const uint8_t *packed) {
    cpack = packed;
}

static const uint8_t *(*cpage)(uint32_t, uint32_t) = NULL;
static uint32_t sjob_serial; // a line's job's number (cpage)
#define CPAGE_TLB 32
typedef struct { uint32_t page, job; const uint8_t *base; } cpage_tlb_t;
static cpage_tlb_t cpage_tlb[CPAGE_TLB]; // this line's page lookups
void geo_lspc_set_cpage(const uint8_t *(*page)(uint32_t, uint32_t)) {
    cpage = page;
}

/* a byte's 8 bits, bit x into bit 4x */
static inline uint32_t cpack_spread(uint32_t b) {
    b = (b | (b << 12)) & 0x000f000fu;
    b = (b | (b << 6)) & 0x03030303u;
    return (b | (b << 3)) & 0x11111111u;
}

GEO_HOT void geo_lspc_cpack(uint8_t *dst, const uint8_t *c, size_t size) {
    /* a tile at a time through a copy: dst may be c (packed in place). A
       row's pixels 0-7 from the bytes at 0x40 + 4y, 8-15 from those at 4y;
       a pixel's bits from bytes +0, +2, +1, +3 */
    for (size_t t = 0; t + 128 <= size; t += 128) {
        uint8_t tile[128];
        memcpy(tile, c + t, 128);
        for (unsigned y = 0; y < 16; ++y) {
            const uint8_t *a = tile + 0x40 + (y << 2), *b = tile + (y << 2);
            const uint32_t lo = cpack_spread(a[0]) | cpack_spread(a[2]) << 1 |
                cpack_spread(a[1]) << 2 | cpack_spread(a[3]) << 3;
            const uint32_t hi = cpack_spread(b[0]) | cpack_spread(b[2]) << 1 |
                cpack_spread(b[1]) << 2 | cpack_spread(b[3]) << 3;
            const uint64_t row = (uint64_t)hi << 32 | lo;
            memcpy(dst + t + y * 8, &row, 8);
        }
    }
}

// Perform post-load operations for C ROM
void geo_lspc_postload(void) {
    crommask = geo_calc_mask(32, romdata->csz >> 7);
    if (!cpack && !cpage && !ngsys.cdmode && romdata->c) {
#ifdef GEO_CPACK_INPLACE
        /* the board: packed where they are (Geolith's own drawing, which
           reads them unpacked, is not used then) */
        geo_lspc_cpack(romdata->c, romdata->c, romdata->csz);
        cpack = romdata->c;
#else
        free(cpack_own);
        cpack_own = malloc(romdata->csz);
        if (cpack_own) {
            geo_lspc_cpack(cpack_own, romdata->c, romdata->csz);
            cpack = cpack_own;
        }
#endif
    }
}

/* VRAM Memory Map
   ==================================================================
   | Range           | Words | Zone  | Description                  |
   ==================================================================
   | 0x0000 - 0x6fff |   28K |       | SBC1                         |
   |-------------------------|       |------------------------------|
   | 0x7000 - 0x74ff |       | Lower | Fix map                      |
   |-----------------|    4K |       |------------------------------|
   | 0x7500 - 0x7fff |       |       | Extension                    |
   ------------------------------------------------------------------
   | 0x8000 - 0x81ff |   512 |       | SBC2                         |
   |-----------------|-------|       |------------------------------|
   | 0x8200 - 0x83ff |   512 |       | SBC3                         |
   |-----------------|-------|       |------------------------------|
   | 0x8400 - 0x85ff |   512 | Upper | SBC4                         |
   |-----------------|-------|       |------------------------------|
   | 0x8600 - 0x867f |   128 |       | Sprite list (even scanlines) |
   |-----------------|-------|       |------------------------------|
   | 0x8680 - 0x86ff |   128 |       | Sprite list (odd scanlines)  |
   ------------------------------------------------------------------
   | 0x8700 - 0x87ff |   256 | Unused                               |
   ------------------------------------------------------------------
*/

// Return the backdrop colour -- the last value in the active palette bank
static inline uint32_t geo_lspc_backdrop(void) {
    return palette[(lspc.palbank * SIZE_4K) + 4095];
}

// Draw a line of backdrop and pre-calculated sprite pixels
GEO_HOT static void geo_lspc_bdsprline(void) {
    uint32_t bdcol = geo_lspc_backdrop();
    uint16_t *ptr = lineptr;
    uint16_t *lb = linebuf[lbactive];
    const uint32_t *lb2 = (const uint32_t *)lb;

    /* two pixels at a time; most of a line is often the one or the other.
       frank-neogeo: the 304 columns shown (GEO_COL_FIRST..): a TV's border
       hides the 8 at each side, and the board's picture leaves them out */
    uint32_t *o = (uint32_t *)ptr;
    const uint32_t bd2 = (bdcol & 0xffff) | bdcol << 16;
    for (unsigned p = GEO_COL_FIRST; p < GEO_COL_END; p += 2) {
        const uint32_t v = lb2[p >> 1];
        if (!v) {
            o[p >> 1] = bd2;
            continue;
        }
        const unsigned a = v & 0xffff, b = v >> 16;
        o[p >> 1] = (a ? palette[a] : bdcol) | (uint32_t)(b ? palette[b] : bdcol) << 16;
    }
    memset(lb, 0, sizeof linebuf[0]);
}

// Read half of a a palette RAM entry from the active bank
uint8_t geo_lspc_palram_rd08(uint32_t addr) {
    uint16_t pval =
        lspc.palram[((addr >> 1) & 0x0fff) + (lspc.palbank * SIZE_4K)];
    return 0xff & (addr & 0x01 ? pval : pval >> 8);
}

// Read a palette RAM entry from the active bank
uint16_t geo_lspc_palram_rd16(uint32_t addr) {
    return lspc.palram[((addr >> 1) & 0x0fff) + (lspc.palbank * SIZE_4K)];
}

// Write half of a value to the active bank of palette RAM
void geo_lspc_palram_wr08(uint32_t addr, uint8_t data) {
    addr >>= 1; // The address should access 16-bit values rather than bytes

    if (addr & 0x01) {
        lspc.palram[(addr & 0x0fff) + (lspc.palbank * SIZE_4K)] &= 0xff00;
        lspc.palram[(addr & 0x0fff) + (lspc.palbank * SIZE_4K)] |= data;
    }
    else {
        lspc.palram[(addr & 0x0fff) + (lspc.palbank * SIZE_4K)] &= 0x00ff;
        lspc.palram[(addr & 0x0fff) + (lspc.palbank * SIZE_4K)] |= (data << 8);
    }

    unsigned idx = (addr & 0x0fff) + (lspc.palbank * SIZE_4K);
    geo_lspc_palconv(idx, lspc.palram[idx]);
}

// Write a value to the active bank of palette RAM
void geo_lspc_palram_wr16(uint32_t addr, uint16_t data) {
    addr >>= 1; // The address should access 16-bit values rather than bytes
    lspc.palram[(addr & 0x0fff) + (lspc.palbank * SIZE_4K)] = data;
    geo_lspc_palconv((addr & 0x0fff) + (lspc.palbank * SIZE_4K), data);
}

// Set the active palette bank
void geo_lspc_palram_bank(unsigned bank) {
    lspc.palbank = bank;
}

// Write the VRAM Address to work with
void geo_lspc_vramaddr_wr(uint16_t addr) {
    lspc.vramaddr = addr;
    lspc.vrambank = addr & 0x8000;
}

// Read from VRAM
uint16_t geo_lspc_vram_rd(void) {
    return lspc.vram[lspc.vramaddr];
}

// Write to VRAM
GEO_HOT void geo_lspc_vram_wr(uint16_t data) {
    // Writing beyond the boundary is not a winning endeavour
    if (lspc.vramaddr < 0x8800) {
        // frank-neogeo: the sprites' list made again when SCB2-4 change, from the first changed
        if (lspc.vramaddr >= 0x8000 && lspc.vramaddr < 0x8600 && lspc.vram[lspc.vramaddr] != data) {
            const unsigned i = lspc.vramaddr & 0x1ff;
            if (i >= 1 && i < 382) {
                if (i < spr_dmin) spr_dmin = i;
                if (i > spr_dmax) spr_dmax = i;
                spr_dirty = 1;
            }
        }
        lspc.vram[lspc.vramaddr] = data; // Perform the write
    }

    // Apply the modulo after the write, wrapping within the correct bank
    lspc.vramaddr = ((lspc.vramaddr + lspc.vrammod) & 0x7fff) | lspc.vrambank;
}

// Return REG_VRAMMOD as a 16-bit unsigned integer
uint16_t geo_lspc_vrammod_rd(void) {
    return lspc.vrammod;
}

// Write a value to REG_VRAMMOD as a 16-bit signed integer
void geo_lspc_vrammod_wr(int16_t mod) {
    lspc.vrammod = mod;
}

// Read REG_LSPCMODE
uint16_t geo_lspc_mode_rd(void) {
    /* Bits 7-15: Raster line counter (with offset of 0xf8)
       Bits 4-6:  000
       Bit 3:     0 = 60Hz, 1 = 50Hz
       Bits 0-2:  Auto animation counter
    */
    // FIXME - support 50Hz
    return ((lspc.scanline + 0xf8) << 7) | lspc.aa_counter;
}

// Write to REG_LSPCMODE
void geo_lspc_mode_wr(uint16_t data) {
    /* Bits 8-15: Auto animation speed
       Bits 5-7:  Timer interrupt mode
       Bit 4:     Timer interrupt enable
       Bit 3:     Disable auto animation
       Bits 0-2:  Unused
    */
    lspc.aa_reload = (data >> 8);
    lspc.aa_disable = data & 0x08;

    /* When the "Timer IRQ Reload at VBLANK" bit is freshly set during the
       VBLANK period, reload the counter immediately.
    */
    uint8_t prev_ctrl = ngsys.irq2_ctrl;
    ngsys.irq2_ctrl = data & 0xf0;

    if (!(prev_ctrl & IRQ_TIMER_RELOAD_VBLANK) &&
        (ngsys.irq2_ctrl & IRQ_TIMER_RELOAD_VBLANK) &&
        lspc.scanline >= LSPC_LINE_BORDER_BOTTOM) {
        ngsys.irq2_counter = ngsys.irq2_reload;
    }
}

// Write to REG_SHADOW
void geo_lspc_shadow_wr(unsigned s) {
    lspc.shadow = s;
    palette = s ? palette_shadow : palette_normal;
}

GEO_HOT static void sjob_finish(void);

void geo_lspc_init(void) {
    spr_dirty = 1, spr_dmin = 1, spr_dmax = 381; // frank-neogeo
    memset(spr_band, 0, sizeof spr_band); // the bands from nothing
    memset(spr_all, 0, sizeof spr_all);
    memset(spr_key, 0, sizeof spr_key);
    sjob_finish(); // frank-neogeo: none left fetching
    memset(lh, 0, sizeof lh); // and nothing known drawn
    memset(lsh, 0, sizeof lsh);
    sdefer[0] = sdefer[1] = 0;
    sh[0] = sh[1] = 0;
    lspc.palbank = 0;
    lspc.vramaddr = 0;
    lspc.vrammod = 0;
    lspc.aa_counter = 0;
    lspc.aa_disable = 0;
    lspc.aa_reload = 0;
    lspc.aa_timer = 0;
    lspc.scanline = 0;
    lspc.cyc = 0;

    // CD register copies
    reg_disblspr = 0;
    reg_disblfix = 0;
    reg_envideo = 0;

    geo_lspc_shadow_wr(0);

    romdata = geo_romdata_ptr();
}

// No Fix Layer Banking (Default)
GEO_HOT static void geo_lspc_fixline_default(void) {
    /* The "fix map" is located in VRAM from 0x7000 to 0x74ff. Each map entry
       is a 16-bit value, where the bottom 12 bits are the tile number and the
       top 4 bits are the palette number. This limits the fix layer to the
       first 16 palettes of whatever palette bank is active. Tiles are mapped
       from top to bottom, 40 columns of 32 rows.

       Map Entry
       =======================================================================
       | 15 | 14 | 13 | 12 | 11 | 10 | 9 | 8 | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
       -----------------------------------------------------------------------
       | Palette Number    | Tile Number                                     |
       -----------------------------------------------------------------------

       Fix Map
       =======================================================================
       | 0x7000 | 0x7020 | 0x7040 |   ........    | 0x74a0 | 0x74c0 | 0x74e0 |
       | 0x7001 | 0x7021 | 0x7041 |   ........    | 0x74a1 | 0x74c1 | 0x74e1 |
       |                              ........                               |
       | 0x701f | 0x703f | 0x705f |   ........    | 0x74bf | 0x74df | 0x74ff |
       -----------------------------------------------------------------------
    */
    unsigned line = lspc.scanline - LSPC_LINE_BORDER_TOP;

    /* frank-neogeo: as Geolith's loop drew it, a tile's row (4 bytes:
       0x10, 0x18, 0x00, 0x08, two pixels each, low nibble first) skipped
       when all transparent */
    const uint16_t *map = &lspc.vram[0x7000 + (line >> 3)];
    const uint16_t *pal0 = palette + (lspc.palbank * SIZE_4K);
    const uint8_t *fd = fixdata + ((line & 0x07) << 2);   /* packed: geo_lspc_fixpack */
    for (unsigned x = GEO_COL_FIRST / 8; x < GEO_COL_END / 8; ++x) {
        const unsigned entry = map[x << 5];
        uint32_t r4;
        memcpy(&r4, fd + ((entry & 0x0fff) << 5), 4);
        if (!r4)
            continue;
        const unsigned b0 = r4 & 0xff, b1 = (r4 >> 8) & 0xff, b2 = (r4 >> 16) & 0xff, b3 = r4 >> 24;
        const uint16_t *pal = pal0 + ((entry >> 8) & 0xf0);
        uint16_t *v = lineptr + (x << 3);
        if (b0 & 0x0f) v[0] = pal[b0 & 0x0f];
        if (b0 >> 4) v[1] = pal[b0 >> 4];
        if (b1 & 0x0f) v[2] = pal[b1 & 0x0f];
        if (b1 >> 4) v[3] = pal[b1 >> 4];
        if (b2 & 0x0f) v[4] = pal[b2 & 0x0f];
        if (b2 >> 4) v[5] = pal[b2 >> 4];
        if (b3 & 0x0f) v[6] = pal[b3 & 0x0f];
        if (b3 >> 4) v[7] = pal[b3 >> 4];
    }
}

// Per-Line Banking (Type 1)
static void geo_lspc_fixline_line(void) {
    /* Most everything is the same as the default fix layer drawing routine,
       with the exception of banking offsets which work for a minimum of two
       rows whenever switched. The documentation on this is less than ideal
       at the time this code was written, and the algorithm was shamelessly
       taken from MAME. This is an area where more reverse engineering would
       be beneficial, but it works well enough for the three games using it to
       run without issue.
    */
    unsigned line = lspc.scanline - LSPC_LINE_BORDER_TOP;
    unsigned trow = line >> 3; // Tile row

    unsigned offsets[34];
    unsigned bank = 0;
    unsigned k = 0;
    unsigned y = 0;
    while (y < 32) {
        /* A value of 0x0200 in the 0x7500-0x753f block indicates a bank switch
           should be done. A corresponding value in 0x7580-0x75bf containing
           all 1s in the upper 8 bits will determine the bank using the
           complement of the lowest 3 bits.
        */
        if (lspc.vram[0x7500 + k] == 0x0200 &&
            (lspc.vram[0x7580 + k] & 0xff00) == 0xff00) {
            // Choose one of 4 banks of 4096 tiles
            bank = (~lspc.vram[0x7580 + k] & 0x03) * SIZE_4K;
            offsets[y++] = bank;
        }
        offsets[y++] = bank;
        k += 2;
    }

    for (unsigned x = GEO_COL_FIRST / 8; x < GEO_COL_END / 8; ++x) { // frank-neogeo: the columns shown
        uint16_t entry = lspc.vram[0x7000 + trow + (x << 5)];
        unsigned poffset = ((entry >> 8) & 0xf0) + (lspc.palbank * SIZE_4K);
        unsigned tnum = (entry & 0x0fff) + offsets[(trow - 2) & 0x1f];
        uint8_t *tdata = &fixdata[tnum << 5];
        uint16_t *voffset =
            lineptr + (x << 3);
        unsigned row = line & 0x07;
        uint32_t pentry = 0;
        for (unsigned p = 0; p < 4; ++p) { // frank-neogeo: packed (geo_lspc_fixpack)
            pentry = tdata[(row << 2) + p] & 0x0f;
            if (pentry) voffset[p << 1] = palette[poffset + pentry];

            pentry = (tdata[(row << 2) + p] >> 4) & 0x0f;
            if (pentry) voffset[(p << 1) + 1] = palette[poffset + pentry];
        }
    }
}

// Per-Tile Banking (Type 2)
static void geo_lspc_fixline_tile(void) {
    unsigned line = lspc.scanline - LSPC_LINE_BORDER_TOP;
    unsigned trow = line >> 3; // Tile row

    for (unsigned x = GEO_COL_FIRST / 8; x < GEO_COL_END / 8; ++x) { // frank-neogeo: the columns shown
        uint16_t entry = lspc.vram[0x7000 + (line >> 3) + (x << 5)];
        unsigned poffset = ((entry >> 8) & 0xf0) + (lspc.palbank * SIZE_4K);

        /* The lower 12 bits of 16-bit words stored at 0x7500-0x75df are used
           to control the bank offset for 6 consecutive horizontal tiles -- 2
           bits each, complemented, select one of 4 banks of 4096 tiles. This
           algorithm is shamelessly taken from MAME.
        */
        unsigned offset =
            ~(lspc.vram[0x7500 + ((trow - 1) & 0x1f) + 32 * (x / 6)] >>
            (5 - (x % 6)) * 2) & 0x03;
        unsigned tnum = (entry & 0x0fff) + (offset * SIZE_4K);
        uint8_t *tdata = &fixdata[tnum << 5];

        // Offset into video buffer to draw the tile row into
        uint16_t *voffset =
            lineptr + (x << 3);

        // Row in the 8 pixel high tile
        unsigned row = line & 0x07;

        // If the palette entry is non-zero, output a colour
        uint32_t pentry = 0;
        for (unsigned p = 0; p < 4; ++p) { // frank-neogeo: packed (geo_lspc_fixpack)
            pentry = tdata[(row << 2) + p] & 0x0f;
            if (pentry) voffset[p << 1] = palette[poffset + pentry];

            pentry = (tdata[(row << 2) + p] >> 4) & 0x0f;
            if (pentry) voffset[(p << 1) + 1] = palette[poffset + pentry];
        }
    }
}

/* frank-neogeo: the fix tiles packed - a tile's row (pixels 0-7, two to a
   byte, at 0x10, 0x18, 0x00, 0x08 + row) as 4 bytes together, in that order,
   so that a row is one 32-bit load. In place, a tile at a time. */
void geo_lspc_fixpack(uint8_t *s, size_t size) {
    for (size_t t = 0; t + 32 <= size; t += 32) {
        uint8_t tile[32];
        memcpy(tile, s + t, 32);
        for (unsigned o = 0; o < 32; ++o)
            s[t + geo_lspc_fixpack_index(o)] = tile[o];
    }
}

// Set the active Fix ROM
void geo_lspc_set_fix(unsigned f) {
    switch (f) {
        default: case LSPC_FIX_BOARD: {
            fixdata = romdata->sfix;
            geo_lspc_fixline = &geo_lspc_fixline_default;
            break;
        }
        case LSPC_FIX_CART: {
            fixdata = romdata->s;
            geo_lspc_set_fix_banksw(fixbanksw);
            break;
        }
        case LSPC_FIX_CD: { // CD systems always use .FIX files from the CD
            fixdata = romdata->s;
            geo_lspc_fixline = &geo_lspc_fixline_default;
            break;
        }
    }
}

// Set the Fix Layer bank switching type
void geo_lspc_set_fix_banksw(unsigned f) {
    /* Type 0: None
       Type 1: Per-line banking
       Type 2: Per-tile banking
    */
    fixbanksw = f;

    switch (f) {
        default: {
            geo_lspc_fixline = &geo_lspc_fixline_default; break;
        }
        case FIX_BANKSW_LINE: {
            geo_lspc_fixline = &geo_lspc_fixline_line; break;
        }
        case FIX_BANKSW_TILE: {
            geo_lspc_fixline = &geo_lspc_fixline_tile; break;
        }
    }
}

static inline unsigned geo_lspc_tpix(unsigned tbase, unsigned x, unsigned y) {
    /* Sprite Tile Decoding
       Tiles are 8x8 with palette index values represented in a planar format,
       which spans 4 bytes per horizontal line. Each bit in a byte represents
       one component of a 4-bit palette entry:
       =================================
       | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 | Take the tile's base address in C ROM
       ================================= and shift right by the X offset in the
    v0 | 1 | 1 | 0 | 1 | 0 | 0 | 0 | 1 | tile to isolate the correct bit. Do
    v1 | 0 | 1 | 0 | 0 | 0 | 1 | 0 | 1 | this for 4 consecutive bytes, then
    v2 | 1 | 0 | 1 | 1 | 0 | 0 | 1 | 1 | shift and OR the bits together to
    v3 | 1 | 0 | 0 | 0 | 0 | 0 | 0 | 1 | create a 4-bit palette entry.
       ---------------------------------

       Bytes 0 and 1 come from odd numbered C ROMs, while bytes 2 and 3 come
       from even numbered C ROMs. Because the data from the C ROM pairs are
       interleaved every byte, the second byte is in the third position, and
       the third byte is in the second position.

       Notes: Since there are 4 bytes per row of pixels, multiply the tile's
              base address by 4 to select the specific row in the tile.
              The pixel data is stored right to left -- this means it is in
              reverse order from how it is displayed unless horizontal flip
              is enabled for the tile.
    */
    unsigned base = tbase + (y << 2);
    unsigned v0, v1, v2, v3;
    if (ngsys.cdmode) { // CD SPR DRAM: Non-interleaved byte order [1, 0, 3, 2]
        v0 = (romdata->c[base + 1]) >> (x);
        v1 = (romdata->c[base + 0]) >> (x);
        v2 = (romdata->c[base + 3]) >> (x);
        v3 = (romdata->c[base + 2]) >> (x);
    }
    else { // Cart C ROM: Interleaved odd/even byte order [0, 2, 1, 3]
        v0 = (romdata->c[base + 0]) >> (x);
        v1 = (romdata->c[base + 2]) >> (x);
        v2 = (romdata->c[base + 1]) >> (x);
        v3 = (romdata->c[base + 3]) >> (x);
    }
    return (v0 & 0x01) | (v1 & 0x01) << 1 | (v2 & 0x01) << 2 | (v3 & 0x01) << 3;
}

/* frank-neogeo: a line's sprite rows, fetched together and drawn into the
   line buffer at the next scanline event - before that buffer is shown, as
   with the line computed two lines ahead. The same pixels. (Fetched by DMA
   meanwhile, it starved the HDMI's DMA: see sjob_start.) */
typedef struct {
    uint16_t xpos, poffset;
    uint8_t hshrink, hflip;
} sjob_t;
#define SJOB_MAX 96
/* a job for each line buffer (the one being built, the one waiting to be
   drawn - when its sprites are as the last time the line was drawn, its rows
   are fetched only if the line has to be drawn after all: sdefer) */
static sjob_t sjobs[2][SJOB_MAX];
static uintptr_t saddrs[2][SJOB_MAX + 1];   /* the rows' addresses, then 0 */
static unsigned sns[2], sdefer[2];
static sjob_t *sjob;                         /* the job being built / fetched */
static uintptr_t *sjob_addr;
static uint64_t sjob_rows[SJOB_MAX];
static unsigned sjob_n, sjob_pending, sjob_slot;
static uint16_t *sjob_lb;

#ifdef PICO_ON_DEVICE
#include "hardware/regs/addressmap.h"
#define SJOB_ALIAS 0 // (the XIP's uncached window measured no faster)
#else
#define SJOB_ALIAS 0
#endif

#ifdef GEO_PAGETRACE
void geo_pagetrace(int kind, uint32_t offset);
#endif
/* the rows are fetched by whichever core gets to them first: core 1 between
   its video lines (geo_lspc_fetch_rows), core 0 the rest when it needs them
   (sjob_finish) - a load from the flash or the PSRAM stalls the core ~0.3 us,
   core 1's stalls are free. Claimed a few at a time. */
#define SJ_CHUNK 4u
/* a job's number in the high half of both: a claim (by compare-and-swap)
   and a count only ever for the job it was meant for */
static volatile uint32_t sj_word = 0xffff;   // job << 16 | the next row to claim
static volatile uint32_t sj_doneword;        // job << 16 | the rows fetched
static volatile uint32_t sj_cword;           // job << 16 | its drawing into the line buffer: 0 free, 1 taken, 2 done
static volatile unsigned sj_total;
static uint32_t sj_job;                      // core 0's: the open job's number << 16

GEO_HOT static unsigned sj_fetch(void) {   // a chunk claimed and fetched: how many rows
    uint32_t w = __atomic_load_n(&sj_word, __ATOMIC_ACQUIRE);
    unsigned k, n;
    do {
        n = __atomic_load_n(&sj_total, __ATOMIC_ACQUIRE);
        k = w & 0xffff;
        if (k >= n)
            return 0;
    } while (!__atomic_compare_exchange_n(&sj_word, &w, w + SJ_CHUNK, 1,
        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE));
    const unsigned e = k + SJ_CHUNK < n ? k + SJ_CHUNK : n;
    for (unsigned i = k; i < e; ++i)
        memcpy(&sjob_rows[i], (const void*)sjob_addr[i], 8);
    __atomic_fetch_add(&sj_doneword, e - k, __ATOMIC_RELEASE);   // the job cannot move on before
    return e - k;
}

GEO_HOT static void sjob_compose(const sjob_t *sjob, unsigned sjob_n, uint16_t *lb);

/* the other core: rows fetched, or, all of them fetched, the job drawn into
   its line buffer (that needs no palette, nothing of the 68000's) */
GEO_HOT int geo_lspc_fetch_rows(void) {
    if (sj_fetch())
        return 1;
    const uint32_t job = __atomic_load_n(&sj_word, __ATOMIC_ACQUIRE) & 0xffff0000u;
    uint32_t c = __atomic_load_n(&sj_cword, __ATOMIC_ACQUIRE);
    if (c != job)
        return 0;   // another job's, or taken
    const unsigned n = __atomic_load_n(&sj_total, __ATOMIC_ACQUIRE);
    if (__atomic_load_n(&sj_doneword, __ATOMIC_ACQUIRE) != (job | n))
        return 0;   // rows still being fetched (or the job set up meanwhile)
    if (!__atomic_compare_exchange_n(&sj_cword, &c, job | 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return 0;
    sjob_compose(sjob, n, sjob_lb);
    __atomic_store_n(&sj_cword, job | 2, __ATOMIC_RELEASE);
    return 1;
}

GEO_HOT static void sjob_start(void) {
    sjob_addr[sjob_n] = 0;
    sns[sjob_slot] = sjob_n;
#ifdef GEO_PAGETRACE
    for (unsigned k = 0; k < sjob_n; ++k)
        geo_pagetrace(0, (uint32_t)((const uint8_t*)sjob_addr[k] - cpack));
#endif
    const uint32_t job = ((sj_word >> 16) + 1) << 16;
    __atomic_store_n(&sj_word, job | 0xffff, __ATOMIC_RELEASE);   // closed while it is set up
    __atomic_store_n(&sj_total, sjob_n, __ATOMIC_RELEASE);
    __atomic_store_n(&sj_doneword, job, __ATOMIC_RELEASE);
    __atomic_store_n(&sj_cword, job, __ATOMIC_RELEASE);
    sj_job = job;
    __atomic_store_n(&sj_word, job, __ATOMIC_RELEASE);   // open: its rows and count first
    sjob_pending = 1;
}

/* a job's fetched rows into its line buffer */
GEO_HOT static void sjob_compose(const sjob_t *sjob, unsigned sjob_n, uint16_t *lb) {
    for (unsigned k = 0; k < sjob_n; ++k) {
        uint64_t row = sjob_rows[k];
        if (!row)
            continue;   /* all transparent: nothing to draw */
        const sjob_t *j = &sjob[k];
        const unsigned xpos = j->xpos, hshrink = j->hshrink, poffset = j->poffset;
        if (j->hflip) {    /* the nibbles in the other order */
            row = (row & 0x0f0f0f0f0f0f0f0fULL) << 4 | (row >> 4 & 0x0f0f0f0f0f0f0f0fULL);
            row = __builtin_bswap64(row);
        }
        if (hshrink == 0x0f) {
            if (xpos <= LSPC_WIDTH - 16) {   /* whole within the line */
                uint16_t *d = lb + xpos;
                /* no transparent pixel (no nibble 0): all 16 stored */
                if (!((row - 0x1111111111111111ULL) & ~row & 0x8888888888888888ULL)) {
                    const uint32_t lo = (uint32_t)row, hi = (uint32_t)(row >> 32);
                    d[0] = poffset | (lo & 15); d[1] = poffset | (lo >> 4 & 15);
                    d[2] = poffset | (lo >> 8 & 15); d[3] = poffset | (lo >> 12 & 15);
                    d[4] = poffset | (lo >> 16 & 15); d[5] = poffset | (lo >> 20 & 15);
                    d[6] = poffset | (lo >> 24 & 15); d[7] = poffset | (lo >> 28);
                    d[8] = poffset | (hi & 15); d[9] = poffset | (hi >> 4 & 15);
                    d[10] = poffset | (hi >> 8 & 15); d[11] = poffset | (hi >> 12 & 15);
                    d[12] = poffset | (hi >> 16 & 15); d[13] = poffset | (hi >> 20 & 15);
                    d[14] = poffset | (hi >> 24 & 15); d[15] = poffset | (hi >> 28);
                }
                else {   /* the opaque pixels only: a nibble's bits ORed into its bit 0 */
                    for (unsigned h = 0; h < 2; ++h) {
                        const uint32_t v = h ? (uint32_t)(row >> 32) : (uint32_t)row;
                        uint32_t nz = (v | v >> 1 | v >> 2 | v >> 3) & 0x11111111u;
                        uint16_t *dh = d + (h << 3);
                        while (nz) {
                            const unsigned b = (unsigned)__builtin_ctz(nz);
                            dh[b >> 2] = poffset | ((v >> b) & 15);
                            nz &= nz - 1;
                        }
                    }
                }
            }
            else {
                for (unsigned p = 0; p < 16; ++p, row >>= 4) {
                    const unsigned xc = (xpos + p) & 0x1ff;
                    if ((row & 0x0f) && xc < LSPC_WIDTH)
                        lb[xc] = poffset + (unsigned)(row & 0x0f);
                }
            }
        }
        else {
            /* the pixels the shrink keeps (hmask), the drawn ones next to each other */
            unsigned drawpos = 0;
            for (uint32_t m = hmask[hshrink]; m; m &= m - 1, ++drawpos) {
                const unsigned p = (unsigned)__builtin_ctz(m);
                const unsigned nib = (unsigned)(row >> (p << 2)) & 0x0f;
                const unsigned xc = (xpos + drawpos) & 0x1ff;
                if (nib && xc < LSPC_WIDTH)
                    lb[xc] = poffset + nib;
            }
        }
    }
}

GEO_HOT static void sjob_finish(void) {
    if (!sjob_pending)
        return;
    sjob_pending = 0;
    while (sj_fetch())
        ;
    while ((__atomic_load_n(&sj_doneword, __ATOMIC_ACQUIRE) & 0xffff) != sjob_n)
        ;   // core 1's last chunk
    uint32_t c = sj_job;
    if (__atomic_compare_exchange_n(&sj_cword, &c, sj_job | 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        sjob_compose(sjob, sjob_n, sjob_lb);
    else
        while (__atomic_load_n(&sj_cword, __ATOMIC_ACQUIRE) != (sj_job | 2))
            ;   // core 1 drawing it
}

/* a deferred job, needed after all: fetched (here) and drawn into its buffer */
GEO_HOT static void sjob_undefer(unsigned slot) {
    sdefer[slot] = 0;
    for (unsigned k = 0; k < sns[slot]; ++k)
        memcpy(&sjob_rows[k], (const void*)saddrs[slot][k], 8);
    sjob_compose(sjobs[slot], sns[slot], linebuf[slot]);
}

// Calculate a line of sprite data 2 lines in advance
GEO_HOT static void geo_lspc_sprcalc(void) {
    unsigned line = lspc.scanline - LSPC_LINE_BUFSTART;
    unsigned sprcount = 0; // Counter for sprite limit

    if (spr_dirty)
        spr_make();

    sjob_n = 0;
    sjob_slot = lbactive;
    sjob = sjobs[sjob_slot], sjob_addr = saddrs[sjob_slot];
    sdefer[sjob_slot] = 0;
    sjob_lb = linebuf[lbactive];
    ++sjob_serial;
    uint32_t hh = 0x811c9dc5u; // the line's sprites (sh)
    unsigned hexact = cpack || cpage;

    const uint32_t *band = spr_band[(line >> 4) & 31];
    for (unsigned w = 0; w < SPR_WORDS; ++w)
    for (uint32_t bits = band[w] | spr_all[w]; bits; ) {
        const unsigned k = (w << 5) + (unsigned)__builtin_ctz(bits);
        bits &= bits - 1;
        const spr_t *e = &spr_list[k];
        const unsigned i = e->i, xpos = e->xpos & 0x1ff, ypos = e->ypos, sprsize = e->sprsize;
        const unsigned vshrink = e->vshrink, hshrink = e->hshrink;

        // Sprite Row - vertical offset for the line of the sprite to be drawn
        unsigned srow = (line - (0x200 - ypos)) & 0x1ff;

        // If no rows of the sprite are on this line, this iteration is done
        if (srow >= (sprsize << 4))
            continue;

        // The LSPC hardware has a 96 sprite hard limit
        if (sprcount++ == sprlimit)
            goto done;

        /* frank-neogeo: at most 16 pixels from xpos, wrapping at 512: none
           of them on the line - counted (above), but nothing to fetch */
        if (xpos >= LSPC_WIDTH && xpos <= 0x200 - 16)
            continue;

        /* L0 ROM is a 64K ROM chip containing vertical shrinking values. The
           data is made up of 256 tables of 256 bytes. The vshrink value from
           SBC2 selects the table. For the first 256 lines (top half of a full
           sprite), the index in the table is the line number of the sprite
           currently being drawn (sprite row). For the last 256 lines (bottom
           half of a full sprite), the index in the table is complemented.
           For the first half, the upper nybble of the value contains the index
           in the tilemap (0-15), with the lower nybble being the line number
           of the tile. For the second half, the upper nybble is the index with
           a XOR 0x1f applied (16-31, meaning the 8th bit is always set), with
           the lower nybble being the line number in the tile with a XOR 0xf
           applied.
        */
        unsigned invert = srow > 0xff;

        // Zoom Row - used to calculate which line to draw with vshrink
        unsigned zrow = srow & 0xff;

        if (invert)
            zrow ^= 0xff;

        /* Handle the special case of sprite size 33 -- loop borders when
           shrinking. This is rarely relevant in real world cases, but one case
           is the field in Tecmo World Soccer '96. The "Sprite experimenter"
           test may also be used.
        */
        if (sprsize == 33) {
            if (zrow >= ((vshrink + 1) << 1)) // frank-neogeo: divided only when needed
                zrow = zrow % ((vshrink + 1) << 1);

            if (zrow > vshrink) {
                zrow = ((vshrink + 1) << 1) - 1 - zrow;
                invert ^= 1;
            }
        }

        /* frank-neogeo: the last table (no shrink) is 0..255 (checked when
           the list is made): not read for the most of the sprites */
        if (vshrink == 0xff && l0_plain)
            srow = zrow;
        else {
            /* frank-neogeo: L0 (in PSRAM) a table at a time into SRAM */
            const unsigned c = vshrink & (L0C_N - 1);
            if (l0c_tag[c] != vshrink) {
                memcpy(l0c[c], romdata->l0 + (vshrink << 8), 256);
                l0c_tag[c] = vshrink;
            }
            srow = l0c[c][zrow];
        }

        if (invert)
            srow ^= 0x1ff;

        /* Each sprite has a 64-word table, where each pair of values
           correspond to a tile in the sprite, top to bottom. Even 16-bit words
           contain tile number LSBs, while odd 16-bit words contain palette,
           tile number MSBs, auto-animation bits, and the vertical and
           horizontal flip bits.

           Sprite tiles are 16 pixels high, with a maximum height of 32 tiles,
           for a total of 512 pixels. Dividing the sprite row by 8 will
           determine which word pair to use, and masking off the lowest bit
           will give the offset to the even word. Adding 1 to this gives the
           odd word. The max value is 62, so use 0x3e as the mask.
        */

        // Offset to the even word of this tile's map entry
        unsigned tmapoffset = (i << 6) + ((srow >> 3) & 0x3e);

        unsigned tnum = (lspc.vram[tmapoffset] |
            ((lspc.vram[tmapoffset + 1] & 0x00f0) << 12)) & crommask;

        // Horizontal and Vertical flip
        unsigned hflip = lspc.vram[tmapoffset + 1] & 0x01;
        unsigned vflip = lspc.vram[tmapoffset + 1] & 0x02;

        // Auto-animation bits
        unsigned aabits = (lspc.vram[tmapoffset + 1] & 0x0c) >> 2;

        // Palette offset -- 0th entry of nth palette
        unsigned poffset = ((lspc.vram[tmapoffset + 1] >> 4) & 0x0ff0) +
            (lspc.palbank * SIZE_4K);

        /* Auto-animation
           ===================================================
           | Bit 3 | Bit 2 | Effect                          |
           ===================================================
           |     0 |     0 | No auto-animation for this tile |
           |     0 |     1 | Auto-animation over 4 tiles     |
           |     1 |     0 | Auto-animation over 8 tiles     |
           |     1 |     1 | Auto-animation over 8 tiles     |
           ---------------------------------------------------
           When Bit 3 is set, auto-animation happens over 8 tiles, regardless
           of Bit 2. Bit 2 activates auto-animation over 4 tiles when it is the
           only one set. The auto-animation counter values replace the bottom 2
           or 3 bits of the tile number.
        */
        if (!lspc.aa_disable) {
            switch (aabits) {
                case 1: {
                    tnum &= ~0x03;
                    tnum |= lspc.aa_counter & 0x03;
                    break;
                }
                case 2: case 3: {
                    tnum &= ~0x07;
                    tnum |= lspc.aa_counter & 0x07;
                    break;
                }
                default: {
                    break;
                }
            }
        }

        /* Tiles are 128 bytes: 16 * 16 pixels * 4 bits per pixel = 1024 bits
           Multiply the tile number by 128 to get the offset of the tile in
           C ROM.
        */
        unsigned toffset = tnum << 7;
        while (toffset >= romdata->csz) // frank-neogeo: the modulo by subtraction (the mask is < 2x)
            toffset -= romdata->csz;

        // Y value in the sprite tile to be drawn, flipped if necessary
        unsigned y = vflip ? (0x0f - (srow & 0x0f)) : (srow & 0x0f);

        if (cpack || cpage) {
            /* frank-neogeo: the row's 16 pixels (8 bytes) fetched for all of
               the line's sprites at once (sjob_start), drawn into the line
               buffer before it is shown (sjob_finish) */
            const uint8_t *src;
            if (cpage) {
                /* the pages this line has looked up already (pinned for it) */
                const uint32_t pg = toffset >> GEO_CPAGE_SHIFT;
                cpage_tlb_t *t = &cpage_tlb[pg & (CPAGE_TLB - 1)];
                if (t->page != pg || t->job != sjob_serial) {
                    t->page = pg, t->job = sjob_serial;
                    t->base = cpage(pg, sjob_serial);
                }
                src = t->base + (toffset & ((1u << GEO_CPAGE_SHIFT) - 1));
            }
            else
                src = cpack + toffset;
            sjob_addr[sjob_n] = (uintptr_t)(src + (y << 3)) + SJOB_ALIAS;
            sjob_t *j = &sjob[sjob_n++];
            j->xpos = (uint16_t)xpos, j->poffset = (uint16_t)poffset;
            j->hshrink = (uint8_t)hshrink, j->hflip = (uint8_t)hflip;
            hh = hmix(hmix(hh, toffset + (y << 3)), xpos | poffset << 9 | hshrink << 22 | hflip << 26);
            continue;
        }

        unsigned pentry = 0; // Palette entry

        /* If hflip is enabled, the horizontal order of the tiles is reversed,
           as are the pixels in each tile. To make this work in a single loop,
           some magic was done using XOR to either enable or disable a 64 byte
           tile address offset in the middle of the loop, and to invert the
           order in which pixels are drawn.
        */
        unsigned ftile = hflip ? 0x00 : 0x08; // Reverse tile address
        unsigned fpix = hflip ? 0x07 : 0x00; // Reverse pixel drawing order

        // Draw position must be separate from loop iterator due to hshrink
        unsigned drawpos = 0;

        // X coordinates in the line buffer
        unsigned xcoord = 0;

        for (unsigned p = 0; p < 16; ++p) {
            if (lut_hshrink[hshrink][p]) {
                pentry = geo_lspc_tpix(toffset + (((0x08 & p) ^ ftile) << 3),
                    (p & 0x07) ^ fpix, y);

                xcoord = (xpos + drawpos) & 0x1ff;
                if (pentry && (xcoord < LSPC_WIDTH))
                    linebuf[lbactive][xcoord] = poffset + pentry;

                ++drawpos; // Increment for coloured and transparent pixels
            }
        }
    }

done:
    sh[lbactive] = hexact ? (hmix(hh, sjob_n) | 1u) : 0;
    if (sjob_n) {
        const unsigned target = lspc.scanline + 2; // the line it is drawn on
        if (sh[lbactive] && target < 264 && sh[lbactive] == lsh[target]) {
            sjob_addr[sjob_n] = 0;
            sns[sjob_slot] = sjob_n;
            sdefer[sjob_slot] = 1; // likely not drawn: fetched only if it is
        }
        else
            sjob_start();
    }
    // Flip the active line buffer once this one has been filled with new data
    lbactive ^= 1;
}

static inline void geo_lspc_aa(void) {
    /* An internal 8-bit timer is ticked down each frame. When it underflows,
       two things happen:
       - The timer is reloaded with the 8 highest bits of REG_LSPCMODE
       - An internal 3-bit animation counter is incremented
    */
    if (--lspc.aa_timer == 0xff) {
        lspc.aa_counter = (lspc.aa_counter + 1) & 0x07;
        lspc.aa_timer = lspc.aa_reload;
    }
}

/* all that goes into the line being drawn (0: not known, to be drawn) */
GEO_HOT static uint32_t line_hash(void) {
#ifdef GEO_NO_LINESKIP
    return 0;
#endif
    uint32_t h = sh[lbactive];
    if (!h)
        return 0;
    h = hmix(h, palver);
    h = hmix(h, lspc.palbank | (palette == palette_shadow) << 4 | reg_disblfix << 5);
    if (!reg_disblfix) {
        if (geo_lspc_fixline != geo_lspc_fixline_default)
            return 0;
        const unsigned line = lspc.scanline - LSPC_LINE_BORDER_TOP;
        h = hmix(h, (uint32_t)(uintptr_t)fixdata ^ fixver << 20 ^ (line & 7) << 28);
        const uint16_t *map = &lspc.vram[0x7000 + (line >> 3)];
        for (unsigned x = GEO_COL_FIRST / 8; x < GEO_COL_END / 8; x += 2)
            h = hmix(h, map[x << 5] | (uint32_t)map[(x + 1) << 5] << 16);
    }
    return h | 1u;
}

GEO_HOT static void geo_lspc_scanline(void) {
    if (ngsys.cdmode && (!reg_envideo || skip_render))
        return;

    sjob_finish(); // frank-neogeo: the last line's sprite rows drawn
    if (frameskip)
        return;

    if (lspc.scanline >= LSPC_LINE_BORDER_TOP &&
        lspc.scanline < LSPC_LINE_BORDER_BOTTOM) {
        lineptr = geo_line_ptr(lspc.scanline);
        const uint32_t h = line_hash();
        if (h && h == lh[lspc.scanline]) {   // as drawn last time: its row holds it
            sdefer[lbactive] = 0; // its rows never needed
            memset(linebuf[lbactive], 0, sizeof linebuf[0]);
            lsh[lspc.scanline] = sh[lbactive];
            sh[lbactive] = SH_EMPTY;
            ++geo_lines_same;
            if (!reg_disblspr)
                geo_lspc_sprcalc();
            return;
        }
        lh[lspc.scanline] = h;
        lsh[lspc.scanline] = sh[lbactive];
        ++geo_lines_drawn;
        if (sdefer[lbactive])
            sjob_undefer(lbactive);
        geo_lspc_bdsprline();
        sh[lbactive] = SH_EMPTY;
        if (!reg_disblspr)
            geo_lspc_sprcalc();
        if (!reg_disblfix)
            geo_lspc_fixline();
    }
    else if (lspc.scanline == LSPC_LINE_BUFSTART ||
        lspc.scanline == LSPC_LINE_BUFSTART + 1) {
        if (!reg_disblspr)
            geo_lspc_sprcalc();
    }
}

/* frank-neogeo: the 68000 cycles from now to the next point in the line at
 * which geo_lspc_run() acts (29, 573, 712: an instruction that ends past it),
 * for the event-driven run (geo.c) */
GEO_HOT unsigned geo_lspc_next_event(void) {
    static const unsigned pts[3] = {29, 573, 712};
    const unsigned c = lspc.cyc;
    for (int i = 0; i < 3; i++)
        if (c <= pts[i]) return pts[i] - c + 1;
    return M68K_CYC_PER_LINE - c + pts[0] + 1;
}

GEO_HOT void geo_lspc_run(unsigned cycs) {
    /* Timing of events which occur during a scanline is not perfect.
       Documentation on the fine details is rather old, and more modern
       materials do not go into full depth about the exact timing of each
       event -- for instance, when the scanline counter increments. There may
       also be missing details about how interrupts are timed, including
       unknown caveats. More research will be required to make everything
       perfect, but the framework for true cycle accuracy in the future is in
       place.
    */
    while (cycs) {
        /* Normally, this loop runs only once. In the case that the cycle per
           scanline barrier is crossed, it runs enough cycles to finish the
           scanline in the first iteration, and then runs the rest in a second
           iteration.
        */
        unsigned start = lspc.cyc;
        unsigned cycsleft = M68K_CYC_PER_LINE - start; // Cycles left for line
        unsigned runcycs = cycs < cycsleft ? cycs : cycsleft;
        unsigned end = start + runcycs;

        if ((start <= 29) && (end > 29)) {
            if (lspc.scanline == LSPC_LINE_BORDER_TOP)
                geo_lspc_aa();
            else if (lspc.scanline == LSPC_LINE_BORDER_BOTTOM + 1) {
                if (ngsys.cdmode && !geo_cd_vbl_enabled()) // Latch VBL
                    geo_cd_set_vbl_pending();
                else
                    geo_m68k_interrupt(irq_vbl_level);
            }
        }

        if ((start <= 573) && (end > 573)) {
            // Arbitrary placement until cycle accuracy is achieved
            geo_lspc_scanline();

            if (lspc.scanline == LSPC_LINE_BORDER_BOTTOM) {
                if (ngsys.irq2_ctrl & IRQ_TIMER_RELOAD_VBLANK)
                    ngsys.irq2_counter = ngsys.irq2_reload;
            }
        }

        if ((start <= 712) && (end > 712)) { // This is an educated guess
            lspc.scanline = (lspc.scanline + 1) % LSPC_SCANLINES;
        }

        lspc.cyc = end;
        cycs -= runcycs;

        lspc.cyc %= M68K_CYC_PER_LINE;
    }
}

void geo_lspc_state_load(uint8_t *st) {
    spr_dirty = 1, spr_dmin = 1, spr_dmax = 381; // frank-neogeo
    geo_serial_popblk((uint8_t*)lspc.vram, st, SIZE_64K + SIZE_4K);
    geo_serial_popblk((uint8_t*)lspc.palram, st, SIZE_16K);
    lspc.palbank = geo_serial_pop8(st);
    lspc.vramaddr = geo_serial_pop16(st);
    lspc.vrambank = geo_serial_pop16(st);
    lspc.vrammod = geo_serial_pop16(st);
    lspc.aa_counter = geo_serial_pop8(st);
    lspc.aa_disable = geo_serial_pop8(st);
    lspc.aa_reload = geo_serial_pop8(st);
    lspc.aa_timer = geo_serial_pop8(st);
    lspc.shadow = geo_serial_pop8(st);
    lspc.scanline = geo_serial_pop32(st);
    lspc.cyc = geo_serial_pop32(st);

    // Restore the output palette
    for (unsigned i = 0; i < (SIZE_16K >> 1); ++i)
        geo_lspc_palconv(i, lspc.palram[i]);
}

void geo_lspc_state_save(uint8_t *st) {
    geo_serial_pushblk(st, (uint8_t*)lspc.vram, SIZE_64K + SIZE_4K);
    geo_serial_pushblk(st, (uint8_t*)lspc.palram, SIZE_16K);
    geo_serial_push8(st, lspc.palbank);
    geo_serial_push16(st, lspc.vramaddr);
    geo_serial_push16(st, lspc.vrambank);
    geo_serial_push16(st, lspc.vrammod);
    geo_serial_push8(st, lspc.aa_counter);
    geo_serial_push8(st, lspc.aa_disable);
    geo_serial_push8(st, lspc.aa_reload);
    geo_serial_push8(st, lspc.aa_timer);
    geo_serial_push8(st, lspc.shadow);
    geo_serial_push32(st, lspc.scanline);
    geo_serial_push32(st, lspc.cyc);
}

// Return a pointer to Video RAM
const void* geo_lspc_vram_ptr(void) {
    return lspc.vram;
}

// Return a pointer to Palette RAM
const void* geo_lspc_palram_ptr(void) {
    return lspc.palram;
}
