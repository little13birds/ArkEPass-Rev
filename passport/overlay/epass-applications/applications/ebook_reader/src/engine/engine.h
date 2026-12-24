#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Stable C boundary between the ebook UI and a parsing/layout backend.
 *
 * The UI owns the engine between worker jobs. A UI-owned worker thread may
 * open/lay out a new engine or render a page; while such a job is pending the
 * UI must not touch that engine. A newly opened engine is handed back to the
 * UI only after the worker has finished initial layout/location restore.
 * Rendering writes RGB565 into caller-owned storage. Location tokens are
 * opaque NUL-terminated printable strings chosen by the backend.
 */

#define EBOOK_ENGINE_LOCATION_MAX 192
#define EBOOK_ENGINE_TITLE_MAX 192
#define EBOOK_ENGINE_AUTHOR_MAX 160
#define EBOOK_ENGINE_LANGUAGE_MAX 24
#define EBOOK_ENGINE_FORMAT_MAX 12

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    EBOOK_OK = 0,
    EBOOK_ERR_ARGUMENT,
    EBOOK_ERR_UNSUPPORTED,
    EBOOK_ERR_IO,
    EBOOK_ERR_INVALID_BOOK,
    EBOOK_ERR_MEMORY,
    EBOOK_ERR_RENDER,
    EBOOK_ERR_STATE,
    EBOOK_ERR_INTERNAL
} ebook_result_t;

typedef struct {
    char title[EBOOK_ENGINE_TITLE_MAX];
    char author[EBOOK_ENGINE_AUTHOR_MAX];
    char language[EBOOK_ENGINE_LANGUAGE_MAX];
    char format[EBOOK_ENGINE_FORMAT_MAX]; /* e.g. EPUB, TXT */
    uint64_t file_size;
} ebook_metadata_t;

typedef struct {
    int width;
    int height;
    int font_px;
    uint32_t text_color;       /* 0xRRGGBB */
    uint32_t background_color; /* 0xRRGGBB */
} ebook_style_t;

typedef struct ebook_engine ebook_engine_t;
typedef void (*ebook_render_progress_t)(void *user, unsigned percent);

/* Opens a book and performs the initial layout. `result` may be NULL. */
ebook_engine_t *ebook_engine_open(const char *path, const ebook_style_t *style,
                                  ebook_result_t *result);
void ebook_engine_close(ebook_engine_t *engine);
const ebook_metadata_t *ebook_engine_metadata(const ebook_engine_t *engine);

/* Re-layout for width/height/font/colors. Callers persist and restore a
 * location around this call if they need the exact old position. */
ebook_result_t ebook_engine_set_style(ebook_engine_t *engine, const ebook_style_t *style);

size_t ebook_engine_page_count(const ebook_engine_t *engine);
size_t ebook_engine_current_page(const ebook_engine_t *engine);
ebook_result_t ebook_engine_go_to_page(ebook_engine_t *engine, size_t page);

/* Render the current page as width*height native-endian RGB565 pixels. The
 * buffer remains owned by the caller. progress may be NULL; if supplied it is
 * called from the rendering thread and must not touch LVGL. */
ebook_result_t ebook_engine_render_page(ebook_engine_t *engine, uint16_t *pixels,
                                        size_t pixel_capacity,
                                        ebook_render_progress_t progress, void *progress_user);

/* Current-page original images in reading order. The count includes only
 * images whose original source can be resolved; it does not use the page
 * bitmap. */
size_t ebook_engine_page_image_count(const ebook_engine_t *engine);
/* Decode original image `index` and contain-fit it into width*height
 * native-endian RGB565 pixels. The caller owns the buffer. */
ebook_result_t ebook_engine_render_page_image(const ebook_engine_t *engine, size_t index,
                                              uint16_t *pixels, size_t pixel_capacity,
                                              int width, int height);

size_t ebook_engine_toc_count(const ebook_engine_t *engine);
/* Copies a chapter label and returns EBOOK_OK; out[0] is set even on error. */
ebook_result_t ebook_engine_toc_get(const ebook_engine_t *engine, size_t index,
                                    char *label, size_t capacity);
ebook_result_t ebook_engine_go_to_toc(ebook_engine_t *engine, size_t index);

/* Opaque location token for persistence; page fallback is optional if the
 * backend cannot provide a token (get returns non-OK and location stays ""). */
ebook_result_t ebook_engine_get_location(const ebook_engine_t *engine,
                                         char *out, size_t capacity);
/* `clamped` reports approximate/edge-restored locations. */
ebook_result_t ebook_engine_go_to_location(ebook_engine_t *engine, const char *location,
                                           bool *clamped);
/* Short single-line description used when adding a bookmark. */
ebook_result_t ebook_engine_describe_current(const ebook_engine_t *engine,
                                             char *out, size_t capacity);

#ifdef __cplusplus
}
#endif
