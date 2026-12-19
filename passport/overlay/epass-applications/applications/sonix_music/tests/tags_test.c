#define _POSIX_C_SOURCE 200809L
#include "library.h"
#include "lyrics.h"
#include "state.h"
#include "tags.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void write_id3v23_mp3(const char *path)
{
    /* Minimal ID3v2.3 tag with TIT2 (UTF-16LE BOM), TPE1 (ISO-8859-1), TALB (UTF-16LE), TYER, TCON */
    uint8_t buf[256] = {0};
    size_t p = 10;

    /* TIT2: enc=1 BOM(FF FE) "Hi"(0048 0069) */
    const uint8_t tit2[] = {'T','I','T','2', 0,0,0,7, 0,0, 1, 0xff,0xfe, 'H',0, 'i',0};
    memcpy(buf + p, tit2, sizeof(tit2));
    p += sizeof(tit2);

    /* TPE1: enc=0 "Aki" */
    const uint8_t tpe1[] = {'T','P','E','1', 0,0,0,4, 0,0, 0, 'A','k','i'};
    memcpy(buf + p, tpe1, sizeof(tpe1));
    p += sizeof(tpe1);

    /* TALB: enc=0 "Sky" */
    const uint8_t talb[] = {'T','A','L','B', 0,0,0,4, 0,0, 0, 'S','k','y'};
    memcpy(buf + p, talb, sizeof(talb));
    p += sizeof(talb);

    /* TYER: enc=0 "2026" */
    const uint8_t tyer[] = {'T','Y','E','R', 0,0,0,5, 0,0, 0, '2','0','2','6'};
    memcpy(buf + p, tyer, sizeof(tyer));
    p += sizeof(tyer);

    /* TCON: enc=0 "(17)" -> Rock */
    const uint8_t tcon[] = {'T','C','O','N', 0,0,0,5, 0,0, 0, '(','1','7',')'};
    memcpy(buf + p, tcon, sizeof(tcon));
    p += sizeof(tcon);

    uint32_t sz = (uint32_t)(p - 10);
    buf[0] = 'I'; buf[1] = 'D'; buf[2] = '3';
    buf[3] = 3;   buf[4] = 0;   buf[5] = 0;
    buf[6] = (uint8_t)((sz >> 21) & 0x7f);
    buf[7] = (uint8_t)((sz >> 14) & 0x7f);
    buf[8] = (uint8_t)((sz >> 7) & 0x7f);
    buf[9] = (uint8_t)(sz & 0x7f);

    FILE *fp = fopen(path, "wb");
    assert(fp);
    assert(fwrite(buf, 1, p, fp) == p);
    fclose(fp);
}

static void write_flac_vorbis(const char *path)
{
    static const char c0[] = "TITLE=Star";
    static const char c1[] = "ARTIST=Noa";
    static const char c2[] = "ALBUM=Night";
    static const char c3[] = "DATE=2025-08-01";
    static const char c4[] = "REPLAYGAIN_TRACK_GAIN=-6.5 dB";
    static const char c5[] = "REPLAYGAIN_TRACK_PEAK=0.95";
    const char *comments[] = {c0, c1, c2, c3, c4, c5};

    uint8_t block[512] = {0};
    size_t bp = 0;
    /* vendor len = 0 */
    bp += 4;
    /* comment count = 6 */
    block[bp++] = 6; block[bp++] = 0; block[bp++] = 0; block[bp++] = 0;
    for (int i = 0; i < 6; ++i) {
        uint32_t l = (uint32_t)strlen(comments[i]);
        block[bp++] = (uint8_t)(l & 0xff);
        block[bp++] = (uint8_t)((l >> 8) & 0xff);
        block[bp++] = (uint8_t)((l >> 16) & 0xff);
        block[bp++] = (uint8_t)((l >> 24) & 0xff);
        memcpy(block + bp, comments[i], l);
        bp += l;
    }

    uint8_t hdr[8] = {
        'f','L','a','C',
        0x84,
        (uint8_t)((bp >> 16) & 0xff),
        (uint8_t)((bp >> 8) & 0xff),
        (uint8_t)(bp & 0xff),
    };
    FILE *fp = fopen(path, "wb");
    assert(fp);
    assert(fwrite(hdr, 1, 8, fp) == 8);
    assert(fwrite(block, 1, bp, fp) == bp);
    fclose(fp);
}

