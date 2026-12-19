#define _POSIX_C_SOURCE 200809L
#include "cover.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static size_t read_all(const char *path, uint8_t **out)
{
    FILE *fp = fopen(path, "rb");
    assert(fp);
    struct stat st;
    assert(fstat(fileno(fp), &st) == 0 && st.st_size > 0);
    uint8_t *buf = malloc((size_t)st.st_size);
    assert(buf);
    assert(fread(buf, 1, (size_t)st.st_size, fp) == (size_t)st.st_size);
    fclose(fp);
    *out = buf;
    return (size_t)st.st_size;
}

static void write_mp3_with_apic(const char *mp3_path, const char *img_path)
{
    uint8_t *img = NULL;
    size_t img_len = read_all(img_path, &img);
    const char mime[] = "image/png";
    size_t fsize = 1 + sizeof(mime) + 1 + 1 + img_len;
    size_t tsize = 10 + fsize;
    uint8_t *buf = calloc(1, 10 + tsize);
    assert(buf);

    buf[0] = 'I'; buf[1] = 'D'; buf[2] = '3';
    buf[3] = 3;   buf[4] = 0;   buf[5] = 0;
    buf[6] = (uint8_t)((tsize >> 21) & 0x7f);
    buf[7] = (uint8_t)((tsize >> 14) & 0x7f);
    buf[8] = (uint8_t)((tsize >> 7) & 0x7f);
    buf[9] = (uint8_t)(tsize & 0x7f);

    size_t p = 10;
    buf[p++] = 'A'; buf[p++] = 'P'; buf[p++] = 'I'; buf[p++] = 'C';
    buf[p++] = (uint8_t)((fsize >> 24) & 0xff);
    buf[p++] = (uint8_t)((fsize >> 16) & 0xff);
    buf[p++] = (uint8_t)((fsize >> 8) & 0xff);
    buf[p++] = (uint8_t)(fsize & 0xff);
    p += 2;
    buf[p++] = 0; /* encoding */
    memcpy(buf + p, mime, sizeof(mime));
    p += sizeof(mime);
    buf[p++] = 3; /* front cover */
    buf[p++] = 0; /* empty desc */
    memcpy(buf + p, img, img_len);
    p += img_len;

    FILE *fp = fopen(mp3_path, "wb");
    assert(fp);
    assert(fwrite(buf, 1, p, fp) == p);
    fclose(fp);
    free(buf);
    free(img);
}

int main(int argc, char **argv)
{
    assert(argc == 3); /* argv[1]=sample png, argv[2]=sample jpg */
    char dir[] = "/tmp/sonix-cover-XXXXXX";
    assert(mkdtemp(dir));

    char mp3[256], folder_track[256], folder_jpg[256];
    snprintf(mp3, sizeof(mp3), "%s/embedded.mp3", dir);
    snprintf(folder_track, sizeof(folder_track), "%s/plain.wav", dir);
    snprintf(folder_jpg, sizeof(folder_jpg), "%s/cover.jpg", dir);

    write_mp3_with_apic(mp3, argv[1]);

    uint8_t *jpg = NULL;
    size_t jpg_len = read_all(argv[2], &jpg);
    FILE *fp = fopen(folder_jpg, "wb");
    assert(fp && fwrite(jpg, 1, jpg_len, fp) == jpg_len);
    fclose(fp);
    free(jpg);

    fp = fopen(folder_track, "wb");
    assert(fp);
    fwrite("RIFF\x24\0\0\0WAVE", 1, 12, fp);
    fclose(fp);

    sonix_cover_t c1 = {0};
    assert(sonix_cover_load(mp3, 180, &c1));
    assert(c1.valid && c1.dsc.header.w == 180 && c1.dsc.header.h == 180);
    sonix_cover_free(&c1);

    sonix_cover_t c2 = {0};
    assert(sonix_cover_load(folder_track, 180, &c2));
    assert(c2.valid && c2.dsc.header.w == 180 && c2.dsc.header.h == 180);
    sonix_cover_free(&c2);

    printf("cover_test passed\n");
    return 0;
}
