#define _POSIX_C_SOURCE 200809L
#include "library.h"
#include "epass_cue.h"
#include "state.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int main(void)
{
    assert(!mkdir("album",0700));
    FILE *f=fopen("album/disc.flac","wb");
    assert(f);fputs("fixture",f);assert(!fclose(f));
    f=fopen("album/edition.cue","wb");
    assert(f);
    fputs("PERFORMER \"Artist\"\nTITLE \"Album\"\nFILE \"disc.flac\" WAVE\n"
          "TRACK 01 AUDIO\nTITLE \"Track One\"\nINDEX 01 00:00:00\n"
          "TRACK 02 AUDIO\nTITLE \"Track Two\"\nINDEX 01 00:01:37\n"
          "TRACK 03 AUDIO\nTITLE \"Track Three\"\nINDEX 01 00:03:00\n",f);
    assert(!fclose(f));
    music_library_t lib;
    assert(music_library_open(&lib,"album",NULL));
    assert(lib.count==4);
    ssize_t physical=music_library_find_path(&lib,"album/disc.flac");
    ssize_t virtual=music_library_find_path(&lib,"album/edition.cue/02");
    assert(physical>=0 && virtual>=0 && physical!=virtual);
    sonix_tags_t tags;
    assert(music_library_copy_track(&lib,virtual,NULL,0,&tags) &&
           !strcmp(tags.title,"Track Two") && tags.track_number==2);
    assert(lib.tags[physical].cue_whole);
    epass_cue_ref_t ref;
    assert(epass_cue_ref_resolve("album/edition.cue/02",&ref) &&
           !strcmp(ref.audio,"album/disc.flac") && ref.start_frame==112 && ref.end_frame==225);
    music_index_list_t all={0};
    assert(music_filter_all(&lib,&all) && all.count==3);
    music_index_list_close(&all);
    music_browser_t browser={0};
    assert(music_browser_open(&lib,"album/edition.cue",&browser) && browser.count==4);
    assert(browser.entries[0].whole_cue && browser.entries[0].track_index==(size_t)physical);
    music_browser_close(&browser);
    assert(music_cue_whole_index(&lib,"album/edition.cue")==physical);
    char pl[128];
    assert(music_playlist_create_empty(&lib,"CueTest",pl,sizeof pl));
    assert(music_playlist_add_track(&lib,pl,(size_t)physical));
    assert(music_playlist_add_track(&lib,pl,(size_t)virtual));
    assert(music_filter_group(&lib,MUSIC_GROUP_PLAYLIST,pl,&all) && all.count==2 &&
           all.indices[0]==(size_t)physical && all.indices[1]==(size_t)virtual);
    music_index_list_close(&all);
    sonix_state_t state;
    sonix_state_init(&state,"prefs");
    assert(sonix_state_toggle_fav(&state,"album/disc.flac"));
    assert(sonix_state_toggle_fav(&state,"album/edition.cue/02"));
    assert(sonix_state_is_fav(&state,"album/disc.flac") &&
           sonix_state_is_fav(&state,"album/edition.cue/02"));
    sonix_state_free(&state);
    music_library_close(&lib);
    assert(!mkdir("recordings",0700));
    FILE *one=fopen("recordings/REC_0001.wav","wb"), *two=fopen("recordings/REC_0002.wav","wb");
    assert(one && two);fputs("one",one);fputs("two",two);fclose(one);fclose(two);
    unsigned marks[]={1500,3120},loaded[8];
    assert(epass_cue_recording_save("recordings/REC_0001.wav",marks,2));
    assert(epass_cue_recording_load("recordings/REC_0001.wav",5000,loaded,8)==2);
    assert(loaded[0]>=1493 && loaded[0]<=1507 && loaded[1]==3120);
    assert(music_library_open_recordings(&lib,"recordings") && lib.count==2);
    assert(music_library_find_path(&lib,"recordings/REC_0001.wav")>=0);
    assert(music_library_find_path(&lib,"recordings/REC_0001.cue/01")<0);
    music_library_close(&lib);
    puts("PASS: isolated recorder queue only contains physical WAV files, shared CUE marker roundtrip");
    puts("PASS: virtual CUE index, whole object, logical folder, playlist and favorite identities");
}
