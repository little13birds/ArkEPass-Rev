#define _POSIX_C_SOURCE 200809L
#include "library_db.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned reads;
void sonix_tags_read(const char *path, sonix_tags_t *out)
{
    (void)path;
    memset(out, 0, sizeof(*out));
    snprintf(out->title, sizeof(out->title), "parsed-%u", ++reads);
    out->has_tags = true;
}

int main(void)
{
    char dir[] = "/tmp/sonix-db-test-XXXXXX";
    assert(mkdtemp(dir));
    char db_path[256], song[256];
    snprintf(db_path, sizeof(db_path), "%s/library.sqlite", dir);
    snprintf(song, sizeof(song), "%s/song.mp3", dir);
    FILE *f = fopen(song, "wb");
    assert(f);
    fputs("a", f);
    fclose(f);
    bool rebuilt = false;
    unsigned removed = 0;
    sonix_tags_t tags;
    music_db_t *db = music_db_open(db_path, &rebuilt);
    assert(db && rebuilt && music_db_begin(db));
    assert(music_db_track(db, song, &tags) && !strcmp(tags.title, "parsed-1"));
    assert(music_db_finish(db, &removed) && removed == 0);
    music_db_close(db);

    db = music_db_open(db_path, &rebuilt);
    assert(db && music_db_begin(db));
    assert(music_db_track(db, song, &tags) && !strcmp(tags.title, "parsed-1") && reads == 1);
    assert(music_db_finish(db, &removed) && removed == 0);
    music_db_close(db);

    f = fopen(song, "ab");
    assert(f);
    fputs("changed", f);
    fclose(f);
    db = music_db_open(db_path, &rebuilt);
    assert(db && music_db_begin(db));
    assert(music_db_track(db, song, &tags) && !strcmp(tags.title, "parsed-2"));
    assert(music_db_finish(db, &removed));
    music_db_close(db);

    db = music_db_open(db_path, &rebuilt);
    assert(db && music_db_begin(db));
    assert(music_db_finish(db, &removed) && removed == 1);
    music_db_close(db);
    f = fopen(db_path, "wb");
    assert(f);
    assert(fputs("broken index", f) >= 0);
    fclose(f);
    db = music_db_open(db_path, &rebuilt);
    assert(db && rebuilt && music_db_begin(db));
    assert(music_db_track(db, song, &tags) && !strcmp(tags.title, "parsed-3"));
    assert(music_db_finish(db, &removed) && removed == 0);
    music_db_close(db);
    unlink(song);
    unlink(db_path);
    rmdir(dir);
    puts("library_db_test passed");
    return 0;
}
