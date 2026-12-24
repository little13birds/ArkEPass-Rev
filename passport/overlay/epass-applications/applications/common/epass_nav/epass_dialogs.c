#include "epass_dialogs.h"
#include "epass_widgets.h"

#include <string.h>

static void confirm_refresh(epass_confirm_t *dlg)
{
    for (int i = 0; i < 2; ++i) {
        bool foc = (dlg->selected == i);
        uint32_t bg = foc ? (i == 1 && dlg->destructive ? EPASS_COL_BTN_DANGER
                                                        : EPASS_COL_BTN_FOCUS)
                          : EPASS_COL_BTN_ALT;
        lv_obj_set_style_bg_color(dlg->btns[i], lv_color_hex(bg), 0);
    }
}

void epass_confirm_init(epass_confirm_t *dlg, int w, int h,
                        const lv_font_t *body, const lv_font_t *mini)
{
    memset(dlg, 0, sizeof(*dlg));
    int cw = epass_sx(w, 256), ch = epass_sy(h, 148);
    dlg->card = epass_panel(lv_layer_top(), (w - cw) / 2, epass_sy(h, 236),
                            cw, ch, epass_sx(w, 10), EPASS_COL_CARD);
    lv_obj_set_style_border_width(dlg->card, 1, 0);
    lv_obj_set_style_border_color(dlg->card, lv_color_hex(EPASS_COL_CARD_BORDER), 0);

    dlg->title = epass_caption(dlg->card, body, EPASS_COL_TEXT,
                               epass_sx(w, 16), epass_sy(h, 16),
                               epass_sx(w, 224), epass_sy(h, 26), "");
    lv_obj_set_style_text_align(dlg->title, LV_TEXT_ALIGN_CENTER, 0);

    dlg->subtitle = epass_caption(dlg->card, mini, EPASS_COL_SUBTEXT,
                                  epass_sx(w, 12), epass_sy(h, 46),
                                  epass_sx(w, 232), epass_sy(h, 22), "");
    lv_obj_set_style_text_align(dlg->subtitle, LV_TEXT_ALIGN_CENTER, 0);

    for (int i = 0; i < 2; ++i) {
        int bx = epass_sx(w, i == 0 ? 16 : 136);
        int bw = epass_sx(w, 104), bh = epass_sy(h, 42);
        dlg->btns[i] = epass_panel(dlg->card, bx, epass_sy(h, 86),
                                   bw, bh, epass_sx(w, 8), EPASS_COL_BTN_ALT);
        dlg->btn_labels[i] = epass_caption(dlg->btns[i], body, EPASS_COL_TEXT,
                                           epass_sx(w, 4), epass_sy(h, 8),
                                           bw - epass_sx(w, 8), epass_sy(h, 26), "");
        lv_obj_set_style_text_align(dlg->btn_labels[i], LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_obj_add_flag(dlg->card, LV_OBJ_FLAG_HIDDEN);
}

void epass_confirm_open(epass_confirm_t *dlg, const char *title, const char *subtitle,
                        const char *cancel_text, const char *confirm_text,
                        bool destructive, int initial_selected, int tag)
{
    if (!dlg || !dlg->card)
        return;
    dlg->visible = true;
    dlg->destructive = destructive;
    dlg->selected = initial_selected ? 1 : 0;
    dlg->tag = tag;
    lv_label_set_text(dlg->title, title ? title : "");
    lv_label_set_text(dlg->subtitle, subtitle ? subtitle : "");
    lv_label_set_text(dlg->btn_labels[0], cancel_text && *cancel_text ? cancel_text : "取消");
    lv_label_set_text(dlg->btn_labels[1], confirm_text && *confirm_text ? confirm_text : "确认");
    confirm_refresh(dlg);
    lv_obj_remove_flag(dlg->card, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(dlg->card);
}

void epass_confirm_close(epass_confirm_t *dlg)
{
    if (!dlg)
        return;
    dlg->visible = false;
    if (dlg->card)
        lv_obj_add_flag(dlg->card, LV_OBJ_FLAG_HIDDEN);
}

epass_dialog_result_t epass_confirm_handle_event(epass_confirm_t *dlg,
                                                 const hal_input_event_t *event)
{
    if (!dlg || !dlg->visible || !event || !event->pressed || event->repeat)
        return EPASS_DIALOG_NONE;
    if (event->key == HAL_KEY_1 || event->key == HAL_KEY_2) {
        dlg->selected = event->key == HAL_KEY_1 ? 0 : 1;
        confirm_refresh(dlg);
        return EPASS_DIALOG_MOVED;
    }
    if (event->key == HAL_KEY_3) {
        int sel = dlg->selected;
        epass_confirm_close(dlg);
        return sel == 1 ? EPASS_DIALOG_CONFIRM : EPASS_DIALOG_CANCEL;
    }
    if (event->key == HAL_KEY_4) {
        epass_confirm_close(dlg);
        return EPASS_DIALOG_CANCEL;
    }
    return EPASS_DIALOG_NONE;
}

void epass_confirm_deinit(epass_confirm_t *dlg)
{
    if (!dlg)
        return;
    if (dlg->card)
        lv_obj_delete(dlg->card);
    memset(dlg, 0, sizeof(*dlg));
}

static void popup_refresh(epass_popup_menu_t *menu)
{
    for (size_t i = 0; i < EPASS_POPUP_MAX_ITEMS; ++i) {
        if (i >= menu->count) {
            lv_obj_add_flag(menu->btns[i], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(menu->btns[i], LV_OBJ_FLAG_HIDDEN);
        bool foc = (i == menu->selected);
        uint32_t bg = foc ? EPASS_COL_BTN_FOCUS : EPASS_COL_BTN;
        uint32_t fg = foc ? EPASS_COL_TEXT
                          : (menu->danger[i] ? EPASS_COL_DANGER_TEXT : EPASS_COL_TEXT);
        lv_obj_set_style_bg_color(menu->btns[i], lv_color_hex(bg), 0);
        lv_obj_set_style_text_color(menu->labels[i], lv_color_hex(fg), 0);
    }
}

void epass_popup_menu_init(epass_popup_menu_t *menu, int w, int h,
                           const lv_font_t *body, const lv_font_t *mini)
{
    memset(menu, 0, sizeof(*menu));
    int cw = epass_sx(w, 280);
    menu->card = epass_panel(lv_layer_top(), (w - cw) / 2, epass_sy(h, 120),
                             cw, epass_sy(h, 160), epass_sx(w, 10), EPASS_COL_CARD);
    lv_obj_set_height(menu->card, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(menu->card, epass_sy(h, 540), 0);
    lv_obj_set_style_border_width(menu->card, 1, 0);
    lv_obj_set_style_border_color(menu->card, lv_color_hex(EPASS_COL_CARD_BORDER), 0);
    lv_obj_set_flex_flow(menu->card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(menu->card, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(menu->card, epass_sx(w, 12), 0);
    lv_obj_set_style_pad_ver(menu->card, epass_sy(h, 10), 0);
    lv_obj_set_style_pad_row(menu->card, epass_sy(h, 5), 0);

    menu->title = lv_label_create(menu->card);
    lv_obj_set_width(menu->title, epass_sx(w, 256));
    lv_obj_set_height(menu->title, LV_SIZE_CONTENT);
    if (body)
        lv_obj_set_style_text_font(menu->title, body, 0);
    lv_obj_set_style_text_color(menu->title, lv_color_hex(EPASS_COL_TEXT), 0);
    lv_obj_set_style_text_align(menu->title, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(menu->title, LV_LABEL_LONG_DOT);
    lv_label_set_text(menu->title, "");

    menu->subtitle = lv_label_create(menu->card);
    lv_obj_set_width(menu->subtitle, epass_sx(w, 256));
    lv_obj_set_height(menu->subtitle, LV_SIZE_CONTENT);
    if (mini)
        lv_obj_set_style_text_font(menu->subtitle, mini, 0);
    lv_obj_set_style_text_color(menu->subtitle, lv_color_hex(EPASS_COL_SUBTEXT), 0);
    lv_obj_set_style_text_align(menu->subtitle, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(menu->subtitle, LV_LABEL_LONG_DOT);
    lv_label_set_text(menu->subtitle, "");

    menu->divider = epass_panel(menu->card, 0, 0, epass_sx(w, 256), 1, 0, 0x353942);

    for (size_t i = 0; i < EPASS_POPUP_MAX_ITEMS; ++i) {
        int bw = epass_sx(w, 256), bh = epass_sy(h, 36);
        menu->btns[i] = epass_panel(menu->card, 0, 0, bw, bh, epass_sx(w, 6), EPASS_COL_BTN);
        menu->labels[i] = epass_caption(menu->btns[i], body, EPASS_COL_TEXT,
                                        epass_sx(w, 12), epass_sy(h, 4),
                                        bw - epass_sx(w, 24), epass_sy(h, 28), "");
        lv_obj_set_style_text_align(menu->labels[i], LV_TEXT_ALIGN_CENTER, 0);
    }
    lv_obj_add_flag(menu->card, LV_OBJ_FLAG_HIDDEN);
}

void epass_popup_menu_open(epass_popup_menu_t *menu, const char *title, const char *subtitle,
                           const char *const *items, size_t count, size_t initial,
                           int danger_mask, int tag)
{
    if (!menu || !menu->card || !items || !count)
        return;
    if (count > EPASS_POPUP_MAX_ITEMS)
        count = EPASS_POPUP_MAX_ITEMS;
    menu->count = count;
    menu->selected = initial < count ? initial : 0;
    menu->tag = tag;
    menu->visible = true;
    epass_adjust_cancel(&menu->hold);

    bool has_title = title && *title;
    bool has_sub = subtitle && *subtitle;
    if (has_title) {
        lv_label_set_text(menu->title, title);
        lv_obj_remove_flag(menu->title, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(menu->title, LV_OBJ_FLAG_HIDDEN);
    }
    if (has_sub) {
        lv_label_set_text(menu->subtitle, subtitle);
        lv_obj_remove_flag(menu->subtitle, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(menu->subtitle, LV_OBJ_FLAG_HIDDEN);
    }
    if (has_title || has_sub)
        lv_obj_remove_flag(menu->divider, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(menu->divider, LV_OBJ_FLAG_HIDDEN);

    for (size_t i = 0; i < count; ++i) {
        menu->danger[i] = (danger_mask & (1 << i)) != 0;
        lv_label_set_text(menu->labels[i], items[i] ? items[i] : "");
    }
    popup_refresh(menu);
    lv_obj_remove_flag(menu->card, LV_OBJ_FLAG_HIDDEN);
    lv_obj_update_layout(menu->card);
    lv_obj_center(menu->card);
    lv_obj_move_foreground(menu->card);
}

void epass_popup_menu_close(epass_popup_menu_t *menu)
{
    if (!menu)
        return;
    menu->visible = false;
    epass_adjust_cancel(&menu->hold);
    if (menu->card)
        lv_obj_add_flag(menu->card, LV_OBJ_FLAG_HIDDEN);
}

void epass_popup_menu_move(epass_popup_menu_t *menu, int dir)
{
    if (!menu || !menu->count || !dir)
        return;
    int n = (int)menu->count;
    int next = ((int)menu->selected + dir % n + n) % n;
    menu->selected = (size_t)next;
    popup_refresh(menu);
}

epass_dialog_result_t epass_popup_menu_handle_event(epass_popup_menu_t *menu,
                                                    const hal_input_event_t *event)
{
    if (!menu || !menu->visible || !event)
        return EPASS_DIALOG_NONE;
    if (event->key == HAL_KEY_1 || event->key == HAL_KEY_2) {
        int dir = event->key == HAL_KEY_1 ? -1 : 1;
        if (event->pressed && !event->repeat) {
            epass_adjust_begin(&menu->hold, dir, lv_tick_get());
            epass_popup_menu_move(menu, dir);
            return EPASS_DIALOG_MOVED;
        }
        if (!event->pressed)
            epass_adjust_end(&menu->hold, dir, lv_tick_get());
        return EPASS_DIALOG_NONE;
    }
    if (!event->pressed || event->repeat)
        return EPASS_DIALOG_NONE;
    if (event->key == HAL_KEY_3) {
        size_t sel = menu->selected;
        epass_popup_menu_close(menu);
        return (epass_dialog_result_t)(EPASS_DIALOG_ITEM_BASE + (int)sel);
    }
    if (event->key == HAL_KEY_4) {
        epass_popup_menu_close(menu);
        return EPASS_DIALOG_CANCEL;
    }
    return EPASS_DIALOG_NONE;
}

void epass_popup_menu_tick(epass_popup_menu_t *menu)
{
    if (!menu || !menu->visible)
        return;
    if (epass_adjust_poll_ex(&menu->hold, lv_tick_get(), EPASS_KEY_REPEAT_MS, NULL))
        epass_popup_menu_move(menu, menu->hold.dir);
}

void epass_popup_menu_deinit(epass_popup_menu_t *menu)
{
    if (!menu)
        return;
    if (menu->card)
        lv_obj_delete(menu->card);
    memset(menu, 0, sizeof(*menu));
}

void epass_details_init(epass_details_t *dlg, int w, int h,
                        const lv_font_t *title_font, const lv_font_t *body_font)
{
    memset(dlg, 0, sizeof(*dlg));
    dlg->height = h;
    dlg->root = epass_panel(lv_layer_top(), 0, 0, w, h, 0, EPASS_COL_BG_LIST);

    lv_obj_t *hdr = epass_panel(dlg->root, 0, 0, w, epass_sy(h, 48), 0, EPASS_COL_HEADER);
    dlg->title = epass_caption(hdr, title_font ? title_font : body_font, EPASS_COL_TEXT,
                               epass_sx(w, 14), epass_sy(h, 9),
                               epass_sx(w, 220), epass_sy(h, 34), "");
    dlg->hint = epass_caption(hdr, body_font, EPASS_COL_MUTED,
                              epass_sx(w, 236), epass_sy(h, 14),
                              epass_sx(w, 110), epass_sy(h, 24), "3 / 4 返回");
    lv_obj_set_style_text_align(dlg->hint, LV_TEXT_ALIGN_RIGHT, 0);

    dlg->scroll = epass_panel(dlg->root, epass_sx(w, 20), epass_sy(h, 62),
                              epass_sx(w, 320), h - epass_sy(h, 76), 0, EPASS_COL_BG_LIST);
    lv_obj_add_flag(dlg->scroll, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(dlg->scroll, LV_DIR_VER);

    dlg->text = lv_label_create(dlg->scroll);
    lv_obj_set_pos(dlg->text, 0, 0);
    lv_obj_set_width(dlg->text, epass_sx(w, 312));
    lv_label_set_long_mode(dlg->text, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_line_space(dlg->text, epass_sy(h, 6), 0);
    if (body_font)
        lv_obj_set_style_text_font(dlg->text, body_font, 0);
    lv_obj_set_style_text_color(dlg->text, lv_color_hex(EPASS_COL_TEXT), 0);
    lv_label_set_text(dlg->text, "");

    lv_obj_add_flag(dlg->root, LV_OBJ_FLAG_HIDDEN);
}

void epass_details_open(epass_details_t *dlg, const char *title, const char *text)
{
    if (!dlg || !dlg->root)
        return;
    dlg->visible = true;
    epass_adjust_cancel(&dlg->hold);
    lv_label_set_text(dlg->title, title ? title : "");
    lv_label_set_text(dlg->text, text ? text : "");
    lv_obj_scroll_to_y(dlg->scroll, 0, LV_ANIM_OFF);
    lv_obj_remove_flag(dlg->root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(dlg->root);
}

void epass_details_set_text(epass_details_t *dlg, const char *text)
{
    if (!dlg || !dlg->text)
        return;
    lv_label_set_text(dlg->text, text ? text : "");
}

void epass_details_close(epass_details_t *dlg)
{
    if (!dlg)
        return;
    dlg->visible = false;
    epass_adjust_cancel(&dlg->hold);
    if (dlg->root)
        lv_obj_add_flag(dlg->root, LV_OBJ_FLAG_HIDDEN);
}

epass_dialog_result_t epass_details_handle_event(epass_details_t *dlg,
                                                 const hal_input_event_t *event)
{
    if (!dlg || !dlg->visible || !event)
        return EPASS_DIALOG_NONE;
    if (event->key == HAL_KEY_1 || event->key == HAL_KEY_2) {
        int dir = event->key == HAL_KEY_1 ? -1 : 1;
        if (event->pressed && !event->repeat) {
            epass_adjust_begin(&dlg->hold, dir, lv_tick_get());
            lv_obj_scroll_by(dlg->scroll, 0,
                             dir < 0 ? epass_sy(dlg->height, 72) : -epass_sy(dlg->height, 72),
                             LV_ANIM_OFF);
            return EPASS_DIALOG_MOVED;
        }
        if (!event->pressed)
            epass_adjust_end(&dlg->hold, dir, lv_tick_get());
        return EPASS_DIALOG_NONE;
    }
    if (!event->pressed || event->repeat)
        return EPASS_DIALOG_NONE;
    if (event->key == HAL_KEY_3 || event->key == HAL_KEY_4) {
        epass_details_close(dlg);
        return EPASS_DIALOG_CANCEL;
    }
    return EPASS_DIALOG_NONE;
}

void epass_details_tick(epass_details_t *dlg)
{
    static const epass_ramp_tier_t tiers[] = {
        { 0u, 72u }, { 1000u, 144u }, { 2400u, 240u }
    };
    if (!dlg || !dlg->visible)
        return;
    uint32_t held;
    if (epass_adjust_poll_ex(&dlg->hold, lv_tick_get(), 140u, &held)) {
        int px = (int)epass_ramp_step(tiers, 3u, held);
        lv_obj_scroll_by(dlg->scroll, 0,
                         dlg->hold.dir < 0 ? epass_sy(dlg->height, px)
                                           : -epass_sy(dlg->height, px),
                         LV_ANIM_OFF);
    }
}

void epass_details_deinit(epass_details_t *dlg)
{
    if (!dlg)
        return;
    if (dlg->root)
        lv_obj_delete(dlg->root);
    memset(dlg, 0, sizeof(*dlg));
}
