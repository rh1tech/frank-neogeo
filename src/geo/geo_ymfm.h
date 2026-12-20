/*
Copyright (c) 2022-2024 Rupert Carmichael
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

#ifndef GEO_YMFM_H
#define GEO_YMFM_H

int16_t* geo_ymfm_get_buffer(void);
void geo_ymfm_init(void);
void geo_ymfm_reset(void);
size_t geo_ymfm_exec(void);

/* frank-neogeo: the Z80's writes to the chip; with GEO_YM_SPLIT the chip here
   is the Z80's view only and the log feeds the one that makes the sound */
void geo_ymfm_write(uint32_t offset, uint8_t data);
#define GEO_YMLOG_MAX 2048
#define GEO_YMLOG_WRITE 0u
#define GEO_YMLOG_RESET 1u
#define GEO_YMLOG_CSM 2u
#define GEO_YMLOG_ENTRY(sample, kind, offset, data) \
    ((uint32_t)(sample) << 16 | (uint32_t)(kind) << 14 | ((uint32_t)(offset) & 3u) << 8 | ((uint32_t)(data) & 0xffu))
#define GEO_YMLOG_SAMPLE(e) ((e) >> 16)
#define GEO_YMLOG_KIND(e) (((e) >> 14) & 3u)
#define GEO_YMLOG_OFFSET(e) (((e) >> 8) & 3u)
#define GEO_YMLOG_DATA(e) ((e) & 0xffu)
const uint32_t *geo_ymfm_take_log(unsigned *n, unsigned *nsamples);
unsigned geo_ymfm_samples_to_timer(void);
unsigned geo_ymfm_log_lost(void);
extern int ym2610_status_only;

void geo_ymfm_adpcm_wrap(int);

void geo_ymfm_state_load(uint8_t*, unsigned);
void geo_ymfm_state_save(uint8_t*);

#endif
