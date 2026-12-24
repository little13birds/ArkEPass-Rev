#include "epass_cue.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void fixture(const char *text)
{
    FILE *f=fopen("cue-test-fixture.cue","wb");
    assert(f);
    assert(fwrite(text,1,strlen(text),f)==strlen(text));
    assert(!fclose(f));
}

int main(void)
{
    epass_cue_t *cue=calloc(1,sizeof *cue);
    assert(cue);
    fixture("\xef\xbb\xbf" "PERFORMER \"Artist\"\nTITLE \"Album\"\n"
            "FILE \"REC_0001.wav\" WAVE\n"
            "TRACK 01 AUDIO\nTITLE \"Start\"\nINDEX 01 00:00:00\n"
            "TRACK 02 AUDIO\nTITLE \"Mark 1\"\nINDEX 00 00:01:00\nINDEX 01 00:02:37\n"
            "FILE other.wav WAVE\nTRACK 03 AUDIO\nINDEX 01 00:00:00\n");
    assert(epass_cue_read("cue-test-fixture.cue",cue));
    assert(cue->count==3 && epass_cue_ms(cue->tracks[1].frame)==2493);
    assert(!strcmp(cue->tracks[2].file,"other.wav") && !strcmp(cue->tracks[2].performer,"Artist"));
    fixture("FILE \"../escape.wav\" WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:00\n");
    assert(!epass_cue_read("cue-test-fixture.cue",cue) && !cue->count);
    fixture("FILE x.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:00:75\n");
    assert(!epass_cue_read("cue-test-fixture.cue",cue));
    fixture("FILE x.wav WAVE\nTRACK 01 AUDIO\nINDEX 01 00:10:00\n"
            "TRACK 02 AUDIO\nINDEX 01 00:09:00\n");
    assert(!epass_cue_read("cue-test-fixture.cue",cue));
    assert(!remove("cue-test-fixture.cue"));
    free(cue);
    puts("PASS: UTF-8 BOM, multi-file, INDEX 00/01, invalid time, traversal, reversed index");
}
