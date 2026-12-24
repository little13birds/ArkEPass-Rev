#pragma once

#include "epass_widgets.h"

#include <stdlib.h>
#include <string.h>

static inline bool epass_marquee_text_fits(lv_obj_t *obj, const char *text, int32_t width)
{
    lv_point_t size = {0};
    lv_text_get_size(&size, text, lv_obj_get_style_text_font(obj, LV_PART_MAIN),
                     lv_obj_get_style_text_letter_space(obj, LV_PART_MAIN),
                     lv_obj_get_style_text_line_space(obj, LV_PART_MAIN),
                     LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x <= width;
}

/* Same circular-marquee spacing used by the music list. */
static inline void epass_marquee_set_text(lv_obj_t *obj, const char *text)
{
    if (!text)
        text = "";
    if (epass_marquee_text_fits(obj, text, lv_obj_get_width(obj))) {
        lv_label_set_text(obj, text);
        return;
    }
    static const char gap[] = "        ";
    size_t len = strlen(text);
    char *spaced = malloc(len + sizeof(gap));
    if (!spaced) {
        lv_label_set_text(obj, text);
        return;
    }
    memcpy(spaced, text, len);
    memcpy(spaced + len, gap, sizeof(gap));
    lv_label_set_text(obj, spaced);
    free(spaced);
}
