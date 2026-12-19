#pragma once

#include "epass_widgets.h"
#include <stddef.h>
#include <stdio.h>

/* The client owns the model. Only the visible LVGL rows are allocated. */
enum { EPASS_PICKER_ROWS = 11 };
typedef const char *(*epass_picker_name_t)(void *, size_t);
typedef struct {
    lv_obj_t *root, *heading, *counter, *detail, *subtitle, *status, *thumb;
    lv_obj_t *row[EPASS_PICKER_ROWS], *text[EPASS_PICKER_ROWS];
    int height;
    size_t first;
} epass_picker_t;

static inline void epass_picker_init(epass_picker_t *p, lv_obj_t *parent, int w, int h,
                                     const char *title, const lv_font_t *body,
                                     const lv_font_t *small)
{
    *p = (epass_picker_t){.height = h};
    p->root = epass_panel(parent, 0, 0, w, h, 0, 0x181818);
    lv_obj_t *header = epass_panel(p->root, 0, 0, w, h * 48 / 640, 0, 0x101010);
    p->heading = epass_caption(header, body, 0xffffff, w * 14 / 360, h * 9 / 640, w / 2,
                               h * 34 / 640, title);
    p->counter = epass_caption(header, small, 0xb8b8b8, w / 2, h * 13 / 640, w * 166 / 360,
                               h * 26 / 640, "");
    lv_obj_set_style_text_align(p->counter, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *info = epass_panel(p->root, 0, h * 48 / 640, w, h * 68 / 640, 0, 0x141414);
    p->detail =
        epass_caption(info, body, 0xffffff, w / 20, h * 5 / 640, w * 9 / 10, h * 30 / 640, "");
    p->subtitle =
        epass_caption(info, small, 0xb6beca, w / 20, h * 36 / 640, w * 9 / 10, h * 26 / 640, "");
    for (int i = 0; i < EPASS_PICKER_ROWS; ++i) {
        p->row[i] = epass_panel(p->root, w * 10 / 360, h * (122 + 42 * i) / 640, w * 336 / 360,
                                h * 37 / 640, w * 6 / 360, 0x202020);
        lv_obj_set_style_outline_color(p->row[i], lv_color_hex(0x9bc8ff), 0);
        lv_obj_set_style_outline_pad(p->row[i], 0, 0);
        p->text[i] = epass_caption(p->row[i], body, 0xffffff, w * 12 / 360, h * 4 / 640,
                                   w * 312 / 360, h * 29 / 640, "");
    }
    p->thumb = epass_panel(p->root, w * 353 / 360, 0, w * 3 / 360, h * 76 / 640, 1, 0x525252);
    p->status = epass_caption(p->root, small, 0xb6beca, w / 20, h * 594 / 640, w * 9 / 10,
                              h * 28 / 640, "");
}

static inline void epass_picker_refresh(epass_picker_t *p, size_t count, size_t selected,
                                        epass_picker_name_t name, void *context)
{
    if (selected >= count)
        selected = 0;
    size_t limit = count > EPASS_PICKER_ROWS ? count - EPASS_PICKER_ROWS : 0;
    if (p->first > limit)
        p->first = limit;
    if (selected < p->first)
        p->first = selected;
    if (selected - p->first >= EPASS_PICKER_ROWS)
        p->first = selected - EPASS_PICKER_ROWS + 1;
    char index[48];
    snprintf(index, sizeof index, "%zu / %zu", count ? selected + 1 : 0, count);
    lv_label_set_text(p->counter, index);
    lv_label_set_text(p->detail, count ? name(context, selected) : "");
    for (int i = 0; i < EPASS_PICKER_ROWS; ++i) {
        size_t item = p->first + i;
        if (item >= count) {
            lv_obj_add_flag(p->row[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(p->row[i], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(p->text[i], name(context, item));
        lv_obj_set_style_outline_width(p->row[i], item == selected ? 2 : 0, 0);
        lv_obj_set_style_bg_color(p->row[i], lv_color_hex(item == selected ? 0x292929 : 0x202020),
                                  0);
    }
    if (limit) {
        lv_obj_remove_flag(p->thumb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_y(p->thumb, p->height * (122 + (int)(380ULL * p->first / limit)) / 640);
    } else
        lv_obj_add_flag(p->thumb, LV_OBJ_FLAG_HIDDEN);
}
