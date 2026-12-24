#pragma once

/* Music's private data lives inside the music root as a hidden directory.
 * epass_catalog skips dot entries, so these files are never indexed. */
#define SONIX_DATA_DIR "/sd/music/.sonix_music"
