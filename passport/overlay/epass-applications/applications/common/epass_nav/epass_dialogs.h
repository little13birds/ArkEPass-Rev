#pragma once

#include "epass_adjust.h"
#include "epass_theme.h"
#include "hal_input.h"

#include <lvgl.h>
#include <stdbool.h>
#include <stddef.h>

enum { EPASS_POPUP_MAX_ITEMS = 8 };

typedef enum {
    EPASS_DIALOG_NONE = 0,
    EPASS_DIALOG_MOVED,
    EPASS_DIALOG_CONFIRM,
    EPASS_DIALOG_CANCEL,
    EPASS_DIALOG_ITEM_BASE = 100,
} epass_dialog_result_t;

/* Centered 2-button confirm modal matching sonix_music's exit_overlay. */
typedef struct {
    lv_obj_t *card;
    lv_obj_t *title;
    lv_obj_t *subtitle;
    lv_obj_t *btns[2];
    lv_obj_t *btn_labels[2];
    bool visible;
    bool destructive;
    int selected; /* 0 = cancel (left), 1 = confirm (right) */
    int tag;
} epass_confirm_t;

void epass_confirm_init(epass_confirm_t *dlg, int w, int h,
                        const lv_font_t *body, const lv_font_t *mini);
void epass_confirm_open(epass_confirm_t *dlg, const char *title, const char *subtitle,
                        const char *cancel_text, const char *confirm_text,
                        bool destructive, int initial_selected, int tag);
void epass_confirm_close(epass_confirm_t *dlg);
epass_dialog_result_t epass_confirm_handle_event(epass_confirm_t *dlg,
                                                 const hal_input_event_t *event);
void epass_confirm_deinit(epass_confirm_t *dlg);

/* Centered vertical action popup matching sonix_music's popup_overlay. */
typedef struct {
    lv_obj_t *card;
    lv_obj_t *title;
    lv_obj_t *subtitle;
    lv_obj_t *divider;
    lv_obj_t *btns[EPASS_POPUP_MAX_ITEMS];
    lv_obj_t *labels[EPASS_POPUP_MAX_ITEMS];
    bool danger[EPASS_POPUP_MAX_ITEMS];
    size_t count;
    size_t selected;
    bool visible;
    int tag;
    epass_adjust_t hold;
} epass_popup_menu_t;

void epass_popup_menu_init(epass_popup_menu_t *menu, int w, int h,
                           const lv_font_t *body, const lv_font_t *mini);
void epass_popup_menu_open(epass_popup_menu_t *menu, const char *title, const char *subtitle,
                           const char *const *items, size_t count, size_t initial,
                           int danger_mask, int tag);
void epass_popup_menu_close(epass_popup_menu_t *menu);
void epass_popup_menu_move(epass_popup_menu_t *menu, int dir);
/* Returns EPASS_DIALOG_ITEM_BASE + selected index on KEY3, EPASS_DIALOG_CANCEL on KEY4. */
epass_dialog_result_t epass_popup_menu_handle_event(epass_popup_menu_t *menu,
                                                    const hal_input_event_t *event);
void epass_popup_menu_tick(epass_popup_menu_t *menu);
void epass_popup_menu_deinit(epass_popup_menu_t *menu);

/* Scrollable read-only details page modeled after sonix_music's details_ui. */
typedef struct {
    lv_obj_t *root;
    lv_obj_t *title;
    lv_obj_t *hint;
    lv_obj_t *scroll;
    lv_obj_t *text;
    int height;
    bool visible;
    epass_adjust_t hold;
} epass_details_t;

void epass_details_init(epass_details_t *dlg, int w, int h,
                        const lv_font_t *title_font, const lv_font_t *body_font);
void epass_details_open(epass_details_t *dlg, const char *title, const char *text);
void epass_details_set_text(epass_details_t *dlg, const char *text);
void epass_details_close(epass_details_t *dlg);
epass_dialog_result_t epass_details_handle_event(epass_details_t *dlg,
                                                 const hal_input_event_t *event);
void epass_details_tick(epass_details_t *dlg);
void epass_details_deinit(epass_details_t *dlg);
