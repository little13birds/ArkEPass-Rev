#define _POSIX_C_SOURCE 200809L

#include "core.h"

#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <libretro.h>

#define EMU_CORE_MAX_ROM_BYTES (32u * 1024u * 1024u)
#define EMU_CORE_FRAME_CAP_W 512
#define EMU_CORE_FRAME_CAP_H 512

typedef struct {
    void *handle;
    const emu_system_t *system;
    uint8_t *rom;
    size_t rom_size;
    bool initialized;
    bool game_loaded;
    bool shutdown_requested;

    unsigned (*api_version)(void);
    void (*init)(void);
    void (*deinit)(void);
    void (*set_environment)(retro_environment_t);
    void (*set_video_refresh)(retro_video_refresh_t);
    void (*set_audio_sample)(retro_audio_sample_t);
    void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*set_input_poll)(retro_input_poll_t);
    void (*set_input_state)(retro_input_state_t);
    void (*set_controller_port_device)(unsigned, unsigned);
    void (*get_system_info)(struct retro_system_info *);
    void (*get_system_av_info)(struct retro_system_av_info *);
    bool (*load_game)(const struct retro_game_info *);
    void (*unload_game)(void);
    void (*run)(void);
    void (*reset)(void);

    enum retro_pixel_format pixel_format;
    struct retro_system_av_info av_info;
    struct retro_system_info sys_info;

    uint16_t input_mask;
    uint16_t *frame;
    int frame_w;
    int frame_h;
    int frame_stride;
    bool have_frame;
    uint64_t frames_run;
    uint64_t video_frames;
    uint64_t audio_frames;
    emu_core_audio_sink_t audio_sink;
    void *audio_userdata;
    char log_last[160];
    char system_dir[8];
    char save_dir[8];
} emu_core_impl_t;

static emu_core_impl_t *g_active;

static void set_error(char *error, size_t size, const char *fmt, ...)
{
    if (!error || !size)
        return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(error, size, fmt, ap);
    va_end(ap);
}

static void *load_symbol(void *handle, const char *name, bool required,
                         bool *missing)
{
    dlerror();
    void *sym = dlsym(handle, name);
    const char *err = dlerror();
    if (err || !sym) {
        if (required && missing)
            *missing = true;
        return NULL;
    }
    return sym;
}

#define EMU_CORE_SYM(impl, field, symbol, required)                            \
    do {                                                                       \
        bool _missing = false;                                                 \
        void *_sym = load_symbol((impl)->handle, (symbol), (required),         \
                                 &_missing);                                   \
        memcpy(&(impl)->field, &_sym, sizeof((impl)->field));                   \
        if (_missing)                                                          \
            missing = true;                                                    \
    } while (0)

static void log_cb(enum retro_log_level level, const char *fmt, ...)
{
    (void)level;
    if (!g_active || !fmt)
        return;
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    size_t n = strlen(line);
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
        line[--n] = '\0';
    if (n) {
        size_t copy = n < sizeof(g_active->log_last) - 1
                          ? n
                          : sizeof(g_active->log_last) - 1;
        memcpy(g_active->log_last, line, copy);
        g_active->log_last[copy] = '\0';
    }
    fprintf(stderr, "[emu-core] %s\n", line);
}

