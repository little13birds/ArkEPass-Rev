#pragma once

#include "port/platform.h"
#include "player/mediaplayer.h"
#include <stdbool.h>

typedef struct vp_ui vp_ui_t;

vp_ui_t *vp_ui_create(vp_platform_t *platform, mediaplayer_t *mp, const char *path);
void vp_ui_destroy(vp_ui_t *ui);

void vp_ui_handle_key_event(vp_ui_t *ui, const vp_key_event_t *ev);
void vp_ui_tick(vp_ui_t *ui);
bool vp_ui_should_exit(vp_ui_t *ui);
