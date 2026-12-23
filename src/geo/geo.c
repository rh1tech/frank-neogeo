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

#include <stdint.h>
#include <stdlib.h>

#include <miniz.h>

#include "geo.h"
#include "geo_cd.h"
#include "geo_lspc.h"
#include "geo_m68k.h"
#include "geo_memcard.h"
#include "geo_mixer.h"
#include "geo_rtc.h"
#include "geo_serial.h"
#include "geo_vfs.h"
#include "geo_ymfm.h"
#include "geo_z80.h"
#ifdef GEO_TRACE2
#include <stdio.h>
int geo_trace2_on; unsigned long geo_trace2_cyc;
void geo_trace2(unsigned pc, unsigned long c) { fprintf(stderr, "t2 %06x %lu\n", pc, c); }
#endif
#include "m68k.h"   /* frank-neogeo: m68k_cycles_run (the event-driven run) */

#define DIV_M68K 2
#define DIV_Z80 6
#define DIV_YM2610 72 // 72 for medium fidelity, 8 for high

#define MCYC_PER_LINE 1536
#define MCYC_PER_FRAME (MCYC_PER_LINE * 264) // 405504
#define WATCHDOG_MCYCS 3244030

#define SIZE_STATE_CART 485305
#define SIZE_STATE_DISC 7835627

// Log callback
void (*geo_log)(int, const char *, ...);

// Input poll callbacks
unsigned (*geo_input_cb[NUMINPUTS_NG])(unsigned);
unsigned (*geo_input_sys_cb[NUMINPUTS_SYS])(void);

// Neo Geo System
#ifdef PICO_ON_DEVICE
/* frank-neogeo: 206 KB, nearly all of it the MVS's backup RAM and the RAM a
   few cartridges carry: PSRAM (the few fields read often stay in its cache) */
__attribute__((section(".psram_bss")))
#endif
ngsys_t ngsys;

// ROM data
static romdata_t romdata;

static uint8_t *state = NULL;
static size_t state_sz = 0;
static uint32_t state_version = ('G' << 24) | ('E' << 16) | ('O' << 8) | 0x03;

// Cycle counters
static uint32_t mcycs = 0;
static uint32_t zcycs = 0;
static uint32_t ymcycs = 0;
static uint32_t ymsamps = 0;

static unsigned icycs = 0;

// Remove the 68K Clock Divider
unsigned oc = 0;
unsigned irq2_fragmask = 0x01;

// IRQ Levels
unsigned irq_vbl_level = IRQ_VBLANK;
unsigned irq_timer_level = IRQ_TIMER;

// Watchdog Cycles
static uint32_t watchdog_cycs = WATCHDOG_MCYCS;
static uint8_t watchdog_enabled = 0;

// Set the log callback
void geo_log_set_callback(void (*cb)(int, const char *, ...)) {
    geo_log = cb;
}

// Set the Input Callbacks to allow the emulator to strobe the input state
void geo_input_set_callback(unsigned port, unsigned (*cb)(unsigned)) {
    geo_input_cb[port] = cb;
}

// Set the Status A/B and System Type Register Callbacks
void geo_input_sys_set_callback(unsigned port, unsigned (*cb)(void)) {
    geo_input_sys_cb[port] = cb;
}

// Set the region of the system to be emulated
void geo_set_region(int r) {
    ngsys.region = r;
}

// Get the region of the system currently being emulated
int geo_get_region(void) {
    return ngsys.region;
}

// Set the system to be emulated
void geo_set_system(int s) {
    ngsys.sys = s;
    ngsys.cdmode = s >= SYSTEM_CDF;
}

// Get the system currently being emulated
int geo_get_system(void) {
    return ngsys.sys;
}

// Set the 68K Clock Divider on or off
void geo_set_div68k(int d) {
    oc = !d;
    irq2_fragmask = oc ? 0x03 : 0x01;
}

// Set the ADPCM Wrap behaviour on or off
void geo_set_adpcm_wrap(int w) {
    geo_ymfm_adpcm_wrap(w);
}

// Set a positive or negative tolerance adjustment to the watchdog counter
void geo_set_watchdog_tolerance(int t) {
    watchdog_cycs += t;
}

romdata_t* geo_romdata_ptr(void) {
    return &romdata;
}

// Calculate a mask for an arbitrarily sized memory block
uint32_t geo_calc_mask(unsigned nbits, unsigned val) {
    /* Masks over blocks of memory with a size which is not a power of two need
       every bit below the most significant set bit to also be set. Loop
       through the value from left to right to find the first bit set, then
       subtract 1 from the next highest power of two to get a mask which covers
       all possible values in the space being addressed.

       Example: If there are 5 addressable banks, banks 0-4 must be
                addressable. In this case, the mask must be 0b0111 or 0x7 for
                all banks to be covered when a value is masked with AND.
    */
    if (val)
        val -= 1;

    for (unsigned i = 1 << (nbits - 1); i != 0; i >>= 1) {
        if (i & val)
            return (i << 1) - 1;
    }
    return 0;
}

