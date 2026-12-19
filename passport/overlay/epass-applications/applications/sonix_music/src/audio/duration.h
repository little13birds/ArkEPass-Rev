#pragma once

#include <stddef.h>

/* Fast MP3 duration estimate. Uses Xing/VBRI frame counts where present,
 * otherwise file size and first frame bitrate. Returns 0 if unknown. */
unsigned music_mp3_duration(const char *path);
unsigned music_ogg_duration(const char *path);

/* Extract source audio format & average bitrate strings for Track Details. */
void music_track_format_info(const char *path, unsigned duration_sec,
                             char *format_out, size_t format_cap,
                             char *bitrate_out, size_t bitrate_cap);
