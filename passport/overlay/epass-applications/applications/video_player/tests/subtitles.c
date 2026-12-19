#include "../src/ui/subtitles.h"
#include <assert.h>
int main(void)
{
    FILE *f = fopen("fixture.srt", "wb");
    assert(f);
    fputs("\xef\xbb\xbf"
          "1\r\n00:00:01,000 --> 00:00:02,300\r\n你好\r\nHello\r\n\r\n"
          "2\n00:99:00,000 --> 00:99:00,001\nbad\n\n"
          "3\n00:01:00.000 --> 00:01:01.000\nend",
          f);
    fclose(f);
    vp_subtitles_t *s = srt_load("fixture.mp4");
    assert(s && s->count == 2);
    assert(!srt_at(s, 999) && !srt_at(s, 2300));
    assert(!strcmp(srt_at(s, 60000), "end"));
    assert(!strcmp(srt_at(s, 1000), "你好\nHello"));
    free(s);
    remove("fixture.srt");
    assert(!srt_load("fixture.mp4"));
    puts("PASS UTF-8 SRT, CRLF, invalid timestamp, seek, missing file");
    return 0;
}