static int geo_bios_load(mz_zip_archive *zip_archive) {
    const char *biosrom;

    switch (ngsys.sys) {
        default: case SYSTEM_AES: {
            biosrom = geo_get_region() == REGION_JP ?
                "neo-po.bin" : "neo-epo.bin";
            break;
        }
        case SYSTEM_MVS: {
            switch (geo_get_region()) {
                default: case REGION_US: // Winners don't use drugs
                    biosrom = "sp-u2.sp1";
                    break;
                case REGION_JP:
                    biosrom = "japan-j3.bin";
                    break;
                case REGION_AS:
                    biosrom = "sp-45.sp1";
                    break;
                case REGION_EU:
                    biosrom = "sp-s2.sp1";
                    break;
            }
            break;
        }
        case SYSTEM_UNI: {
            biosrom = "uni-bios_4_0.rom";
            break;
        }
        case SYSTEM_CDF: {
            biosrom = "front-sp1.bin"; // Front Loader
            break;
        }
        case SYSTEM_CDT: {
            biosrom = "top-sp1.bin"; // Top Loader
            break;
        }
        case SYSTEM_CDZ: {
            biosrom = "neocd.bin";
            break;
        }
        case SYSTEM_CDU: {
            biosrom = "uni-bioscd33.rom";
            break;
        }
    }

    geo_log(GEO_LOG_DBG, "Loading %s\n", biosrom);
    romdata.b = mz_zip_reader_extract_file_to_heap(zip_archive, biosrom,
        &(romdata.bsz), 0);

    if (romdata.b == NULL) {
        mz_zip_reader_end(zip_archive);
        geo_bios_unload();
        geo_log(GEO_LOG_ERR,
            "Failed to load %s from BIOS archive!\n", biosrom);
        return 0;
    }

    // Load L0 ROM
    romdata.l0 = mz_zip_reader_extract_file_to_heap(zip_archive,
        "000-lo.lo", &(romdata.l0sz), 0);
    if (romdata.l0 == NULL &&
        (ngsys.sys != SYSTEM_CDF && ngsys.sys != SYSTEM_CDT)) {
        mz_zip_reader_end(zip_archive);
        geo_bios_unload();
        geo_log(GEO_LOG_ERR, "Failed to load 000-lo.lo from BIOS archive!\n");
        return 0;
    }

    if (ngsys.sys == SYSTEM_MVS || ngsys.sys == SYSTEM_UNI) {
        // SFIX
        romdata.sfix = mz_zip_reader_extract_file_to_heap(zip_archive,
            "sfix.sfix", &(romdata.sfixsz), 0);
        if (romdata.sfix == NULL) {
            mz_zip_reader_end(zip_archive);
            geo_bios_unload();
            geo_log(GEO_LOG_ERR,
                "Failed to load sfix.sfix from BIOS archive!\n");
            return 0;
        }
        geo_lspc_fixpack(romdata.sfix, romdata.sfixsz); // frank-neogeo

        // SM1
        romdata.sm = mz_zip_reader_extract_file_to_heap(zip_archive,
            "sm1.sm1", &(romdata.smsz), 0);
        if (romdata.sm == NULL) {
            mz_zip_reader_end(zip_archive);
            geo_bios_unload();
            geo_log(GEO_LOG_ERR,
                "Failed to load sm1.sm1 from BIOS archive!\n");
            return 0;
        }
    }

    mz_zip_reader_end(zip_archive);
    return 1;
}

static int geo_bios_load_aux(mz_zip_archive *zip_archive) {
    if (ngsys.sys == SYSTEM_CDF || ngsys.sys == SYSTEM_CDT) {
        // Load L0 ROM, not included in neocd.zip, but in neocdz.zip
        romdata.l0 = mz_zip_reader_extract_file_to_heap(zip_archive,
            "000-lo.lo", &(romdata.l0sz), 0);
        if (romdata.l0 == NULL) {
            mz_zip_reader_end(zip_archive);
            geo_bios_unload();
            geo_log(GEO_LOG_ERR,
                "Failed to load 000-lo.lo from BIOS archive!\n");
            return 0;
        }
    }
    else { // Irritating Maze
        if (romdata.b)
            free(romdata.b);
        romdata.b = mz_zip_reader_extract_file_to_heap(zip_archive,
            "236-bios.sp1", &(romdata.bsz), 0);
        if (romdata.b == NULL) {
        mz_zip_reader_end(zip_archive);
            geo_bios_unload();
            geo_log(GEO_LOG_ERR,
                "Failed to load 236-bios.sp1 from BIOS archive!\n");
            return 0;
        }
        geo_m68k_bios_bswap();
    }

    mz_zip_reader_end(zip_archive);
    return 1;
}

// Load a zipped collection of System ROM data from a memory buffer
int geo_bios_load_mem(void *data, size_t size) {
    mz_zip_archive zip_archive;
    memset(&zip_archive, 0, sizeof(zip_archive));

    // Make sure it's actually a zip file
    if (!mz_zip_reader_init_mem(&zip_archive, data, size, 0))
        return 0;
    return geo_bios_load(&zip_archive);
}

int geo_bios_load_mem_aux(void *data, size_t size) {
    mz_zip_archive zip_archive;
    memset(&zip_archive, 0, sizeof(zip_archive));

    // Make sure it's actually a zip file
    if (!mz_zip_reader_init_mem(&zip_archive, data, size, 0))
        return 0;
    return geo_bios_load_aux(&zip_archive);
}

