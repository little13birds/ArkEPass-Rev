#define _POSIX_C_SOURCE 200809L
#define _FILE_OFFSET_BITS 64
#include "cover.h"

#include <dirent.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <jpeglib.h>
#include <png.h>

enum {
    MAX_COVER_BYTES = 4u * 1024u * 1024u,
    MAX_ID3_SEARCH_BYTES = 8u * 1024u * 1024u,
    PIC_FRONT_COVER = 3,
    BG_R = 0x1e,
    BG_G = 0x1e,
    BG_B = 0x1e,
};

typedef struct {
    uint8_t *data;
    size_t size;
} cover_blob_t;

static uint32_t be24(const uint8_t *p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t syncsafe32(const uint8_t *p)
{
    return ((uint32_t)(p[0] & 0x7fu) << 21) | ((uint32_t)(p[1] & 0x7fu) << 14) |
           ((uint32_t)(p[2] & 0x7fu) << 7) | (uint32_t)(p[3] & 0x7fu);
}

static bool is_jpeg(const uint8_t *d, size_t n)
{
    return n >= 3 && d[0] == 0xff && d[1] == 0xd8 && d[2] == 0xff;
}

static bool is_png(const uint8_t *d, size_t n)
{
    static const uint8_t magic[8] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    return n >= 8 && memcmp(d, magic, 8) == 0;
}

static uint16_t pack_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static size_t undo_unsync(uint8_t *buf, size_t len)
{
    size_t w = 0;
    for (size_t r = 0; r < len; ++r) {
        buf[w++] = buf[r];
        if (buf[r] == 0xff && r + 1 < len && buf[r + 1] == 0x00)
            ++r;
    }
    return w;
}

static bool take_blob(cover_blob_t *dst, const uint8_t *src, size_t len)
{
    if (!src || len < 16 || len > MAX_COVER_BYTES || (!is_jpeg(src, len) && !is_png(src, len)))
        return false;
    uint8_t *copy = malloc(len);
    if (!copy)
        return false;
    memcpy(copy, src, len);
    free(dst->data);
    dst->data = copy;
    dst->size = len;
    return true;
}

static bool parse_apic_payload(uint8_t *fdata, size_t flen, uint8_t ver, uint16_t fflags,
                               cover_blob_t *out, bool *is_front, bool have_any)
{
    size_t p = 0;
    if (ver == 4 && (fflags & 0x0002u))
        flen = undo_unsync(fdata, flen);
    if (ver == 4 && (fflags & 0x0001u) && flen >= 4)
        p = 4;
    if (p >= flen)
        return false;
    uint8_t enc = fdata[p++];
    if (ver == 2) {
        if (p + 3 > flen)
            return false;
        p += 3;
    } else {
        while (p < flen && fdata[p] != 0)
            ++p;
        if (p < flen)
            ++p;
    }
    if (p >= flen)
        return false;
    uint8_t pic_type = fdata[p++];
    if (enc == 1 || enc == 2) {
        while (p + 1 < flen && (fdata[p] != 0 || fdata[p + 1] != 0))
            p += 2;
        if (p + 1 < flen)
            p += 2;
    } else {
        while (p < flen && fdata[p] != 0)
            ++p;
        if (p < flen)
            ++p;
    }
    if (p >= flen || (pic_type != PIC_FRONT_COVER && have_any))
        return false;
    *is_front = (pic_type == PIC_FRONT_COVER);
    return take_blob(out, fdata + p, flen - p);
}

static bool extract_id3_cover(FILE *fp, off_t base_offset, cover_blob_t *out)
{
    uint8_t hdr[10];
    if (fseeko(fp, base_offset, SEEK_SET) != 0 || fread(hdr, 1, 10, fp) != 10)
        return false;
    if (memcmp(hdr, "ID3", 3) != 0)
        return false;
    uint8_t ver = hdr[3];
    if (ver < 2 || ver > 4)
        return false;
    uint8_t flags = hdr[5];
    uint32_t tag_size = syncsafe32(hdr + 6);
    if (tag_size == 0 || tag_size > MAX_ID3_SEARCH_BYTES)
        return false;

    /* Rare legacy whole-tag unsynchronisation in ID3v2.2/v2.3 requires linear buffer. */
    if (ver != 4 && (flags & 0x80u)) {
        uint8_t *buf = malloc(tag_size);
        if (!buf)
            return false;
        size_t got = undo_unsync(buf, fread(buf, 1, tag_size, fp));
        size_t pos = 0;
        if (ver == 3 && (flags & 0x40u) && pos + 4 <= got) {
            uint32_t ext = be32(buf + pos) + 4u;
            if (ext <= got - pos)
                pos += ext;
        }
        bool have_any = false;
        size_t hdr_len = (ver == 2) ? 6u : 10u;
        while (pos + hdr_len <= got && buf[pos] != 0) {
            char id[5] = {0};
            uint32_t fsize = (ver == 2) ? be24(buf + pos + 3) : be32(buf + pos + 4);
            if (ver == 2)
                memcpy(id, buf + pos, 3);
            else
                memcpy(id, buf + pos, 4);
            pos += hdr_len;
            if (fsize == 0 || fsize > got - pos)
                break;
            if (!strcmp(id, "APIC") || !strcmp(id, "PIC")) {
                bool front = false;
                if (parse_apic_payload(buf + pos, fsize, ver, 0, out, &front, have_any)) {
                    have_any = true;
                    if (front) {
                        free(buf);
                        return true;
                    }
                }
            }
            pos += fsize;
        }
        free(buf);
        return have_any;
    }

    /* Streaming walk: skip non-APIC frames with fseeko() without reading them into RAM. */
    off_t tag_end = base_offset + 10 + (off_t)tag_size;
    if ((ver == 3 || ver == 4) && (flags & 0x40u)) {
        uint8_t eb[4];
        if (fread(eb, 1, 4, fp) != 4)
            return false;
        uint32_t ext = (ver == 4) ? syncsafe32(eb) : (be32(eb) + 4u);
        if (ext > 4u && fseeko(fp, (off_t)(ext - 4u), SEEK_CUR) != 0)
            return false;
    }

    bool have_any = false;
    size_t hdr_len = (ver == 2) ? 6u : 10u;
    for (;;) {
        off_t cur = ftello(fp);
        if (cur < 0 || cur + (off_t)hdr_len > tag_end)
            break;
        uint8_t fh[10];
        if (fread(fh, 1, hdr_len, fp) != hdr_len || fh[0] == 0)
            break;
        char id[5] = {0};
        uint32_t fsize = 0;
        uint16_t fflags = 0;
        if (ver == 2) {
            memcpy(id, fh, 3);
            fsize = be24(fh + 3);
        } else {
            memcpy(id, fh, 4);
            fsize = (ver == 4) ? syncsafe32(fh + 4) : be32(fh + 4);
            fflags = (uint16_t)(((uint16_t)fh[8] << 8) | fh[9]);
        }
        if (fsize == 0 || (off_t)fsize > tag_end - (cur + (off_t)hdr_len))
            break;

        if (!strcmp(id, "APIC") || !strcmp(id, "PIC")) {
            if (fsize <= MAX_COVER_BYTES + 4096u) {
                uint8_t *fdata = malloc(fsize);
                if (fdata) {
                    if (fread(fdata, 1, fsize, fp) == fsize) {
                        bool front = false;
                        if (parse_apic_payload(fdata, fsize, ver, fflags, out, &front, have_any)) {
                            have_any = true;
                            if (front) {
                                free(fdata);
                                return true;
                            }
                        }
                    }
                    free(fdata);
                }
            } else if (fseeko(fp, (off_t)fsize, SEEK_CUR) != 0) {
                break;
            }
        } else if (fseeko(fp, (off_t)fsize, SEEK_CUR) != 0) {
            break;
        }
    }
    return have_any;
}

static bool extract_flac_cover(FILE *fp, cover_blob_t *out)
{
    uint8_t magic[4];
    if (fseeko(fp, 0, SEEK_SET) != 0 || fread(magic, 1, 4, fp) != 4 ||
        memcmp(magic, "fLaC", 4) != 0)
        return false;

    bool have_any = false;
    for (;;) {
        uint8_t bh[4];
        if (fread(bh, 1, 4, fp) != 4)
            break;
        bool last = (bh[0] & 0x80u) != 0;
        uint8_t btype = bh[0] & 0x7fu;
        uint32_t blen = be24(bh + 1);
        if (btype == 6 && blen >= 32 && blen <= MAX_COVER_BYTES + 4096u) {
            uint8_t *blk = malloc(blen);
            if (blk && fread(blk, 1, blen, fp) == blen) {
                size_t p = 0;
                uint32_t pic_type = be32(blk + p);
                p += 4;
                uint32_t mime_len = be32(blk + p);
                p += 4;
                if (mime_len <= blen - p) {
                    p += mime_len;
                    if (p + 4 <= blen) {
                        uint32_t desc_len = be32(blk + p);
                        p += 4;
                        if (desc_len <= blen - p) {
                            p += desc_len;
                            if (p + 20 <= blen) {
                                p += 16; /* width, height, depth, colors */
                                uint32_t img_len = be32(blk + p);
                                p += 4;
                                if (img_len <= blen - p &&
                                    (pic_type == PIC_FRONT_COVER || !have_any)) {
                                    if (take_blob(out, blk + p, img_len)) {
                                        have_any = true;
                                        if (pic_type == PIC_FRONT_COVER) {
                                            free(blk);
                                            return true;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            free(blk);
            if (last)
                break;
            continue;
        }
        if (fseeko(fp, (off_t)blen, SEEK_CUR) != 0 || last)
            break;
    }
    return have_any;
}

static bool extract_wav_id3_cover(FILE *fp, cover_blob_t *out)
{
    uint8_t riff[12];
    if (fseeko(fp, 0, SEEK_SET) != 0 || fread(riff, 1, 12, fp) != 12)
        return false;
    if (memcmp(riff, "RIFF", 4) != 0 || memcmp(riff + 8, "WAVE", 4) != 0)
        return false;
    off_t pos = 12;
    for (;;) {
        uint8_t ch[8];
        if (fseeko(fp, pos, SEEK_SET) != 0 || fread(ch, 1, 8, fp) != 8)
            break;
        uint32_t size = le32(ch + 4);
        off_t data_pos = pos + 8;
        if ((!memcmp(ch, "id3 ", 4) || !memcmp(ch, "ID3 ", 4)) &&
            extract_id3_cover(fp, data_pos, out))
            return true;
        off_t next = data_pos + (off_t)size + (off_t)(size & 1u);
        if (next <= pos)
            break;
        pos = next;
    }
    return false;
}

static bool load_folder_cover(const char *track_path, cover_blob_t *out)
{
    static const char *const names[] = {
        "cover.jpg", "cover.jpeg", "cover.png",
        "folder.jpg", "folder.jpeg", "folder.png",
        "front.jpg", "front.jpeg", "front.png",
    };
    const char *slash = strrchr(track_path, '/');
    if (!slash || slash == track_path)
        return false;
    const char *base = slash + 1;
    const char *dot = strrchr(base, '.');
    size_t base_len = (dot && dot != base) ? (size_t)(dot - base) : strlen(base);

    size_t dlen = (size_t)(slash - track_path);
    char *dir_path = malloc(dlen + 1);
    if (!dir_path)
        return false;
    memcpy(dir_path, track_path, dlen);
    dir_path[dlen] = '\0';

    DIR *dir = opendir(dir_path);
    if (!dir) {
        free(dir_path);
        return false;
    }
    static const char *const exts[] = {".jpg", ".jpeg", ".png"};
    int best_rank = 999;
    char best_file[256] = {0};
    struct dirent *ent;
    while ((ent = readdir(dir))) {
        size_t nlen = strlen(ent->d_name);
        if (base_len > 0 && nlen > base_len &&
            strncasecmp(ent->d_name, base, base_len) == 0) {
            const char *eext = ent->d_name + base_len;
            for (size_t e = 0; e < sizeof(exts) / sizeof(exts[0]); ++e) {
                if (!strcasecmp(eext, exts[e]) && (int)e < best_rank) {
                    best_rank = (int)e;
                    snprintf(best_file, sizeof(best_file), "%s", ent->d_name);
                    break;
                }
            }
        }
        for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
            int rank = (int)(i + sizeof(exts) / sizeof(exts[0]));
            if (!strcasecmp(ent->d_name, names[i]) && rank < best_rank) {
                best_rank = rank;
                snprintf(best_file, sizeof(best_file), "%s", ent->d_name);
                break;
            }
        }
    }
    closedir(dir);

    bool ok = false;
    if (best_file[0]) {
        char full[1024];
        snprintf(full, sizeof(full), "%s/%s", dir_path, best_file);
        FILE *fp = fopen(full, "rb");
        if (fp) {
            struct stat st;
            if (fstat(fileno(fp), &st) == 0 && st.st_size > 16 &&
                (size_t)st.st_size <= MAX_COVER_BYTES) {
                uint8_t *buf = malloc((size_t)st.st_size);
                if (buf) {
                    if (fread(buf, 1, (size_t)st.st_size, fp) == (size_t)st.st_size)
                        ok = take_blob(out, buf, (size_t)st.st_size);
                    free(buf);
                }
            }
            fclose(fp);
        }
    }
    free(dir_path);
    return ok;
}

typedef struct {
    struct jpeg_error_mgr pub;
    jmp_buf env;
} jpeg_err_ctx_t;

static void on_jpeg_error(j_common_ptr cinfo)
{
    jpeg_err_ctx_t *err = (jpeg_err_ctx_t *)cinfo->err;
    longjmp(err->env, 1);
}

static bool decode_jpeg_square(const uint8_t *data, size_t size, int out_px, uint16_t **pixels_out)
{
    struct jpeg_decompress_struct cinfo;
    jpeg_err_ctx_t jerr;
    uint8_t * volatile row_buf = NULL;
    uint16_t * volatile dst = NULL;

    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = on_jpeg_error;
    if (setjmp(jerr.env)) {
        free(row_buf);
        free(dst);
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, data, (unsigned long)size);
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    cinfo.out_color_space = JCS_RGB;
    cinfo.dct_method = JDCT_IFAST;
    cinfo.do_fancy_upsampling = FALSE;
    cinfo.do_block_smoothing = FALSE;
    unsigned min_dim = cinfo.image_width < cinfo.image_height
                           ? cinfo.image_width
                           : cinfo.image_height;
    unsigned num = 8;
    while (num > 1 && (min_dim * (num - 1u)) / 8u >= (unsigned)out_px)
        --num;
    cinfo.scale_num = num;
    cinfo.scale_denom = 8;
    jpeg_start_decompress(&cinfo);

    int w = (int)cinfo.output_width;
    int h = (int)cinfo.output_height;
    if (w <= 0 || h <= 0 || cinfo.output_components < 3) {
        jpeg_finish_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    int side = w < h ? w : h;
    int x0 = (w - side) / 2;
    int y0 = (h - side) / 2;
    row_buf = malloc((size_t)w * (size_t)cinfo.output_components);
    dst = malloc((size_t)out_px * (size_t)out_px * sizeof(uint16_t));
    if (!row_buf || !dst) {
        free(row_buf);
        free(dst);
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    int next_dy = 0;
    int cur_y = 0;
    while ((int)cinfo.output_scanline < h) {
        JSAMPROW ptr = row_buf;
        jpeg_read_scanlines(&cinfo, &ptr, 1);
        while (next_dy < out_px) {
            int src_y = y0 + (next_dy * side) / out_px;
            if (src_y > cur_y)
                break;
            uint16_t *out_row = dst + (size_t)next_dy * (size_t)out_px;
            for (int dx = 0; dx < out_px; ++dx) {
                int src_x = x0 + (dx * side) / out_px;
                const uint8_t *px = row_buf + (size_t)src_x * 3u;
                out_row[dx] = pack_rgb565(px[0], px[1], px[2]);
            }
            ++next_dy;
        }
        ++cur_y;
    }

    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    free(row_buf);
    *pixels_out = dst;
    return true;
}

typedef struct {
    const uint8_t *data;
    size_t size;
    size_t pos;
} png_mem_t;

static void read_png_mem(png_structp png_ptr, png_bytep out, size_t count)
{
    png_mem_t *mem = (png_mem_t *)png_get_io_ptr(png_ptr);
    if (!mem || count > mem->size - mem->pos) {
        png_error(png_ptr, "EOF");
        return;
    }
    memcpy(out, mem->data + mem->pos, count);
    mem->pos += count;
}

static bool decode_png_square(const uint8_t *data, size_t size, int out_px, uint16_t **pixels_out)
{
    png_structp png_ptr = png_create_read_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr)
        return false;
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_read_struct(&png_ptr, NULL, NULL);
        return false;
    }

    uint8_t * volatile row_buf = NULL;
    uint8_t ** volatile rows = NULL;
    uint16_t * volatile dst = NULL;
    if (setjmp(png_jmpbuf(png_ptr))) {
        free(row_buf);
        if (rows) {
            for (unsigned i = 0; rows[i]; ++i)
                free(rows[i]);
            free(rows);
        }
        free(dst);
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return false;
    }

    png_mem_t mem = {data, size, 0};
    png_set_read_fn(png_ptr, &mem, read_png_mem);
    png_read_info(png_ptr, info_ptr);

    png_uint_32 w = 0, h = 0;
    int bit_depth = 0, color_type = 0, interlace = 0;
    png_get_IHDR(png_ptr, info_ptr, &w, &h, &bit_depth, &color_type, &interlace, NULL, NULL);
    if (w == 0 || h == 0 || w > 4096 || h > 4096) {
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return false;
    }
    if (interlace != PNG_INTERLACE_NONE && (w > 1200 || h > 1200)) {
        png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
        return false;
    }

    if (bit_depth == 16)
        png_set_strip_16(png_ptr);
    if (color_type == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
        png_set_expand_gray_1_2_4_to_8(png_ptr);
    if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS))
        png_set_tRNS_to_alpha(png_ptr);
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png_ptr);
    if (!(color_type & PNG_COLOR_MASK_ALPHA) && !png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS))
        png_set_filler(png_ptr, 0xff, PNG_FILLER_AFTER);
    png_read_update_info(png_ptr, info_ptr);

    size_t rowbytes = png_get_rowbytes(png_ptr, info_ptr);
    int side = (int)(w < h ? w : h);
    int x0 = ((int)w - side) / 2;
    int y0 = ((int)h - side) / 2;
    dst = malloc((size_t)out_px * (size_t)out_px * sizeof(uint16_t));
    if (!dst)
        png_error(png_ptr, "OOM");

    if (interlace == PNG_INTERLACE_NONE) {
        row_buf = malloc(rowbytes);
        if (!row_buf)
            png_error(png_ptr, "OOM");
        int next_dy = 0;
        for (int cur_y = 0; cur_y < (int)h; ++cur_y) {
            png_read_row(png_ptr, row_buf, NULL);
            while (next_dy < out_px) {
                int src_y = y0 + (next_dy * side) / out_px;
                if (src_y > cur_y)
                    break;
                uint16_t *out_row = dst + (size_t)next_dy * (size_t)out_px;
                for (int dx = 0; dx < out_px; ++dx) {
                    int src_x = x0 + (dx * side) / out_px;
                    const uint8_t *px = row_buf + (size_t)src_x * 4u;
                    uint8_t a = px[3];
                    uint8_t r = (uint8_t)(((unsigned)px[0] * a + BG_R * (255u - a)) >> 8);
                    uint8_t g = (uint8_t)(((unsigned)px[1] * a + BG_G * (255u - a)) >> 8);
                    uint8_t b = (uint8_t)(((unsigned)px[2] * a + BG_B * (255u - a)) >> 8);
                    out_row[dx] = pack_rgb565(r, g, b);
                }
                ++next_dy;
            }
        }
        free(row_buf);
        row_buf = NULL;
    } else {
        rows = calloc(h + 1u, sizeof(uint8_t *));
        if (!rows)
            png_error(png_ptr, "OOM");
        for (unsigned y = 0; y < h; ++y) {
            rows[y] = malloc(rowbytes);
            if (!rows[y])
                png_error(png_ptr, "OOM");
        }
        png_read_image(png_ptr, rows);
        for (int dy = 0; dy < out_px; ++dy) {
            int src_y = y0 + (dy * side) / out_px;
            uint16_t *out_row = dst + (size_t)dy * (size_t)out_px;
            const uint8_t *src_row = rows[src_y];
            for (int dx = 0; dx < out_px; ++dx) {
                int src_x = x0 + (dx * side) / out_px;
                const uint8_t *px = src_row + (size_t)src_x * 4u;
                uint8_t a = px[3];
                uint8_t r = (uint8_t)(((unsigned)px[0] * a + BG_R * (255u - a)) / 255u);
                uint8_t g = (uint8_t)(((unsigned)px[1] * a + BG_G * (255u - a)) / 255u);
                uint8_t b = (uint8_t)(((unsigned)px[2] * a + BG_B * (255u - a)) / 255u);
                out_row[dx] = pack_rgb565(r, g, b);
            }
        }
        for (unsigned y = 0; y < h; ++y)
            free(rows[y]);
        free(rows);
        rows = NULL;
    }

    png_read_end(png_ptr, NULL);
    png_destroy_read_struct(&png_ptr, &info_ptr, NULL);
    *pixels_out = dst;
    return true;
}

static uint16_t *build_blurred_cover(const uint16_t *src, int px)
{
    if (!src || px <= 0)
        return NULL;
    int small_px = px / 4;
    if (small_px < 16)
        small_px = px;

    size_t small_bytes = (size_t)small_px * (size_t)small_px * 3u;
    uint8_t *tmp_a = malloc(small_bytes);
    uint8_t *tmp_b = malloc(small_bytes);
    uint16_t *dst = malloc((size_t)px * (size_t)px * sizeof(uint16_t));
    if (!tmp_a || !tmp_b || !dst) {
        free(tmp_a);
        free(tmp_b);
        free(dst);
        return NULL;
    }

    for (int sy = 0; sy < small_px; ++sy) {
        int y0 = (sy * px) / small_px;
        int y1 = ((sy + 1) * px) / small_px;
        if (y1 <= y0)
            y1 = y0 + 1;
        for (int sx = 0; sx < small_px; ++sx) {
            int x0 = (sx * px) / small_px;
            int x1 = ((sx + 1) * px) / small_px;
            if (x1 <= x0)
                x1 = x0 + 1;
            unsigned r = 0, g = 0, b = 0, cnt = 0;
            for (int y = y0; y < y1; ++y) {
                const uint16_t *row = src + (size_t)y * (size_t)px;
                for (int x = x0; x < x1; ++x) {
                    uint16_t p = row[x];
                    r += (unsigned)((p >> 11) & 0x1F) * 255u / 31u;
                    g += (unsigned)((p >> 5) & 0x3F) * 255u / 63u;
                    b += (unsigned)(p & 0x1F) * 255u / 31u;
                    cnt++;
                }
            }
            size_t o = ((size_t)sy * (size_t)small_px + (size_t)sx) * 3u;
            tmp_a[o + 0] = (uint8_t)(r / cnt);
            tmp_a[o + 1] = (uint8_t)(g / cnt);
            tmp_a[o + 2] = (uint8_t)(b / cnt);
        }
    }

    for (int pass = 0; pass < 2; ++pass) {
        for (int y = 0; y < small_px; ++y) {
            for (int x = 0; x < small_px; ++x) {
                unsigned r = 0, g = 0, b = 0;
                for (int dx = -2; dx <= 2; ++dx) {
                    int nx = x + dx;
                    if (nx < 0)
                        nx = 0;
                    else if (nx >= small_px)
                        nx = small_px - 1;
                    size_t idx = ((size_t)y * (size_t)small_px + (size_t)nx) * 3u;
                    r += tmp_a[idx + 0];
                    g += tmp_a[idx + 1];
                    b += tmp_a[idx + 2];
                }
                size_t o = ((size_t)y * (size_t)small_px + (size_t)x) * 3u;
                tmp_b[o + 0] = (uint8_t)(r / 5u);
                tmp_b[o + 1] = (uint8_t)(g / 5u);
                tmp_b[o + 2] = (uint8_t)(b / 5u);
            }
        }
        for (int y = 0; y < small_px; ++y) {
            for (int x = 0; x < small_px; ++x) {
                unsigned r = 0, g = 0, b = 0;
                for (int dy = -2; dy <= 2; ++dy) {
                    int ny = y + dy;
                    if (ny < 0)
                        ny = 0;
                    else if (ny >= small_px)
                        ny = small_px - 1;
                    size_t idx = ((size_t)ny * (size_t)small_px + (size_t)x) * 3u;
                    r += tmp_b[idx + 0];
                    g += tmp_b[idx + 1];
                    b += tmp_b[idx + 2];
                }
                size_t o = ((size_t)y * (size_t)small_px + (size_t)x) * 3u;
                tmp_a[o + 0] = (uint8_t)(r / 5u);
                tmp_a[o + 1] = (uint8_t)(g / 5u);
                tmp_a[o + 2] = (uint8_t)(b / 5u);
            }
        }
    }

    for (int dy = 0; dy < px; ++dy) {
        int fy = (dy * (small_px - 1) * 256) / (px > 1 ? px - 1 : 1);
        int y0 = fy >> 8;
        int y1 = y0 + 1 < small_px ? y0 + 1 : y0;
        int wy = fy & 0xFF;
        uint16_t *out_row = dst + (size_t)dy * (size_t)px;
        for (int dx = 0; dx < px; ++dx) {
            int fx = (dx * (small_px - 1) * 256) / (px > 1 ? px - 1 : 1);
            int x0 = fx >> 8;
            int x1 = x0 + 1 < small_px ? x0 + 1 : x0;
            int wx = fx & 0xFF;
            const uint8_t *p00 = tmp_a + ((size_t)y0 * (size_t)small_px + (size_t)x0) * 3u;
            const uint8_t *p10 = tmp_a + ((size_t)y0 * (size_t)small_px + (size_t)x1) * 3u;
            const uint8_t *p01 = tmp_a + ((size_t)y1 * (size_t)small_px + (size_t)x0) * 3u;
            const uint8_t *p11 = tmp_a + ((size_t)y1 * (size_t)small_px + (size_t)x1) * 3u;
            int w00 = (256 - wx) * (256 - wy);
            int w10 = wx * (256 - wy);
            int w01 = (256 - wx) * wy;
            int w11 = wx * wy;
            uint8_t r = (uint8_t)((p00[0] * w00 + p10[0] * w10 + p01[0] * w01 + p11[0] * w11) >> 16);
            uint8_t g = (uint8_t)((p00[1] * w00 + p10[1] * w10 + p01[1] * w01 + p11[1] * w11) >> 16);
            uint8_t b = (uint8_t)((p00[2] * w00 + p10[2] * w10 + p01[2] * w01 + p11[2] * w11) >> 16);
            out_row[dx] = pack_rgb565(r, g, b);
        }
    }

    free(tmp_a);
    free(tmp_b);
    return dst;
}

bool sonix_cover_load(const char *track_path, int target_px, sonix_cover_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!track_path || !track_path[0] || target_px <= 0)
        return false;

    cover_blob_t blob = {0};
    FILE *fp = fopen(track_path, "rb");
    if (fp) {
        const char *ext = strrchr(track_path, '.');
        if (ext && !strcasecmp(ext, ".flac"))
            extract_flac_cover(fp, &blob);
        else if (ext && !strcasecmp(ext, ".wav"))
            extract_wav_id3_cover(fp, &blob);
        else
            extract_id3_cover(fp, 0, &blob);
        fclose(fp);
    }

    uint16_t *pixels = NULL;
    bool decoded = false;
    if (blob.data) {
        decoded = is_jpeg(blob.data, blob.size)
                      ? decode_jpeg_square(blob.data, blob.size, target_px, &pixels)
                      : decode_png_square(blob.data, blob.size, target_px, &pixels);
        free(blob.data);
        blob.data = NULL;
        blob.size = 0;
    }
    if (!decoded && load_folder_cover(track_path, &blob) && blob.data) {
        decoded = is_jpeg(blob.data, blob.size)
                      ? decode_jpeg_square(blob.data, blob.size, target_px, &pixels)
                      : decode_png_square(blob.data, blob.size, target_px, &pixels);
        free(blob.data);
    }
    if (!decoded || !pixels) {
        free(pixels);
        return false;
    }

    out->pixels = pixels;
    out->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    out->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    out->dsc.header.w = (uint32_t)target_px;
    out->dsc.header.h = (uint32_t)target_px;
    out->dsc.header.stride = (uint32_t)(target_px * 2);
    out->dsc.data_size = (uint32_t)(target_px * target_px * 2);
    out->dsc.data = (const uint8_t *)pixels;
    out->blur_pixels = build_blurred_cover(pixels, target_px);
    if (out->blur_pixels) {
        out->blur_dsc = out->dsc;
        out->blur_dsc.data = (const uint8_t *)out->blur_pixels;
    }
    out->valid = true;
    return true;
}

void sonix_cover_free(sonix_cover_t *cover)
{
    if (!cover)
        return;
    free(cover->pixels);
    free(cover->blur_pixels);
    memset(cover, 0, sizeof(*cover));
}