static void cb_video_refresh(const void *data, unsigned width, unsigned height,
                             size_t pitch)
{
    emu_core_impl_t *core = g_active;
    if (!core)
        return;
    core->video_frames++;
    if (!data || !width || !height) {
        /* NULL data means repeat the previous frame (GET_CAN_DUPE=true). */
        return;
    }
    if (width > EMU_CORE_FRAME_CAP_W || height > EMU_CORE_FRAME_CAP_H ||
        width > (unsigned)core->frame_stride) {
        fprintf(stderr, "[emu-core] video %ux%u exceeds frame capacity\n",
                width, height);
        return;
    }
    size_t bpp = core->pixel_format == RETRO_PIXEL_FORMAT_RGB565 ||
                         core->pixel_format == RETRO_PIXEL_FORMAT_0RGB1555
                     ? 2u
                     : 4u;
    if (pitch < (size_t)width * bpp)
        return;

    for (unsigned y = 0; y < height; ++y) {
        const uint8_t *src = (const uint8_t *)data + (size_t)y * pitch;
        uint16_t *dst = core->frame + (size_t)y * core->frame_stride;
        if (core->pixel_format == RETRO_PIXEL_FORMAT_RGB565) {
            memcpy(dst, src, (size_t)width * 2u);
        } else if (core->pixel_format == RETRO_PIXEL_FORMAT_0RGB1555) {
            const uint16_t *s = (const uint16_t *)src;
            for (unsigned x = 0; x < width; ++x) {
                uint16_t v = s[x];
                unsigned r = (v >> 10) & 0x1fu;
                unsigned g = (v >> 5) & 0x1fu;
                unsigned b = v & 0x1fu;
                dst[x] = (uint16_t)((r << 11) | (((g << 1) | (g >> 4)) << 5) |
                                    b);
            }
        } else if (core->pixel_format == RETRO_PIXEL_FORMAT_XRGB8888) {
            const uint32_t *s = (const uint32_t *)src;
            for (unsigned x = 0; x < width; ++x) {
                uint32_t v = s[x];
                unsigned r = (v >> 16) & 0xffu;
                unsigned g = (v >> 8) & 0xffu;
                unsigned b = v & 0xffu;
                dst[x] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) |
                                    (b >> 3));
            }
        }
    }
    core->frame_w = (int)width;
    core->frame_h = (int)height;
    core->have_frame = true;
}

static void cb_audio_sample(int16_t left, int16_t right)
{
    emu_core_impl_t *core = g_active;
    if (!core)
        return;
    core->audio_frames++;
    if (core->audio_sink) {
        int16_t frame[2] = {left, right};
        core->audio_sink(core->audio_userdata, frame, 1);
    }
}

static size_t cb_audio_sample_batch(const int16_t *data, size_t frames)
{
    emu_core_impl_t *core = g_active;
    if (!core)
        return frames;
    core->audio_frames += frames;
    if (core->audio_sink && data && frames)
        core->audio_sink(core->audio_userdata, data, frames);
    return frames;
}

static void cb_input_poll(void)
{
    /* Input is sampled synchronously before retro_run by the app. */
}

static int16_t cb_input_state(unsigned port, unsigned device, unsigned index,
                              unsigned id)
{
    emu_core_impl_t *core = g_active;
    if (!core || port != 0 || index != 0)
        return 0;
    if (device != RETRO_DEVICE_JOYPAD)
        return 0;
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK)
        return (int16_t)core->input_mask;
    if (id < 32u)
        return (core->input_mask & (uint16_t)(1u << id)) ? 1 : 0;
    return 0;
}

