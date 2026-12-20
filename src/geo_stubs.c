/*
 * frank-neogeo — Geolith's speed test: the Neo Geo CD drive and the file
 * layer it links to, absent (cartridges only, loaded from memory).
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stddef.h>
#include <stdint.h>

#include "geo_cd.h"
#include "geo_vfs.h"

void geo_cd_irq_set(uint8_t bits) { (void)bits; }
void geo_cd_irq_clear(uint8_t bits) { (void)bits; }
uint8_t geo_cd_irq_pending(void) { return 0; }
void geo_cd_frame_end(void) {}
void geo_cd_postload(void) {}
void geo_cd_init(void) {}
void geo_cd_deinit(void) {}
void geo_cd_reset(void) {}
void geo_cd_tick(unsigned mcycles) { (void)mcycles; }
unsigned geo_cd_m68k_read_8(unsigned a) { (void)a; return 0xff; }
unsigned geo_cd_m68k_read_16(unsigned a) { (void)a; return 0xffff; }
void geo_cd_m68k_write_8(unsigned a, unsigned v) { (void)a, (void)v; }
void geo_cd_m68k_write_16(unsigned a, unsigned v) { (void)a, (void)v; }
int geo_cd_vbl_enabled(void) { return 0; }
void geo_cd_set_vbl_pending(void) {}
void geo_cd_read_cdda(int16_t *out, size_t n) { (void)out, (void)n; }
void geo_cd_frame_start(void) {}
void geo_cd_state_load(uint8_t *st, unsigned ver) { (void)st, (void)ver; }
void geo_cd_state_save(uint8_t *st) { (void)st; }
const void *geo_cd_bram_ptr(void) { return NULL; }
const void *geo_cd_pram_ptr(void) { return NULL; }
int geo_cd_detect_bios(uint8_t *b, size_t sz) { (void)b, (void)sz; return 0; }
void geo_cd_set_speed_hack(int e) { (void)e; }
void geo_cd_set_dma_len_limit(int e) { (void)e; }
int geo_cd_sector_decoded_this_frame(void) { return 0; }
void geo_cd_clear_sector_decoded(void) {}

void *geo_vfs_open(const char *path, unsigned mode) { (void)path, (void)mode; return NULL; }
int geo_vfs_close(void *f) { (void)f; return 0; }
int64_t geo_vfs_read(void *f, void *d, int64_t n) { (void)f, (void)d, (void)n; return 0; }
int64_t geo_vfs_write(void *f, const void *d, int64_t n) { (void)f, (void)d, (void)n; return 0; }
int64_t geo_vfs_seek(void *f, int64_t o, int w) { (void)f, (void)o, (void)w; return 0; }
int64_t geo_vfs_tell(void *f) { (void)f; return 0; }
int64_t geo_vfs_size(void *f) { (void)f; return 0; }
void *geo_vfs_read_file(const char *path, size_t *size) { (void)path, (void)size; return NULL; }
void geo_vfs_set_callbacks(const geo_vfs_t *vfs) { (void)vfs; }
