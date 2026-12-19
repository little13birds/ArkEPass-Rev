#include "epass_nav.h"
#include "epass_volume_overlay.h"

#include <stdio.h>

static int clicks;
static unsigned volume = 5;
static epass_volume_overlay_t overlay;

static void clicked(lv_event_t *event)
{
    (void)event;
    ++clicks;
}

static unsigned get_volume(void *user)
{
    (void)user;
    return volume;
}

static void set_volume(void *user, unsigned value)
{
    (void)user;
    volume = value;
}

static void long_enter(void *user)
{
    (void)user;
    epass_volume_overlay_show(&overlay);
}

static int require(bool pass, const char *message)
{
    if (pass)
        return 0;
    fprintf(stderr, "%s\n", message);
    return 1;
}

int main(void)
{
    lv_init();
    lv_display_t *display = lv_display_create(360, 640);
    if (require(display != NULL, "display"))
        return 1;

    lv_obj_t *first = lv_button_create(lv_screen_active());
    lv_obj_t *second = lv_button_create(lv_screen_active());
    lv_obj_add_event_cb(second, clicked, LV_EVENT_CLICKED, NULL);

    epass_nav_t nav;
    epass_nav_init(&nav, NULL, NULL);
    epass_nav_add(&nav, first);
    epass_nav_add(&nav, second);
    epass_nav_set_long_enter(&nav, 380, long_enter, NULL);
    epass_volume_overlay_init(&overlay, get_volume, set_volume, NULL);

    epass_nav_key(&nav, EPASS_NAV_NEXT);
    if (require(lv_group_get_focused(nav.group) == second, "focus movement"))
        return 1;
    hal_input_event_t press = { .key = HAL_KEY_3, .pressed = true };
    hal_input_event_t release = { .key = HAL_KEY_3, .pressed = false };
    epass_nav_handle_hal_event(&nav, &press);
    epass_nav_handle_hal_event(&nav, &release);
    if (require(clicks == 1 && !overlay.visible, "short enter"))
        return 1;

    epass_nav_handle_hal_event(&nav, &press);
    lv_tick_inc(400);
    epass_nav_tick(&nav);
    epass_volume_overlay_handle_event(&overlay, &release);
    if (require(clicks == 1 && overlay.visible, "long enter"))
        return 1;
    hal_input_event_t up = { .key = HAL_KEY_2, .pressed = true };
    epass_volume_overlay_handle_event(&overlay, &up);
    if (require(volume == 5 && lv_group_get_focused(nav.group) == second,
                "volume waits for short release"))
        return 1;
    hal_input_event_t up_release = { .key = HAL_KEY_2, .pressed = false };
    epass_volume_overlay_handle_event(&overlay, &up_release);
    if (require(volume == 6, "short volume +1"))
        return 1;
    epass_volume_overlay_handle_event(&overlay, &up);
    lv_tick_inc(EPASS_ADJUST_HOLD_MS);
    epass_volume_overlay_tick(&overlay);
    lv_tick_inc(180);
    epass_volume_overlay_tick(&overlay);
    epass_volume_overlay_handle_event(&overlay, &up_release);
    if (require(volume == 8, "long volume repeats without release step"))
        return 1;
    epass_volume_overlay_handle_event(&overlay, &press);
    if (require(!overlay.visible, "confirm dismisses volume"))
        return 1;
    epass_volume_overlay_show(&overlay);
    hal_input_event_t back = { .key = HAL_KEY_4, .pressed = true };
    epass_volume_overlay_handle_event(&overlay, &back);
    if (require(!overlay.visible, "back dismisses volume"))
        return 1;

    epass_volume_overlay_deinit(&overlay);
    lv_display_delete(display);
    epass_nav_deinit(&nav);
    return 0;
}