static bool cb_environment(unsigned cmd, void *data)
{
    emu_core_impl_t *core = g_active;
    if (!core)
        return false;
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: {
        struct retro_log_callback *log = data;
        if (!log)
            return false;
        log->log = log_cb;
        return true;
    }
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
        if (!data)
            return false;
        enum retro_pixel_format fmt = *(const enum retro_pixel_format *)data;
        if (fmt != RETRO_PIXEL_FORMAT_0RGB1555 &&
            fmt != RETRO_PIXEL_FORMAT_XRGB8888 &&
            fmt != RETRO_PIXEL_FORMAT_RGB565)
            return false;
        core->pixel_format = fmt;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        if (data)
            *(bool *)data = true;
        return true;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        if (!data)
            return false;
        *(const char **)data = core->system_dir;
        return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        if (!data)
            return false;
        *(const char **)data = core->save_dir;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE:
        /* No option UI in the first round: cores keep their built-in defaults. */
        return false;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
    case RETRO_ENVIRONMENT_SET_MEMORY_MAPS:
    case RETRO_ENVIRONMENT_SET_PERFORMANCE_LEVEL:
    case RETRO_ENVIRONMENT_SET_SUPPORT_ACHIEVEMENTS:
    case RETRO_ENVIRONMENT_SET_SERIALIZATION_QUIRKS:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_DISPLAY:
    case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_UPDATE_DISPLAY_CALLBACK:
    case RETRO_ENVIRONMENT_SET_FASTFORWARDING_OVERRIDE:
    case RETRO_ENVIRONMENT_SET_VARIABLE:
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        if (data)
            *(bool *)data = false;
        return true;
    case RETRO_ENVIRONMENT_GET_LANGUAGE:
        if (data)
            *(unsigned *)data = RETRO_LANGUAGE_ENGLISH;
        return true;
    case RETRO_ENVIRONMENT_GET_MESSAGE_INTERFACE_VERSION:
        if (data)
            *(unsigned *)data = 0;
        return true;
    case RETRO_ENVIRONMENT_SET_MESSAGE: {
        const struct retro_message *msg = data;
        if (msg && msg->msg)
            fprintf(stderr, "[emu-core] message: %s\n", msg->msg);
        return true;
    }
    case RETRO_ENVIRONMENT_SET_MESSAGE_EXT: {
        const struct retro_message_ext *msg = data;
        if (msg && msg->msg)
            fprintf(stderr, "[emu-core] message: %s\n", msg->msg);
        return true;
    }
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
        return true;
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
        if (!data)
            return false;
        core->av_info = *(const struct retro_system_av_info *)data;
        return true;
    case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS:
        return true;
    case RETRO_ENVIRONMENT_GET_TARGET_SAMPLE_RATE:
        /* Only QuickNES consumes this; GB/GBA keep their own power-of-two
         * rates and the app's fixed 48k output layer converts them. */
        if (!data)
            return false;
        *(unsigned *)data = 48000u;
        return true;
    case RETRO_ENVIRONMENT_SHUTDOWN:
        core->shutdown_requested = true;
        return true;
    /* Deliberately unsupported: audio/video mute control, target sample-rate
     * override, HW render, rumble, VFS, netplay, rumble/link, etc. Returning
     * false makes the core use its normal fallback/default path. */
    default:
        return false;
    }
}

static uint8_t *read_rom(const char *path, size_t *size_out, char *error,
                         size_t error_size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        set_error(error, error_size, "Cannot open ROM file: %s",
                  strerror(errno));
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        set_error(error, error_size, "Cannot seek ROM file");
        fclose(f);
        return NULL;
    }
    long length = ftell(f);
    if (length < 0 || fseek(f, 0, SEEK_SET) != 0) {
        set_error(error, error_size, "Cannot measure ROM file");
        fclose(f);
        return NULL;
    }
    if (length <= 0 || (unsigned long)length > EMU_CORE_MAX_ROM_BYTES) {
        set_error(error, error_size, "ROM size %ld is not supported (max %u)",
                  length, (unsigned)EMU_CORE_MAX_ROM_BYTES);
        fclose(f);
        return NULL;
    }
    uint8_t *data = malloc((size_t)length);
    if (!data) {
        set_error(error, error_size, "Out of memory for ROM (%ld bytes)",
                  length);
        fclose(f);
        return NULL;
    }
    size_t got = fread(data, 1, (size_t)length, f);
    fclose(f);
    if (got != (size_t)length) {
        set_error(error, error_size, "Short ROM read (%u of %ld bytes)",
                  (unsigned)got, length);
        free(data);
        return NULL;
    }
    *size_out = got;
    return data;
}

