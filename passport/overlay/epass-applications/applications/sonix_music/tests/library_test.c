#define _POSIX_C_SOURCE 200809L
#include "library.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void touch(const char *path)
{
    FILE *file = fopen(path, "wb");
    assert(file);
    fclose(file);
}

int main(void)
{
    char root[] = "/tmp/sonix-library-XXXXXX";
    assert(mkdtemp(root));
    char path[512], outside[512];
    snprintf(path, sizeof(path), "%s/Album", root);
    assert(mkdir(path, 0700) == 0);
    snprintf(path, sizeof(path), "%s/Album/one.mp3", root);
    touch(path);
    snprintf(path, sizeof(path), "%s/two.flac", root);
    touch(path);
    snprintf(outside, sizeof(outside), "%s/outside.mp3", root);
    touch(outside);
    snprintf(path, sizeof(path), "%s/link", root);
    assert(symlink("/tmp", path) == 0);

    music_library_t library = {0};
    assert(music_library_open(&library, root, NULL));
    assert(library.count == 3);
    music_browser_t browser = {0};
    assert(music_browser_open(&library, root, &browser));
    assert(browser.count == 3);
    assert(browser.entries[0].is_dir);
    assert(!strcmp(browser.entries[0].name, "Album"));
    music_browser_close(&browser);
    snprintf(path, sizeof(path), "%s/Album", root);
    assert(music_browser_open(&library, path, &browser));
    assert(browser.count == 1);
    assert(!browser.entries[0].is_dir);
    assert(!strcmp(browser.entries[0].name, "one.mp3"));
    music_browser_close(&browser);
    music_library_close(&library);
    return 0;
}
