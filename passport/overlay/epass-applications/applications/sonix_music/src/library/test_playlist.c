#define _POSIX_C_SOURCE 200809L
#include "library.h"
#include <assert.h>
#include <sys/stat.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
    assert(!mkdir("music", 0755));
    char *tracks[] = {"music/a.mp3", "music/J/雪.flac", "music/#song.wav"};
    music_library_t lib = {.root = "music", .tracks = tracks, .count = 3};
    FILE *f = fopen("music/旅行.M3U", "w");
    assert(f);
    fputs("\xef\xbb\xbf#EXTM3U\r\nJ\\雪.flac\r\n./a.mp3\nmissing\n../out\n"
          "https://example.org/\na.mp3\n./#song.wav\n", f);
    assert(!fclose(f));
    assert(!symlink("旅行.M3U","music/link.m3u8"));
    music_group_list_t groups;
    music_index_list_t items, check;
    assert(music_groups_build(&lib,MUSIC_GROUP_PLAYLIST,&groups) && groups.count == 1);
    assert(music_filter_group(&lib,MUSIC_GROUP_PLAYLIST,groups.entries[0].name,&items));
    assert(items.count == 4 && items.indices[0] == 1 && !items.indices[1] &&
           !items.indices[2] && items.indices[3] == 2);
    assert(music_save_playlist(&lib,&items) == 1);
    assert(music_save_playlist(&lib,&items) == 2);
    assert(!music_filter_group(&lib,MUSIC_GROUP_PLAYLIST,"link.m3u8",&check));
    assert(music_filter_group(&lib,MUSIC_GROUP_PLAYLIST,"Queue-0001.m3u8",&check));
    assert(check.count == items.count);
    for (size_t i=0;i<check.count;i++) assert(items.indices[i] == check.indices[i]);
    music_index_list_close(&check);
    music_index_list_close(&items);
    music_groups_close(&groups);
    puts("PASS local M3U/M3U8 order, BOM, duplicate, missing, symlink and export");
}