emu_core_t *emu_core_open(const emu_system_t *system, const char *core_path,
                          const char *rom_path, char *error,
                          size_t error_size)
{
    if (error && error_size)
        error[0] = '\0';
    if (!system || !core_path || !rom_path) {
        set_error(error, error_size, "Invalid core arguments");
        return NULL;
    }
    if (g_active) {
        set_error(error, error_size, "Another emulator core is already active");
        return NULL;
    }

    emu_core_impl_t *core = calloc(1, sizeof(*core));
    if (!core) {
        set_error(error, error_size, "Out of memory for core state");
        return NULL;
    }
    core->system = system;
    core->pixel_format = RETRO_PIXEL_FORMAT_0RGB1555;
    strcpy(core->system_dir, "/tmp");
    strcpy(core->save_dir, "/tmp");
    core->frame_stride = EMU_CORE_FRAME_CAP_W;
    core->frame = malloc((size_t)EMU_CORE_FRAME_CAP_W *
                         EMU_CORE_FRAME_CAP_H * sizeof(uint16_t));
    if (!core->frame) {
        set_error(error, error_size, "Out of memory for frame buffer");
        free(core);
        return NULL;
    }

    core->handle = dlopen(core_path, RTLD_NOW | RTLD_LOCAL);
    if (!core->handle) {
        const char *dlerr = dlerror();
        set_error(error, error_size, "Cannot load core %s: %s", core_path,
                  dlerr ? dlerr : "unknown error");
        free(core->frame);
        free(core);
        return NULL;
    }
    g_active = core;

    bool missing = false;
    EMU_CORE_SYM(core, api_version, "retro_api_version", true);
    EMU_CORE_SYM(core, init, "retro_init", true);
    EMU_CORE_SYM(core, deinit, "retro_deinit", true);
    EMU_CORE_SYM(core, set_environment, "retro_set_environment", true);
    EMU_CORE_SYM(core, set_video_refresh, "retro_set_video_refresh", true);
    EMU_CORE_SYM(core, set_audio_sample, "retro_set_audio_sample", true);
    EMU_CORE_SYM(core, set_audio_sample_batch, "retro_set_audio_sample_batch",
                 true);
    EMU_CORE_SYM(core, set_input_poll, "retro_set_input_poll", true);
    EMU_CORE_SYM(core, set_input_state, "retro_set_input_state", true);
    EMU_CORE_SYM(core, set_controller_port_device,
                 "retro_set_controller_port_device", false);
    EMU_CORE_SYM(core, get_system_info, "retro_get_system_info", true);
    EMU_CORE_SYM(core, get_system_av_info, "retro_get_system_av_info", true);
    EMU_CORE_SYM(core, load_game, "retro_load_game", true);
    EMU_CORE_SYM(core, unload_game, "retro_unload_game", true);
    EMU_CORE_SYM(core, run, "retro_run", true);
    EMU_CORE_SYM(core, reset, "retro_reset", true);
    if (missing) {
        set_error(error, error_size, "Core is missing required libretro symbols");
        goto fail;
    }
    if (core->api_version() != RETRO_API_VERSION) {
        set_error(error, error_size, "Unsupported core API version %u",
                  core->api_version());
        goto fail;
    }

    core->set_environment(cb_environment);
    core->set_video_refresh(cb_video_refresh);
    core->set_audio_sample(cb_audio_sample);
    core->set_audio_sample_batch(cb_audio_sample_batch);
    core->set_input_poll(cb_input_poll);
    core->set_input_state(cb_input_state);
    core->init();
    core->initialized = true;

    struct retro_system_info sys_info;
    memset(&sys_info, 0, sizeof(sys_info));
    core->get_system_info(&sys_info);
    core->sys_info = sys_info;

    struct retro_game_info game_info;
    memset(&game_info, 0, sizeof(game_info));
    game_info.path = rom_path;
    if (sys_info.need_fullpath) {
        /* Some cores (gpSP) open the path themselves, for example to derive
         * save/BIOS sibling paths. Still bound-check the regular file; do not
         * keep a second full copy in RAM. */
        struct stat st;
        if (!rom_path || stat(rom_path, &st) != 0 || !S_ISREG(st.st_mode)) {
            set_error(error, error_size, "Cannot open ROM file: %s",
                      strerror(errno));
            goto fail;
        }
        if (st.st_size <= 0 ||
            (unsigned long long)st.st_size > EMU_CORE_MAX_ROM_BYTES) {
            set_error(error, error_size,
                      "ROM size %llu is not supported (max %u)",
                      (unsigned long long)st.st_size,
                      (unsigned)EMU_CORE_MAX_ROM_BYTES);
            goto fail;
        }
        FILE *probe = fopen(rom_path, "rb");
        if (!probe) {
            set_error(error, error_size, "Cannot open ROM file: %s",
                      strerror(errno));
            goto fail;
        }
        fclose(probe);
    } else {
        core->rom = read_rom(rom_path, &core->rom_size, error, error_size);
        if (!core->rom)
            goto fail;
        game_info.data = core->rom;
        game_info.size = core->rom_size;
    }
    if (!core->load_game(&game_info)) {
        set_error(error, error_size, "Core rejected this ROM (%s)",
                  sys_info.library_name ? sys_info.library_name : "unknown core");
        goto fail;
    }
    core->game_loaded = true;

    memset(&core->av_info, 0, sizeof(core->av_info));
    core->get_system_av_info(&core->av_info);
    if (core->set_controller_port_device)
        core->set_controller_port_device(0, RETRO_DEVICE_JOYPAD);
    return (emu_core_t *)core;

fail:
    emu_core_close((emu_core_t *)core);
    return NULL;
}

