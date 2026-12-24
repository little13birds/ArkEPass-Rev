#pragma once
#include "epass_theme.h"
#include <lvgl.h>
static inline lv_obj_t *epass_caption(lv_obj_t *parent, const lv_font_t *f, uint32_t color, int x,
                                      int y, int w, int h, const char *text)
{
    lv_obj_t *obj = lv_label_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_label_set_long_mode(obj, LV_LABEL_LONG_DOT);
    lv_label_set_text(obj, text);
    if (f)
        lv_obj_set_style_text_font(obj, f, 0);
    lv_obj_set_style_text_color(obj, lv_color_hex(color), 0);
    return obj;
}

static inline lv_obj_t *epass_panel(lv_obj_t *parent, int x, int y, int w, int h, int radius,
                                    uint32_t bg)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static inline void epass_choice_dialog_init(int w, int h, const lv_font_t *body,
                                             const lv_font_t *mini, lv_obj_t **overlay,
                                             lv_obj_t **title, lv_obj_t **value, lv_obj_t **desc, const char *instructions)
{
    (*overlay) = epass_panel(lv_layer_top(), (w * 40 / 360), (h * 180 / 640), (w * 280 / 360),
                             (h * 200 / 640), (w * 10 / 360), EPASS_COL_CARD);
    lv_obj_set_height((*overlay), LV_SIZE_CONTENT);
    lv_obj_set_style_border_width((*overlay), 1, 0);
    lv_obj_set_style_border_color((*overlay), lv_color_hex(EPASS_COL_CARD_BORDER), 0);
    lv_obj_set_flex_flow((*overlay), LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align((*overlay), LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor((*overlay), (w * 16 / 360), 0);
    lv_obj_set_style_pad_ver((*overlay), (h * 16 / 640), 0);
    lv_obj_set_style_pad_row((*overlay), (h * 10 / 640), 0);

    (*title) = lv_label_create((*overlay));
    lv_obj_set_width((*title), (w * 248 / 360));
    lv_obj_set_height((*title), LV_SIZE_CONTENT);
    lv_obj_set_style_text_font((*title), body, 0);
    lv_obj_set_style_text_color((*title), lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_align((*title), LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *val_pill =
        epass_panel((*overlay), 0, 0, (w * 248 / 360), (h * 44 / 640), (w * 8 / 360), EPASS_COL_BTN_FOCUS);
    (*value) = epass_caption(val_pill, body, 0xffffff, (w * 8 / 360), (h * 8 / 640),
                             (w * 232 / 360), (h * 28 / 640), "");
    lv_obj_set_style_text_align((*value), LV_TEXT_ALIGN_CENTER, 0);

    (*desc) = lv_label_create((*overlay));
    lv_obj_set_width((*desc), (w * 248 / 360));
    lv_obj_set_height((*desc), LV_SIZE_CONTENT);
    lv_obj_set_style_text_font((*desc), mini, 0);
    lv_obj_set_style_text_color((*desc), lv_color_hex(0xb6beca), 0);
    lv_obj_set_style_text_align((*desc), LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode((*desc), LV_LABEL_LONG_WRAP);

    lv_obj_t *hint = lv_label_create((*overlay));
    lv_obj_set_width(hint, (w * 248 / 360));
    lv_obj_set_height(hint, LV_SIZE_CONTENT);
    lv_obj_set_style_text_font(hint, mini, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x8c96a6), 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(hint, instructions);

    lv_obj_add_flag((*overlay), LV_OBJ_FLAG_HIDDEN);
}

static inline void epass_setting_dialog_init(int w, int h, const lv_font_t *body,
                                             const lv_font_t *mini, lv_obj_t **overlay,
                                             lv_obj_t **title, lv_obj_t **value, lv_obj_t **desc)
{
    epass_choice_dialog_init(w, h, body, mini, overlay, title, value, desc,
                             "1:-   2:+   3:保存   4:取消");
}