/* Load a zipped collection of System ROM data from a file. The archive is
   read through the VFS layer and handed to the in-memory loader, so miniz
   never touches the filesystem itself.
*/
int geo_bios_load_file(const char *biospath) {
    size_t sz = 0;
    void *data = geo_vfs_read_file(biospath, &sz);
    if (!data)
        return 0;

    int ret = geo_bios_load_mem(data, sz);
    free(data);

    return ret;
}

// Load a zipped collection of Auxiliary System ROM data from a file
int geo_bios_load_file_aux(const char *biospath) {
    size_t sz = 0;
    void *data = geo_vfs_read_file(biospath, &sz);
    if (!data)
        return 0;

    int ret = geo_bios_load_mem_aux(data, sz);
    free(data);

    return ret;
}

void geo_bios_unload(void) {
    if (romdata.b)
        free(romdata.b);
    romdata.b = NULL;
    romdata.bsz = 0;

    if (romdata.l0)
        free(romdata.l0);
    romdata.l0 = NULL;
    romdata.l0sz = 0;

    if (romdata.sfix)
        free(romdata.sfix);
    romdata.sfix = NULL;
    romdata.sfixsz = 0;

    if (romdata.sm)
        free(romdata.sm);
    romdata.sm = NULL;
    romdata.smsz = 0;
}

// Load NVRAM, Cartridge RAM, or Memory Card data
int geo_savedata_load(unsigned datatype, const char *filename) {
    const uint8_t *dataptr = NULL;
    size_t datasize = 0;

    switch (datatype) {
        case GEO_SAVEDATA_NVRAM: {
            if (ngsys.sys == SYSTEM_AES || ngsys.cdmode)
                return 2;
            dataptr = geo_mem_ptr(GEO_MEMTYPE_NVRAM, &datasize);
            break;
        }
        case GEO_SAVEDATA_CARTRAM: {
            if (!ngsys.sram_present || ngsys.cdmode)
                return 2;
            dataptr = geo_mem_ptr(GEO_MEMTYPE_CARTRAM, &datasize);
            break;
        }
        case GEO_SAVEDATA_MEMCARD: {
            if (ngsys.cdmode)
                return 2;
            dataptr = geo_mem_ptr(GEO_MEMTYPE_MEMCARD, &datasize);
            break;
        }
        case GEO_SAVEDATA_CDBRAM: {
            if (!ngsys.cdmode)
                return 2;
            dataptr = geo_mem_ptr(GEO_MEMTYPE_CDBRAM, &datasize);
            break;
        }
        default: return 2;
    }

    // Open the file for reading
    void *file = geo_vfs_open(filename, GEO_VFS_READ);
    if (!file)
        return 0;

    // Find out the file's size
    int64_t filesize = geo_vfs_size(file);

    if (filesize != (int64_t)datasize) {
        geo_vfs_close(file);
        return 0;
    }

    // Read the file into the memory card and then close it
    int64_t result = geo_vfs_read(file, (void*)dataptr, filesize);
    geo_vfs_close(file);

    if (result != filesize)
        return 0;

    return 1; // Success!
}

// Save NVRAM, Cartridge RAM, or Memory Card data
int geo_savedata_save(unsigned datatype, const char *filename) {
    const uint8_t *dataptr = NULL;
    size_t datasize = 0;

    switch (datatype) {
        case GEO_SAVEDATA_NVRAM: {
            if (ngsys.sys == SYSTEM_AES || ngsys.cdmode)
                return 2;
            dataptr = geo_mem_ptr(GEO_MEMTYPE_NVRAM, &datasize);
            break;
        }
        case GEO_SAVEDATA_CARTRAM: {
            if (!ngsys.sram_present || ngsys.cdmode)
                return 2;
            dataptr = geo_mem_ptr(GEO_MEMTYPE_CARTRAM, &datasize);
            break;
        }
        case GEO_SAVEDATA_MEMCARD: {
            if (ngsys.cdmode)
                return 2;
            dataptr = geo_mem_ptr(GEO_MEMTYPE_MEMCARD, &datasize);
            break;
        }
        case GEO_SAVEDATA_CDBRAM: {
            if (!ngsys.cdmode)
                return 2;
            dataptr = geo_mem_ptr(GEO_MEMTYPE_CDBRAM, &datasize);
            break;
        }
        default: return 2;
    }

    void *file = geo_vfs_open(filename, GEO_VFS_WRITE);
    if (!file)
        return 0;

    // Write and close the file
    geo_vfs_write(file, dataptr, (int64_t)datasize);
    geo_vfs_close(file);

    return 1; // Success!
}

// Return presence of on-cartridge battery-backed save RAM
unsigned geo_cartram_present(void) {
    return ngsys.sram_present;
}

void geo_reset(int hard) {
    ngsys.sound_code = 0;
    ngsys.sound_reply = 0;
    ngsys.watchdog = 0;

    geo_m68k_reset();
    geo_z80_reset(); // Also resets the YM2610
    geo_lspc_init();

    if (ngsys.cdmode)
        geo_cd_reset();

    if (hard)
        geo_m68k_interrupt(IRQ_RESET);
}