void emu_core_close(emu_core_t *opaque)
{
    emu_core_impl_t *core = (emu_core_impl_t *)opaque;
    if (!core)
        return;
    if (g_active == core)
        g_active = NULL;
    if (core->handle) {
        if (core->game_loaded && core->unload_game)
            core->unload_game();
        if (core->initialized && core->deinit)
            core->deinit();
        dlclose(core->handle);
    }
    free(core->rom);
    free(core->frame);
    free(core);
}

uint16_t emu_core_map_buttons(const emu_core_t *opaque,
                              uint16_t virtual_buttons)
{
    const emu_core_impl_t *core = (const emu_core_impl_t *)opaque;
    uint16_t retro_mask = 0;
    if (!core || !core->system)
        return 0;
    virtual_buttons &= core->system->buttons;
    for (unsigned i = 0; i < EMU_BUTTON_COUNT; ++i) {
        if (virtual_buttons & EMU_BUTTON_BIT(i)) {
            unsigned id = core->system->retro_id[i];
            if (id < 16u)
                retro_mask |= (uint16_t)(1u << id);
        }
    }
    return retro_mask;
}

void emu_core_run(emu_core_t *opaque, uint16_t virtual_buttons)
{
    emu_core_impl_t *core = (emu_core_impl_t *)opaque;
    if (!core || !core->game_loaded)
        return;
    core->input_mask = emu_core_map_buttons(opaque, virtual_buttons);
    core->run();
    core->frames_run++;
}

void emu_core_reset(emu_core_t *opaque)
{
    emu_core_impl_t *core = (emu_core_impl_t *)opaque;
    if (!core || !core->game_loaded)
        return;
    core->input_mask = 0;
    core->reset();
}

void emu_core_set_audio_sink(emu_core_t *opaque, emu_core_audio_sink_t sink,
                             void *userdata)
{
    emu_core_impl_t *core = (emu_core_impl_t *)opaque;
    if (!core)
        return;
    core->audio_sink = sink;
    core->audio_userdata = userdata;
}

double emu_core_audio_rate(const emu_core_t *opaque)
{
    const emu_core_impl_t *core = (const emu_core_impl_t *)opaque;
    return core ? core->av_info.timing.sample_rate : 0.0;
}

const uint16_t *emu_core_frame(const emu_core_t *opaque, int *width, int *height,
                               int *stride)
{
    const emu_core_impl_t *core = (const emu_core_impl_t *)opaque;
    if (!core)
        return NULL;
    if (width)
        *width = core->have_frame ? core->frame_w : 0;
    if (height)
        *height = core->have_frame ? core->frame_h : 0;
    if (stride)
        *stride = core->frame_stride;
    return core->frame;
}

double emu_core_fps(const emu_core_t *opaque)
{
    const emu_core_impl_t *core = (const emu_core_impl_t *)opaque;
    if (!core)
        return 0.0;
    return core->av_info.timing.fps;
}

uint64_t emu_core_run_count(const emu_core_t *opaque)
{
    const emu_core_impl_t *core = (const emu_core_impl_t *)opaque;
    return core ? core->frames_run : 0;
}

uint64_t emu_core_audio_frame_count(const emu_core_t *opaque)
{
    const emu_core_impl_t *core = (const emu_core_impl_t *)opaque;
    return core ? core->audio_frames : 0;
}

unsigned emu_core_video_format(const emu_core_t *opaque)
{
    const emu_core_impl_t *core = (const emu_core_impl_t *)opaque;
    return core ? (unsigned)core->pixel_format : 999u;
}
