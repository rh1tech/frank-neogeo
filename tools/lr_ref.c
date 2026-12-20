/*
 * frank-neogeo — a libretro core run headless as a reference (Geolith:
 * geolith_libretro.dylib): the UniBIOS on an AES, no input, the frames
 * F, F+STEP, ... saved as PPM. For comparing the core's pictures with
 * another emulator's.
 *
 *   cc -O2 tools/lr_ref.c -o lr_ref
 *   ./lr_ref geolith_libretro.dylib SYSDIR GAME.neo OUTDIR FRAMES STEP
 *   (SYSDIR holds MAME's neogeo.zip)
 *
 * Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <dlfcn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* the libretro ABI's few pieces used here */
#define ENV_GET_LOG 27
#define ENV_GET_VARIABLE 15
#define ENV_GET_SYSTEM_DIRECTORY 9
#define ENV_SET_PIXEL_FORMAT 10
#define ENV_GET_SAVE_DIRECTORY 31
struct retro_variable { const char *key, *value; };
struct retro_game_info { const char *path; const void *data; size_t size; const char *meta; };
struct retro_log_callback { void (*log)(int level, const char *fmt, ...); };
struct retro_calendar_time { int64_t sec; int32_t nsec; int32_t utc_offset; };
struct retro_calendar_time_interface {
    unsigned interface_version;
    bool (*get_start_time)(struct retro_calendar_time *);
    void *get_current_time, *get_zone;
};
#define ENV_GET_CALENDAR_TIME_INTERFACE 107
/* the calendar from a fixed time (2026-01-01 12:00:00): runs that do not
 * depend on when they are made (tools/nc_host.c starts from the same) */
#define FIXED_TIME 1767268800
static bool fixed_start(struct retro_calendar_time *t) {
    t->sec = FIXED_TIME, t->nsec = 0, t->utc_offset = 0;
    return true;
}

static const char *sysdir;
static const void *last_px;
static unsigned last_w, last_h;
static size_t last_pitch;

static void lr_log(int level, const char *fmt, ...) {
    (void)level;
    va_list a;
    va_start(a, fmt);
    vfprintf(stderr, fmt, a);
    va_end(a);
}

static bool env(unsigned cmd, void *data) {
    switch (cmd & 0xffff) {
    case ENV_GET_LOG: ((struct retro_log_callback *)data)->log = lr_log; return true;
    case ENV_GET_SYSTEM_DIRECTORY:
    case ENV_GET_SAVE_DIRECTORY: *(const char **)data = sysdir; return true;
    case ENV_GET_CALENDAR_TIME_INTERFACE: {
        struct retro_calendar_time_interface *c = data;
        c->interface_version = 1;
        c->get_start_time = fixed_start;
        c->get_current_time = c->get_zone = NULL;
        return true;
    }
    case ENV_SET_PIXEL_FORMAT: return *(int *)data == 1;   /* XRGB8888 */
    case ENV_GET_VARIABLE: {
        struct retro_variable *v = data;
        v->value = !strcmp(v->key, "geolith_system_type") ? (getenv("LR_SYS") ? getenv("LR_SYS") : "uni")
                 : !strcmp(v->key, "geolith_unibios_hw")  ? "mvs"
                 : !strcmp(v->key, "geolith_palette")     ? "resnet"   /* no default: black */
                 : !strcmp(v->key, "geolith_memcard")     ? "off"      /* as frank-neogeo's (none in the slot) */
                 : !strcmp(v->key, "geolith_region")      ? "us" : NULL;
        return v->value != NULL;
    }
    default: return false;
    }
}

static void video(const void *px, unsigned w, unsigned h, size_t pitch) {
    if (px) last_px = px, last_w = w, last_h = h, last_pitch = pitch;
}
static void audio1(int16_t l, int16_t r) { (void)l, (void)r; }
static size_t audiob(const int16_t *d, size_t n) { (void)d; return n; }
static void poll(void) {}
static int16_t state(unsigned p, unsigned d, unsigned i, unsigned id) { (void)p, (void)d, (void)i, (void)id; return 0; }


