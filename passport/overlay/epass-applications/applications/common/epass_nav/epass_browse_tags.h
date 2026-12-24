#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>

/* Shared type markers for directory/browse rows.
 * File rows intentionally have no tag. Colours mirror the EPASS theme
 * accents (text stays EPASS_COL_TEXT) so music and the picker views agree. */
typedef enum {
    EPASS_BROWSE_TAG_NONE = 0,
    EPASS_BROWSE_TAG_DIRECTORY,
    EPASS_BROWSE_TAG_CUE_GROUP,
} epass_browse_tag_t;

typedef struct {
    const char *text;
    uint32_t color;
} epass_browse_tag_style_t;

static inline epass_browse_tag_style_t epass_browse_tag_style(epass_browse_tag_t tag)
{
    switch (tag) {
    case EPASS_BROWSE_TAG_DIRECTORY:
        return (epass_browse_tag_style_t){"[目录]", 0x9bc8ff};
    case EPASS_BROWSE_TAG_CUE_GROUP:
        return (epass_browse_tag_style_t){"[分轨]", 0xf4b942};
    default:
        return (epass_browse_tag_style_t){"", 0xffffff};
    }
}

/* A CUE container borrows the folder-like virtual path "<name>.cue/NN" in
 * the music library. Its visible marker must be 分轨, never 目录. */
static inline bool epass_browse_is_cue_name(const char *name)
{
    if (!name)
        return false;
    const char *dot = strrchr(name, '.');
    return dot && dot[1] && !strcasecmp(dot, ".cue");
}

/* Show only the current path component, without the trailing '/' used by
 * directory rows. The full relative path remains the navigation key. */
static inline void epass_browse_display_name(const char *relpath, char *out, size_t capacity)
{
    if (!out || !capacity)
        return;
    out[0] = 0;
    if (!relpath)
        return;
    size_t end = strlen(relpath);
    while (end > 0 && relpath[end - 1] == '/')
        end--;
    size_t start = end;
    while (start > 0 && relpath[start - 1] != '/')
        start--;
    size_t length = end - start;
    if (length >= capacity)
        length = capacity - 1;
    if (length)
        memcpy(out, relpath + start, length);
    out[length] = 0;
}

static inline epass_browse_tag_t epass_browse_tag_for_row(bool is_dir, const char *name)
{
    if (!is_dir)
        return EPASS_BROWSE_TAG_NONE;
    return epass_browse_is_cue_name(name) ? EPASS_BROWSE_TAG_CUE_GROUP
                                         : EPASS_BROWSE_TAG_DIRECTORY;
}
