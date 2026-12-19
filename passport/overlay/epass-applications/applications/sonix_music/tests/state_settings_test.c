#define _POSIX_C_SOURCE 200809L
#include "state.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void)
{
    char directory[] = "/tmp/sonix-settings-XXXXXX";
    assert(mkdtemp(directory));
    sonix_state_t saved, loaded;
    sonix_state_init(&saved, directory);
    saved.volume = 23;
    saved.play_mode = PLAY_MODE_SHUFFLE_REPEAT;
    saved.force_16bit = true;
    assert(sonix_state_save_cfg(&saved));
    sonix_state_init(&loaded, directory);
    sonix_state_load(&loaded);
    assert(loaded.volume == 23);
    assert(loaded.play_mode == PLAY_MODE_SHUFFLE_REPEAT);
    assert(loaded.force_16bit);
    sonix_state_free(&saved);
    sonix_state_free(&loaded);
    char path[320];
    snprintf(path, sizeof(path), "%s/state.cfg", directory);
    remove(path);
    remove(directory);
    return 0;
}