void geo_init(void) {
    geo_m68k_init();
    geo_z80_init();
    geo_ymfm_init();
    geo_rtc_init();
    geo_lspc_init();

    ngsys.irq2_ctrl = 0;
    ngsys.irq2_reload = 0;
    ngsys.irq2_counter = 0;
    ngsys.irq2_frags = 0;
    ngsys.irq2_dec = 0;

    watchdog_cycs = WATCHDOG_MCYCS;
    watchdog_enabled = 1;
    irq_vbl_level = IRQ_VBLANK;
    irq_timer_level = IRQ_TIMER;

    memset(ngsys.nvram, 0x00, SIZE_64K);
    memset(ngsys.cartram, 0x00, SIZE_8K);
    memset(ngsys.extram, 0x00, SIZE_128K);

    // Pre-format the memory card in case there is no existing memory card data
    geo_memcard_format(ngsys.memcard);

    // CD System Initialization
    if (ngsys.cdmode) {
        /* CD mode uses different IRQ levels:
           Level 1 = VBLANK, Level 2 = CD, Level 3 = Timer/HBLANK
           Int_ack returns custom vectors (not autovectors)
        */
        irq_vbl_level = IRQ_VBLANK;
        irq_timer_level = IRQ_RESET;
        watchdog_enabled = 0; // CD watchdog starts disabled

        geo_m68k_set_memmap_cd();
        geo_z80_set_cd_mode();
        geo_cd_init();
        state = (uint8_t*)calloc(1, SIZE_STATE_DISC);
    }
    else {
#ifndef GEO_ARENA   // frank-neogeo: the board lends it only while a state is saved or loaded
        state = (uint8_t*)calloc(1, SIZE_STATE_CART);
#endif
    }
}

void geo_deinit(void) {
    if (state)
        free(state);
}

int geo_state_load_raw(const void *sstate) {
    uint8_t *st = (uint8_t*)sstate;
    geo_serial_begin();

    uint32_t stver = 0;
    if ((geo_serial_peek32(st) & 0xffffff00) == 0x47454f00) // G E O '0'
        stver = geo_serial_pop32(st) & 0xff;
    else
        geo_log(GEO_LOG_WRN, "No state signature, success not guaranteed\n");

    uint8_t stregion = geo_serial_pop8(st);
    uint8_t stsys = geo_serial_pop8(st);

    if ((ngsys.region != stregion) || (ngsys.sys != stsys)) {
        geo_log(GEO_LOG_WRN, "State load operation ignored: state is "
        "for a different system type or region\n");
        return 0;
    }

    mcycs = geo_serial_pop32(st);
    zcycs = geo_serial_pop32(st);
    ymcycs = geo_serial_pop32(st);
    ngsys.irq2_ctrl = geo_serial_pop8(st);
    ngsys.irq2_reload = geo_serial_pop32(st);
    ngsys.irq2_counter = geo_serial_pop32(st);
    ngsys.irq2_frags = geo_serial_pop32(st);
    ngsys.irq2_dec = geo_serial_pop32(st);
    geo_serial_popblk(ngsys.nvram, st, SIZE_64K);
    geo_serial_popblk(ngsys.memcard, st, SIZE_2K);

    if (ngsys.sram_present)
        geo_serial_popblk(ngsys.cartram, st, SIZE_8K);

    ngsys.watchdog = geo_serial_pop32(st);
    ngsys.sound_code = geo_serial_pop8(st);
    ngsys.sound_reply = geo_serial_pop8(st);

    geo_lspc_state_load(st);
    geo_m68k_state_load(st);
    geo_rtc_state_load(st);
    geo_ymfm_state_load(st, stver);
    geo_z80_state_load(st, stver);

    if (ngsys.cdmode) {
        watchdog_enabled = geo_serial_pop8(st);
        geo_cd_state_load(st, stver);
    }

    return 1;
}

// Load a state from a file
int geo_state_load(const char *filename) {
    // Read the file into memory
    void *sstatefile = geo_vfs_read_file(filename, NULL);
    if (!sstatefile)
        return 0;

    // File has been read, now copy it into the emulator
    int ret = geo_state_load_raw((const void*)sstatefile);

    // Free the allocated memory
    free(sstatefile);

    return ret; // Success!
}

const void* geo_state_save_raw(void) {
    geo_serial_begin();
    geo_serial_push32(state, state_version);
    geo_serial_push8(state, ngsys.region);
    geo_serial_push8(state, ngsys.sys);
    geo_serial_push32(state, mcycs);
    geo_serial_push32(state, zcycs);
    geo_serial_push32(state, ymcycs);
    geo_serial_push8(state, ngsys.irq2_ctrl);
    geo_serial_push32(state, ngsys.irq2_reload);
    geo_serial_push32(state, ngsys.irq2_counter);
    geo_serial_push32(state, ngsys.irq2_frags);
    geo_serial_push32(state, ngsys.irq2_dec);
    geo_serial_pushblk(state, ngsys.nvram, SIZE_64K);
    geo_serial_pushblk(state, ngsys.memcard, SIZE_2K);

    if (ngsys.sram_present)
        geo_serial_pushblk(state, ngsys.cartram, SIZE_8K);

    geo_serial_push32(state, ngsys.watchdog);
    geo_serial_push8(state, ngsys.sound_code);
    geo_serial_push8(state, ngsys.sound_reply);

    geo_lspc_state_save(state);
    geo_m68k_state_save(state);
    geo_rtc_state_save(state);
    geo_ymfm_state_save(state);
    geo_z80_state_save(state);

    if (ngsys.cdmode) {
        geo_serial_push8(state, watchdog_enabled);
        geo_cd_state_save(state);
    }

    return (const void*)state;
}