int main(int argc, char **argv) {
    if (argc != 7) {
        fprintf(stderr, "lr_ref CORE SYSDIR GAME OUTDIR FRAMES STEP\n");
        return 2;
    }
    void *lib = dlopen(argv[1], RTLD_NOW);
    if (!lib) return fprintf(stderr, "%s\n", dlerror()), 1;
    sysdir = argv[2];
    void (*retro_set_environment)(bool (*)(unsigned, void *)) = dlsym(lib, "retro_set_environment");
    void (*retro_set_video_refresh)(void (*)(const void *, unsigned, unsigned, size_t)) =
        dlsym(lib, "retro_set_video_refresh");
    void (*retro_set_audio_sample)(void (*)(int16_t, int16_t)) = dlsym(lib, "retro_set_audio_sample");
    void (*retro_set_audio_sample_batch)(size_t (*)(const int16_t *, size_t)) =
        dlsym(lib, "retro_set_audio_sample_batch");
    void (*retro_set_input_poll)(void (*)(void)) = dlsym(lib, "retro_set_input_poll");
    void (*retro_set_input_state)(int16_t (*)(unsigned, unsigned, unsigned, unsigned)) =
        dlsym(lib, "retro_set_input_state");
    void (*retro_init)(void) = dlsym(lib, "retro_init");
    bool (*retro_load_game)(const struct retro_game_info *) = dlsym(lib, "retro_load_game");
    void (*retro_run)(void) = dlsym(lib, "retro_run");
    void *(*retro_get_memory_data)(unsigned) = dlsym(lib, "retro_get_memory_data");
    size_t (*retro_get_memory_size)(unsigned) = dlsym(lib, "retro_get_memory_size");
    const int dump_at = getenv("LR_DUMP") ? atoi(getenv("LR_DUMP")) : -1;   /* the video RAM at that frame */
    retro_set_environment(env);
    retro_set_video_refresh(video);
    retro_set_audio_sample(audio1);
    retro_set_audio_sample_batch(audiob);
    retro_set_input_poll(poll);
    retro_set_input_state(state);
    retro_init();
    FILE *g = fopen(argv[3], "rb");
    if (!g) return perror(argv[3]), 1;
    fseek(g, 0, SEEK_END);
    const long n = ftell(g);
    fseek(g, 0, SEEK_SET);
    void *data = malloc((size_t)n);
    fread(data, 1, (size_t)n, g);
    fclose(g);
    const struct retro_game_info info = {argv[3], data, (size_t)n, NULL};
    if (!retro_load_game(&info)) return fprintf(stderr, "load failed\n"), 1;
    const int frames = atoi(argv[5]), step = atoi(argv[6]);
    for (int f = 0; f < frames; f++) {
        retro_run();
        if (f == dump_at) {
            char path[512];
            snprintf(path, sizeof path, "%s/vram_%d.bin", argv[4], f);
            FILE *o = fopen(path, "wb");
            fwrite(retro_get_memory_data(3), 1, retro_get_memory_size(3), o);   /* RETRO_MEMORY_VIDEO_RAM */
            fclose(o);
        }
        if (f % step || !last_px) continue;
        char path[512];
        snprintf(path, sizeof path, "%s/frame_%05d.ppm", argv[4], f);
        FILE *o = fopen(path, "wb");
        fprintf(o, "P6\n%u %u\n255\n", last_w, last_h);
        for (unsigned y = 0; y < last_h; y++) {
            const uint32_t *row = (const uint32_t *)((const uint8_t *)last_px + y * last_pitch);
            for (unsigned x = 0; x < last_w; x++) {
                const uint8_t rgb[3] = {(uint8_t)(row[x] >> 16), (uint8_t)(row[x] >> 8), (uint8_t)row[x]};
                fwrite(rgb, 1, 3, o);
            }
        }
        fclose(o);
    }
    return 0;
}
