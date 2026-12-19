#define _POSIX_C_SOURCE 200809L
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "epass_storage.h"
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static bool video(const char *name)
{
    const char *ext = strrchr(name, '.');
    return ext && !strcasecmp(ext, ".mp4");
}
int main(void)
{
    char tmp[] = "/tmp/epass-files-XXXXXX", path[4096];
    assert(mkdtemp(tmp) && chdir(tmp) == 0);
    epass_files_t list = {0};
    assert(epass_files_scan(&list, ".", video) && !list.count);
    assert(epass_replace_file("B.mp4", "123", 3));
    assert(epass_replace_file("a.MP4", "1234", 4));
    assert(epass_replace_file(".hide.mp4", "", 0));
    assert(epass_replace_file("skip.txt", "", 0));
    assert(!mkdir("dir.mp4", 0700));
    assert(!symlink("a.MP4", "link.mp4"));
    assert(epass_files_scan(&list, ".", video) && list.count == 2);
    assert(!strcmp(list.names[0], "a.MP4") && !strcmp(list.names[1], "B.mp4"));
    assert(!epass_files_scan(&list, "absent", video) && list.count == 2);
    epass_files_clear(&list);
    assert(!list.names && !list.count);
    assert(!epass_replace_file("dir.mp4", "x", 1));
    assert(epass_replace_file("B.mp4", "ok", 2));
    FILE *f = fopen("B.mp4", "rb");
    assert(f && fgetc(f) == 'o' && fgetc(f) == 'k' && fgetc(f) == EOF);
    fclose(f);
    assert(!epass_app_resource(path, sizeof path, "../outside"));
    assert(epass_app_resource(path, sizeof path, "font.otf") && strstr(path, "/font.otf"));
    unlink("B.mp4");
    unlink("a.MP4");
    unlink("link.mp4");
    unlink(".hide.mp4");
    unlink("skip.txt");
    assert(!rmdir("dir.mp4") && !chdir("/") && !rmdir(tmp));
    puts("storage tests passed");
}