// Save a state to a file
int geo_state_save(const char *filename) {
    // Open the file for writing
    void *file = geo_vfs_open(filename, GEO_VFS_WRITE);
    if (!file)
        return 0;

    // Snapshot the running state and get the memory address
    uint8_t *sstate = (uint8_t*)geo_state_save_raw();

    // Write and close the file
    geo_vfs_write(file, sstate, (int64_t)geo_serial_size());
    geo_vfs_close(file);

    return 1; // Success!
}

// frank-neogeo: the state's buffer (SIZE_STATE_CART bytes) lent from outside
void geo_set_state_buffer(void *buf) {
    state = (uint8_t*)buf;
}

// Return the size of the state
size_t geo_state_size(void) {
    // Perform a false state save to determine the size if it is unknown
    if (!state_sz) {
        const void *st = geo_state_save_raw();
        (void)st;
        state_sz = geo_serial_size();
    }
    return state_sz;
}

// Return a pointer to a raw memory block
const void* geo_mem_ptr(unsigned type, size_t *sz) {
    switch (type) {
        case GEO_MEMTYPE_MAINRAM: {
            if (ngsys.cdmode) {
                if (sz) *sz = SIZE_2M;
                return geo_m68k_ram_ptr(); // Return PRAM in CD mode
            }
            if (sz) *sz = SIZE_64K;
            return geo_m68k_ram_ptr();
        }
        case GEO_MEMTYPE_Z80RAM: {
            if (sz) *sz = SIZE_2K;
            return geo_z80_ram_ptr();
        }
        case GEO_MEMTYPE_VRAM: {
            if (sz) *sz = SIZE_64K + SIZE_4K;
            return geo_lspc_vram_ptr();
        }
        case GEO_MEMTYPE_PALRAM: {
            if (sz) *sz = SIZE_16K;
            return geo_lspc_palram_ptr();
        }
        case GEO_MEMTYPE_NVRAM: {
            if (sz) *sz = SIZE_64K;
            return ngsys.nvram;
        }
        case GEO_MEMTYPE_CARTRAM: {
            if (sz) *sz = SIZE_8K;
            return ngsys.cartram;
        }
        case GEO_MEMTYPE_EXTRAM: {
            if (sz) *sz = SIZE_128K;
            return ngsys.extram;
        }
        case GEO_MEMTYPE_MEMCARD: {
            if (sz) *sz = SIZE_2K;
            return ngsys.memcard;
        }
        case GEO_MEMTYPE_DYNFIX: {
            if (sz) *sz = SIZE_128K;
            return geo_m68k_dynfix_ptr();
        }
        case GEO_MEMTYPE_CDBRAM: {
            if (sz) *sz = SIZE_8K;
            return geo_cd_bram_ptr();
        }
    }

    return NULL;
}

// Increment the watchdog counter
static inline void geo_watchdog_increment(unsigned cycs) {
    /* If 8 frames have passed since the Watchdog was kicked, assume a bug or
       or hardware fault and recover by resetting the system.
    */
    if (!watchdog_enabled)
        return;

    ngsys.watchdog += cycs;
    if (ngsys.watchdog >= watchdog_cycs) {
        geo_log(GEO_LOG_WRN, "Watchdog reset\n");
        geo_reset(0);
    }
}

// Reset the Watchdog counter
void geo_watchdog_reset(void) {
    ngsys.watchdog = 0;
}

// Enable or disable the watchdog (used by CD register FF016F)
void geo_watchdog_enable(unsigned enable) {
    watchdog_enabled = enable;
    if (enable)
        ngsys.watchdog = 0;
}

