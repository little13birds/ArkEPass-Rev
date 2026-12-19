#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdatomic.h>

#ifndef REC_DIR
#define REC_DIR "/sd/recordings"
#endif
enum {
    MODE,
    RATE,
    GAIN,
    CHANNEL,
    FILTER,
    AGC,
    LIMIT,
    TIMER,
    DARK,
    SPLIT,
    DELAY,
    PREROLL,
    OPTION_COUNT
};
typedef struct {
    int value[OPTION_COUNT];
} Settings;
extern const int rates[], minutes[], seconds[], cutoffs[];
extern const int counts[];
extern const Settings presets[];
typedef struct {
    char riff[4];
    uint32_t size;
    char wave[8];
    uint32_t fmt_size;
    uint16_t pcm, channels;
    uint32_t rate, bytes_sec;
    uint16_t align, bits;
    char data[4];
    uint32_t bytes;
} Header;
typedef struct {
    unsigned id, samples, rate;
} Clip;
typedef struct {
    FILE *file;
    unsigned id, samples, rate;
} Writer;
typedef struct {
    unsigned samples, rate, bars, peak[2], id;
    unsigned pre_samples, silent, clipped;
    uint8_t wave[128];
    const char *error;
    bool done;
} Meter;
typedef enum { PREVIEW, RECORD, PLAY } Operation;
extern atomic_int gain_db, volume, seek_seconds;
extern atomic_bool paused;
void prime_audio(Settings settings);
void shutdown_audio(void);
void start_audio(Operation op, Settings settings, Clip clip);
void stop_audio(bool discard);
Meter snapshot(void);
bool card_ready(void);
unsigned recover(void);
void save_settings(const Settings *settings);
void load_settings(Settings *settings);
unsigned remaining(int rate);
bool begin_file(Writer *writer, unsigned rate);
bool append_file(Writer *writer, const int16_t *data, unsigned n);
bool finish_file(Writer *writer, bool discard);
int list_files(Clip **clips);
bool delete_clip(unsigned id);
FILE *open_clip(Clip *clip);
