#pragma once

#include "../port/platform.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct ebook_ui ebook_ui_t;

/* `initial_path` opens an associated book immediately; NULL shows the home
 * screen. The UI owns no platform resources. */
ebook_ui_t *ebook_ui_create(ebook_platform_t *platform, const char *initial_path);
void ebook_ui_destroy(ebook_ui_t *ui);
void ebook_ui_handle_key(ebook_ui_t *ui, const hal_input_event_t *event);
void ebook_ui_tick(ebook_ui_t *ui, uint32_t now);
bool ebook_ui_should_exit(const ebook_ui_t *ui);