#ifdef GEO_STEP_EXEC
#ifdef GEO_TRACE
#include <stdio.h>
#include <stdlib.h>
static FILE *trace_f;
static long trace_n = -1;
#endif
void geo_exec(void) {
    while (mcycs < MCYC_PER_FRAME) {
#ifdef GEO_TRACE   /* frank-neogeo's debugging: PC and cycles of each instruction */
        if (trace_n < 0) { trace_f = fopen(getenv("GEO_TRACE_FILE"), "w"); trace_n = atol(getenv("GEO_TRACE_N")); }
        const unsigned tpc = m68k_get_reg(NULL, M68K_REG_PC);
#endif
#ifdef GEO_TRACE2
        geo_trace2_cyc = mcycs / DIV_M68K;
#endif
        icycs = geo_m68k_run(1);
#ifdef GEO_TRACE
        if (trace_n > 0) { fprintf(trace_f, "%06x %u %08x\n", tpc, icycs, m68k_get_reg(NULL, M68K_REG_D0)); if (--trace_n == 0) fclose(trace_f); }
#endif
        mcycs += (icycs * DIV_M68K) >> oc;

        // Watchdog counts real time, always at the base clock rate
        geo_watchdog_increment(icycs * DIV_M68K);

        // If this is an arcade system, update the RTC
        if (ngsys.sys == SYSTEM_MVS || ngsys.sys == SYSTEM_UNI)
            geo_rtc_sync(icycs >> oc);

        // Handle IRQ2 counter
        ngsys.irq2_dec = (icycs >> 1) >> oc; // Measured in pixel clocks
        ngsys.irq2_frags += icycs & irq2_fragmask;
        if (ngsys.irq2_frags >= (2U << oc)) {
            ngsys.irq2_frags -= (2U << oc);
            ++ngsys.irq2_dec;
        }

        if (ngsys.irq2_counter > ngsys.irq2_dec) {
            // Decrement counter in one operation if not close to 0
            ngsys.irq2_counter -= ngsys.irq2_dec;
        }
        else {
            for (uint32_t i = 0; i < ngsys.irq2_dec; ++i) {
                /* Reload counter when it reaches 0 - if this bit is not set,
                   rely on unsigned integer underflow to prevent repeated
                   assertion of the IRQ line.
                */
                if (--ngsys.irq2_counter == 0) {
                    if (ngsys.irq2_ctrl & IRQ_TIMER_RELOAD_COUNT0)
                        ngsys.irq2_counter += ngsys.irq2_reload;

                    // Timer Interrupt Enabled
                    if (ngsys.irq2_ctrl & IRQ_TIMER_ENABLED)
                        geo_m68k_interrupt(irq_timer_level);
#ifdef GEO_TRACE2
                if (geo_trace2_on) fprintf(stderr, "t2 IRQ2 at %lu\n", geo_trace2_cyc);
#endif
                }
            }
        }

        geo_lspc_run(icycs >> oc);

        // Advance CD timing
        if (ngsys.cdmode)
            geo_cd_tick((icycs * DIV_M68K) >> oc);

        // Catch the Z80 and YM2610 up to the 68K
        while (zcycs < mcycs) {
            size_t scycs = geo_z80_run(1);
            zcycs += scycs * DIV_Z80;
            ymcycs += scycs;
            if (ymcycs >= DIV_YM2610) {
                ymcycs -= DIV_YM2610;
                ymsamps += geo_ymfm_exec();
            }
        }
    }

    mcycs %= MCYC_PER_FRAME;
    zcycs %= MCYC_PER_FRAME;

    // Pass audio generated this frame to the frontend for output
    geo_mixer_output(ymsamps);
    ymsamps = 0;

    if (ngsys.cdmode)
        geo_cd_frame_end();
}
#else
/* frank-neogeo: the same machine run in slices instead of an instruction at a
 * time. A slice ends at the instruction that crosses the next event Geolith's
 * loop acts on after an instruction (a line event of geo_lspc_run, the raster
 * timer's expiry, the frame's end), and everything the loop above does after
 * each instruction is done once for the slice - the same, as each of those
 * adds up the cycles or acts only at those events. What the 68000 may look at
 * within a slice catches up when it does (geo_sync_z80, geo_sync_time): the
 * Z80 to the start of the instruction that touches it, as the loop above has
 * it then. Only without the 68000 overclock (oc 0) and not for the CD. */
static uint32_t slice_mcycs;   /* mcycs at the slice's start */
static unsigned in_slice;      /* a slice runs: the time is the 68000's (m68k_cycles_run) */
static unsigned time_done;     /* of the slice's cycles, those given to the clock and the watchdog */

static inline unsigned slice_cycs(void) { return in_slice ? (unsigned)m68k_cycles_run_insn() : 0; }

/* frank-neogeo: the Z80's idle loops skipped. A loop that comes back to its
 * start (the PC it jumped back to) in the same state as last time - all of
 * the registers but R - without having written, used a port or seen an
 * interrupt line move (geo_z80_touched) has read only what it reads again:
 * each turn the same, until something from outside. That can only be the
 * YM2610's timers (its IRQ) or the 68000 (after a sync: `to`), so the turns
 * before either are counted rather than run: their cycles, the chip's
 * samples in them, R's steps. The same machine as running them. */
#define LOOP_NONE 0x10000u
#define LOOP_MAX 1024u   /* a loop longer than this (Z80 cycles) is not looked for */
static unsigned loop_pc = LOOP_NONE, loop_cyc, last_pc;
static geo_z80_snap_t loop_snap;

#ifdef GEO_Z80_CORE
/* z80-core runs up to the YM2610's next timer expiry, or to `to`. The idle
 * loops are looked for an instruction at a time, for PROBE of them; when
 * there is none, a stretch is run at once, each longer than the last. */
#define PROBE 96
#define STRETCH_MIN 1024
#define STRETCH_MAX 16384
static int run_seen;           /* of the run's cycles, those already in zcycs and ymcycs */
static int probe = PROBE, stretch = STRETCH_MIN, stretch_left;

GEO_HOT static inline void z80_time(unsigned cycs) {
    zcycs += cycs * DIV_Z80;
    ymcycs += cycs;
    while (ymcycs >= DIV_YM2610) {
        ymcycs -= DIV_YM2610;
        ymsamps += geo_ymfm_exec();
    }
}

GEO_HOT void geo_z80_elapsed(unsigned cycs) {
    z80_time(cycs - run_seen);
    run_seen = cycs;
}

GEO_HOT static unsigned z80_go(int cycs) {
    run_seen = 0;
    const int n = geo_z80_go(cycs);
    geo_z80_elapsed(n);
    return n;
}

