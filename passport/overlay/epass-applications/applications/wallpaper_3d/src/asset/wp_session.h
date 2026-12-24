#pragma once
#include "wp_asset.h"

#define WP_LIMIT 256
#define WP_MANAGER_UUID "7b9a43d2-6b2f-4e8d-9d40-2f89f1c3a501"
typedef char wp_id_t[WP_UUID_LEN];
/* The foreground launcher terminates PRTS. Only stable IDs cross that boundary. */
typedef struct {
    wp_id_t current;
    wp_id_t requested;
    wp_id_t order[WP_LIMIT];
} wp_session_t;

bool wp_session_begin(const wp_session_t *s);
bool wp_session_read(wp_session_t *s);
bool wp_session_apply(const wp_session_t *s, const char *id);
void wp_session_clear(void);
int wp_session_rank(const wp_session_t *s, const char *id);
bool wp_desktop_save(const char *id);
/* Consume once, after PRTS has reloaded and ordered all validated operators. */
int wp_desktop_resume(const wp_session_t *available);