static void write_wav_info(const char *path)
{
    uint8_t wav[64] = {
        'R','I','F','F', 44,0,0,0, 'W','A','V','E',
        'L','I','S','T', 32,0,0,0, 'I','N','F','O',
        'I','N','A','M', 6,0,0,0, 'W','a','v','e',0,0,
        'I','A','R','T', 6,0,0,0, 'M','i','k','u',0,0,
    };
    FILE *fp = fopen(path, "wb");
    assert(fp);
    assert(fwrite(wav, 1, 52, fp) == 52);
    fclose(fp);
}

int main(void)
{
    char dir[] = "/tmp/sonix-tags-XXXXXX";
    assert(mkdtemp(dir));
    char mp3[256], flac[256], wav[256], state_dir[256];
    snprintf(mp3, sizeof(mp3), "%s/a.mp3", dir);
    snprintf(flac, sizeof(flac), "%s/b.flac", dir);
    snprintf(wav, sizeof(wav), "%s/c.wav", dir);
    snprintf(state_dir, sizeof(state_dir), "%s/.state", dir);

    write_id3v23_mp3(mp3);
    write_flac_vorbis(flac);
    write_wav_info(wav);

    sonix_tags_t t = {0};
    sonix_tags_read(mp3, &t);
    assert(t.has_tags);
    assert(!strcmp(t.title, "Hi"));
    assert(!strcmp(t.artist, "Aki"));
    assert(!strcmp(t.album, "Sky"));
    assert(t.year == 2026);
    assert(!strcmp(t.genre, "Rock"));

    sonix_tags_read(flac, &t);
    assert(t.has_tags);
    assert(!strcmp(t.title, "Star"));
    assert(!strcmp(t.artist, "Noa"));
    assert(!strcmp(t.album, "Night"));
    assert(t.year == 2025);
    assert(t.has_rg);
    assert(fabsf(t.rg_gain_db - (-6.5f)) < 0.01f);
    assert(fabsf(t.rg_peak - 0.95f) < 0.01f);

    /* Minimal OggS page containing a Vorbis comment header */
    {
        char ogg[256];
        snprintf(ogg, sizeof(ogg), "%s/d.ogg", dir);
        const char *c0 = "TITLE=Vorbis";
        const char *c1 = "ARTIST=Ogg";
        const char *c2 = "REPLAYGAIN_TRACK_GAIN=-3.25 dB";
        uint8_t pkt[256] = {0};
        size_t pp = 0;
        pkt[pp++] = 3;
        memcpy(pkt + pp, "vorbis", 6); pp += 6;
        pp += 4; /* vendor len = 0 */
        pkt[pp++] = 3; pp += 3; /* 3 comments */
        const char *cs[3] = {c0, c1, c2};
        for (int i = 0; i < 3; ++i) {
            uint32_t l = (uint32_t)strlen(cs[i]);
            pkt[pp++] = (uint8_t)(l & 0xff);
            pkt[pp++] = (uint8_t)((l >> 8) & 0xff);
            pkt[pp++] = (uint8_t)((l >> 16) & 0xff);
            pkt[pp++] = (uint8_t)((l >> 24) & 0xff);
            memcpy(pkt + pp, cs[i], l);
            pp += l;
        }
        uint8_t ogg_hdr[28] = {
            'O','g','g','S', 0, 0,
            0,0,0,0, 0,0,0,0, 1,0,0,0, 0,0,0,0, 0,0,0,0,
            1, (uint8_t)pp
        };
        FILE *fp = fopen(ogg, "wb");
        assert(fp);
        assert(fwrite(ogg_hdr, 1, 28, fp) == 28);
        assert(fwrite(pkt, 1, pp, fp) == pp);
        fclose(fp);

        sonix_tags_read(ogg, &t);
        assert(t.has_tags);
        assert(!strcmp(t.title, "Vorbis"));
        assert(!strcmp(t.artist, "Ogg"));
        assert(t.has_rg);
        assert(fabsf(t.rg_gain_db - (-3.25f)) < 0.01f);
        remove(ogg);
    }

    /* LRC lyrics parsing & time lookup */
    {
        char lrc[256];
        snprintf(lrc, sizeof(lrc), "%s/b.lrc", dir);
        FILE *fp = fopen(lrc, "wb");
        assert(fp);
        fputs("[ar:Noa]\n[offset:500]\n[00:01.00]First\n[00:05.50]Second\n", fp);
        fclose(fp);

        lyrics_t lyr = {0};
        assert(lyrics_load(flac, "Star", &lyr));
        assert(lyr.synced);
        assert(lyr.count == 2);
        assert(lyrics_line_at(&lyr, 400) == -1);
        assert(lyrics_line_at(&lyr, 500) == 0);
        assert(!strcmp(lyr.lines[0].text, "First"));
        assert(lyrics_line_at(&lyr, 5000) == 1);
        assert(!strcmp(lyr.lines[1].text, "Second"));
        lyrics_free(&lyr);
        remove(lrc);

        /* GBK mixed Chinese + Japanese kana LRC (e.g. "怪物 - YOASOBI (ヨアソビ)") */
        const uint8_t gbk_lrc[] = {
            '[','t','i',':', 0xB9,0xD6,0xCE,0xEF, ']', '\r', '\n',
            '[','0','0',':','0','0','.','0','0','0',']',
            0xB9,0xD6,0xCE,0xEF,' ','-',' ','Y','O','A','S','O','B','I',' ',
            '(', 0xA5,0xE8,0xA5,0xA2,0xA5,0xBD,0xA5,0xD3, ')', '\r', '\n'
        };
        fp = fopen(lrc, "wb");
        assert(fp);
        assert(fwrite(gbk_lrc, 1, sizeof(gbk_lrc), fp) == sizeof(gbk_lrc));
        fclose(fp);
        assert(lyrics_load(flac, "Star", &lyr));
        assert(lyr.synced);
        assert(lyr.count == 1);
        assert(!strcmp(lyr.lines[0].text, "\xE6\x80\xAA\xE7\x89\xA9 - YOASOBI (\xE3\x83\xA8\xE3\x82\xA2\xE3\x82\xBD\xE3\x83\x93)"));
        lyrics_free(&lyr);
        remove(lrc);

        /* Shift-JIS LRC ("怪物" in CP932: 0x89 0xF6 0x95 0xA8, "ヨアソビ" in CP932: 0x83 0x88 0x83 0x41 0x83 0x5C 0x83 0x72) */
        const uint8_t sjis_lrc[] = {
            '[','0','0',':','0','1','.','0','0',']',
            0x89,0xF6,0x95,0xA8,' ',0x83,0x88,0x83,0x41,0x83,0x5C,0x83,0x72,'\n'
        };
        fp = fopen(lrc, "wb");
        assert(fp);
        assert(fwrite(sjis_lrc, 1, sizeof(sjis_lrc), fp) == sizeof(sjis_lrc));
        fclose(fp);
        assert(lyrics_load(flac, "Star", &lyr));
        assert(lyr.count == 1);
        assert(!strcmp(lyr.lines[0].text, "\xE6\x80\xAA\xE7\x89\xA9 \xE3\x83\xA8\xE3\x82\xA2\xE3\x82\xBD\xE3\x83\x93"));
        lyrics_free(&lyr);
        remove(lrc);
    }

    sonix_tags_read(wav, &t);
    assert(t.has_tags);
    assert(!strcmp(t.title, "Wave"));
    assert(!strcmp(t.artist, "Miku"));

    music_library_t lib = {0};
    assert(music_library_open(&lib, dir, NULL));
    assert(lib.count == 3);

    music_group_list_t groups = {0};
    assert(music_groups_build(&lib, MUSIC_GROUP_ARTIST, &groups));
    assert(groups.count == 3);
    music_groups_close(&groups);

    music_index_list_t hits = {0};
    assert(music_filter_search(&lib, "star", &hits));
    assert(hits.count == 1);
    music_index_list_close(&hits);
    music_library_close(&lib);

    sonix_state_t st = {0};
    sonix_state_init(&st, state_dir);
    st.volume = 25;
    st.play_mode = PLAY_MODE_SHUFFLE_REPEAT;
    snprintf(st.last_track, sizeof(st.last_track), "%s", flac);
    st.last_ms = 42000;
    assert(sonix_state_save_cfg(&st));
    assert(sonix_state_toggle_fav(&st, mp3));
    assert(sonix_state_is_fav(&st, mp3));
    sonix_state_inc_playcount(&st, wav);
    sonix_state_inc_playcount(&st, wav);
    sonix_state_free(&st);

    sonix_state_init(&st, state_dir);
    sonix_state_load(&st);
    assert(st.volume == 25);
    assert(st.play_mode == PLAY_MODE_SHUFFLE_REPEAT);
    assert(st.last_ms == 42000);
    assert(!strcmp(st.last_track, flac));
    assert(sonix_state_is_fav(&st, mp3));
    assert(sonix_state_get_playcount(&st, wav) == 2);
    sonix_state_free(&st);

    printf("tags_test passed\n");
    return 0;
}