GEO_HOT static void z80_catch_up(uint32_t to) {
    while (zcycs < to) {
        if (!probe) {
            int n = (to - zcycs + DIV_Z80 - 1) / DIV_Z80;
            const unsigned s = geo_ymfm_samples_to_timer();
            if (s != ~0u && (int)(s * DIV_YM2610 - ymcycs) < n)
                n = s * DIV_YM2610 - ymcycs;
            if (n > stretch_left)
                n = stretch_left;
            stretch_left -= z80_go(n);
            if (stretch_left <= 0) {
                probe = PROBE;
                loop_pc = LOOP_NONE;
                loop_cyc = 0;
                geo_z80_watch(1);
            }
            continue;
        }

        loop_cyc += z80_go(1);
        const unsigned pc = geo_z80_pc();
        if (pc == loop_pc) {
            unsigned rd;
            if (!geo_z80_touched && geo_z80_same(&loop_snap, &rd)) {
                probe = PROBE;
                stretch = STRETCH_MIN;
                const unsigned c = loop_cyc;   /* a turn's Z80 cycles */
                unsigned n = zcycs < to ? (to - zcycs) / (c * DIV_Z80) : 0;
                const unsigned s = geo_ymfm_samples_to_timer();
                if (s != ~0u) {   /* the samples in the turns skipped: before the expiry's */
                    const unsigned n2 = ((s - 1) * DIV_YM2610 + DIV_YM2610 - 1 - ymcycs) / c;
                    if (n2 < n)
                        n = n2;
                }
                if (n) {
                    z80_time(n * c);
                    geo_z80_add_r(n * rd);
                }
            }
            geo_z80_snap(&loop_snap);
            geo_z80_touched = 0;
            loop_cyc = 0;
        }
        else if (pc <= last_pc && (loop_pc == LOOP_NONE || loop_cyc > LOOP_MAX)) {
            loop_pc = pc;   /* a jump back: a loop's start, perhaps */
            geo_z80_snap(&loop_snap);
            geo_z80_touched = 0;
            loop_cyc = 0;
        }
        last_pc = pc;
        if (!--probe) {   /* no idle loop here */
            stretch_left = stretch;
            if (stretch < STRETCH_MAX)
                stretch *= 2;
            geo_z80_watch(0);
        }
    }
}
#else
GEO_HOT static void z80_catch_up(uint32_t to) {
    while (zcycs < to) {
        size_t scycs = geo_z80_run(1);
        zcycs += scycs * DIV_Z80;
        ymcycs += scycs;
        if (ymcycs >= DIV_YM2610) {
            ymcycs -= DIV_YM2610;
            ymsamps += geo_ymfm_exec();
        }

#ifndef GEO_NO_IDLESKIP
        const unsigned pc = geo_z80_pc();
        loop_cyc += scycs;
        if (pc == loop_pc) {
            unsigned rd;
            if (!geo_z80_touched && geo_z80_same(&loop_snap, &rd) && zcycs < to) {
                const unsigned c = loop_cyc;   /* a turn's Z80 cycles */
                unsigned n = (to - zcycs) / (c * DIV_Z80);
                const unsigned s = geo_ymfm_samples_to_timer();
                if (s != ~0u) {   /* the samples in the turns skipped: before the expiry's */
                    const unsigned n2 = ((s - 1) * DIV_YM2610 + DIV_YM2610 - 1 - ymcycs) / c;
                    if (n2 < n)
                        n = n2;
                }
                if (n) {
                    zcycs += n * c * DIV_Z80;
                    ymcycs += n * c;
                    while (ymcycs >= DIV_YM2610) {
                        ymcycs -= DIV_YM2610;
                        ymsamps += geo_ymfm_exec();
                    }
                    geo_z80_add_r(n * rd);
                }
            }
            geo_z80_snap(&loop_snap);
            geo_z80_touched = 0;
            loop_cyc = 0;
        }
        else if (pc <= last_pc && (loop_pc == LOOP_NONE || loop_cyc > LOOP_MAX)) {
            loop_pc = pc;   /* a jump back: a loop's start, perhaps */
            geo_z80_snap(&loop_snap);
            geo_z80_touched = 0;
            loop_cyc = 0;
        }
        last_pc = pc;
#endif
    }
}
#endif

/* the Z80 to where the 68000 is (before it writes the latch, reads the reply
 * or switches the Z80's ROM) */
GEO_HOT void geo_sync_z80(void) {
    if (!in_slice)   /* (a state's load writes the registers: nothing has run) */
        return;
#ifdef GEO_Z80EVT
    fprintf(stderr, "sync to %u m %u z %u pc %06x\n", slice_mcycs + slice_cycs() * DIV_M68K, mcycs, zcycs, m68k_get_reg(NULL, M68K_REG_PPC));
#endif
    z80_catch_up(slice_mcycs + slice_cycs() * DIV_M68K);
}

/* the calendar's cycles not given to it yet: it is seen only through
 * REG_STATUS_A and written through REG_POUTPUT (both sync first), so it is
 * told at those and once a frame */
static unsigned rtc_pending;

GEO_HOT static void rtc_flush(void) {
    if (rtc_pending && (ngsys.sys == SYSTEM_MVS || ngsys.sys == SYSTEM_UNI))
        geo_rtc_sync(rtc_pending);
    rtc_pending = 0;
}

/* the calendar and the watchdog to where the 68000 is */
GEO_HOT void geo_sync_time(void) {
    const unsigned now = in_slice ? slice_cycs() : time_done, d = now - time_done;
    time_done = now;
    if (d) geo_watchdog_increment(d * DIV_M68K);
    rtc_pending += d;
    rtc_flush();
}

