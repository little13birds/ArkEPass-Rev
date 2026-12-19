#ifndef PASSPORT_MUSIC_DEBUG_H
#define PASSPORT_MUSIC_DEBUG_H

#include "audio.h"

#include <stddef.h>

enum { MUSIC_DEBUG_PAGES = 4 };

const char *music_debug_title(unsigned page);
const char *music_debug_hint(unsigned page);
void music_debug_format(const music_audio_t *audio, int codec_card, unsigned page,
                        char *out, size_t out_size);

#endif