/* the raster timer: d cycles of the 68000's (as the loop above counts them) */
static unsigned irq2_done;   /* of the slice's cycles, those counted already */

GEO_HOT static void irq2_advance(unsigned d) {
    ngsys.irq2_dec = d >> 1;
    ngsys.irq2_frags += d & irq2_fragmask;
    if (ngsys.irq2_frags >= 2U) {
        ngsys.irq2_frags -= 2U;
        ++ngsys.irq2_dec;
    }
    if (ngsys.irq2_counter > ngsys.irq2_dec) {
        ngsys.irq2_counter -= ngsys.irq2_dec;
    }
    else {
        for (uint32_t i = 0; i < ngsys.irq2_dec; ++i) {
            if (--ngsys.irq2_counter == 0) {
                if (ngsys.irq2_ctrl & IRQ_TIMER_RELOAD_COUNT0)
                    ngsys.irq2_counter += ngsys.irq2_reload;
                if (ngsys.irq2_ctrl & IRQ_TIMER_ENABLED) {
                    geo_m68k_interrupt(irq_timer_level);
#ifdef GEO_TRACE2
                    if (geo_trace2_on) fprintf(stderr, "t2 IRQ2 (event) slice from %lu ctr %u\n", geo_trace2_cyc, (unsigned)ngsys.irq2_counter);
#endif
                }
#ifdef GEO_TRACE2
                if (geo_trace2_on) fprintf(stderr, "t2 IRQ2 at %lu\n", geo_trace2_cyc);
#endif
            }
        }
    }
}

GEO_HOT void geo_sync_irq2(void) {
    if (!in_slice) return;
    const unsigned now = slice_cycs();
    irq2_advance(now - irq2_done);
    irq2_done = now;
    m68k_end_timeslice();   /* the timer's next expiry is planned again */
}

GEO_HOT static unsigned next_slice(void) {
    unsigned n = geo_lspc_next_event();
#ifdef GEO_TRACE2
    if (geo_trace2_on) fprintf(stderr, "t2 slice at %lu lspc %u ctr %u frags %u ctrl %02x\n", (unsigned long)(mcycs / DIV_M68K), n, (unsigned)ngsys.irq2_counter, (unsigned)ngsys.irq2_frags, ngsys.irq2_ctrl);
#endif
    /* the raster timer: it expires in the instruction that brings the
     * pixel clocks counted ((cycles + frags) / 2) to its counter */
    if (ngsys.irq2_counter && ngsys.irq2_counter < 0x40000000u) {
        const uint32_t t = 2 * ngsys.irq2_counter - ngsys.irq2_frags;
        if (t < n) n = t ? t : 1;
    }
    /* the watchdog: it resets the machine after the instruction that brings
       its count to the limit (the BIOS lets it, in MVS mode) */
    if (watchdog_enabled && ngsys.watchdog < watchdog_cycs) {
        const uint32_t w = (watchdog_cycs - ngsys.watchdog + DIV_M68K - 1) / DIV_M68K;
        if (w < n) n = w ? w : 1;
    }
    const uint32_t f = (MCYC_PER_FRAME - mcycs + DIV_M68K - 1) / DIV_M68K;
    return f < n ? f : n;
}

GEO_HOT void geo_exec(void) {
    while (mcycs < MCYC_PER_FRAME) {
        slice_mcycs = mcycs;
#ifdef GEO_TRACE2
        geo_trace2_cyc = mcycs / DIV_M68K;
#endif
        time_done = irq2_done = 0;
        in_slice = 1;
        icycs = geo_m68k_run(next_slice());
        in_slice = 0;
        mcycs += icycs * DIV_M68K;

        /* what the instruction-at-a-time loop does after each, for all of them */
        unsigned upto = 0;   // the slice's cycles done so far (below)
        if (watchdog_enabled && ngsys.watchdog + (icycs - time_done) * DIV_M68K >= watchdog_cycs) {
            /* the watchdog resets the machine after the slice's last
               instruction: what came before it first, then the reset, then
               that instruction's cycles - the order of Geolith's own loop */
            const unsigned pre = (unsigned)m68k_cycles_run_insn();
            geo_watchdog_increment((pre - time_done) * DIV_M68K);
            rtc_pending += pre - time_done;
            rtc_flush();
            irq2_advance(pre - irq2_done);
            geo_lspc_run(pre);
            z80_catch_up(slice_mcycs + pre * DIV_M68K);
            time_done = irq2_done = upto = pre;
        }
        {
            const unsigned d = icycs - time_done;
            geo_watchdog_increment(d * DIV_M68K);
            /* the calendar each slice, not a frame's at once: its interval
               timer (the MVS's) wraps once a step */
            rtc_pending += d;
            rtc_flush();
        }

        irq2_advance(icycs - irq2_done);

        geo_lspc_run(icycs - upto);
#ifdef GEO_Z80_EACH_SLICE
        z80_catch_up(mcycs);
#endif
        /* frank-neogeo: the Z80 is run when the 68000 is about to see it or
           be seen by it (geo_sync_z80) and at the frame's end: nothing else
           reaches it, so it may run behind - and skip long idle stretches */
    }
    z80_catch_up(mcycs);

    mcycs %= MCYC_PER_FRAME;
    zcycs %= MCYC_PER_FRAME;
    rtc_flush();

    geo_mixer_output(ymsamps);
    ymsamps = 0;
}
#endif
