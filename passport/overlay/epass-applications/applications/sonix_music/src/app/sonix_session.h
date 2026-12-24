#pragma once

#include <stdbool.h>

typedef struct {
    int listener, client;
} sonix_session_t;

enum { SONIX_SESSION_CLIENT, SONIX_SESSION_SERVER, SONIX_SESSION_DIRECT };
/* Run before initializing libraries or starting any worker. */
int sonix_session_start(sonix_session_t *session);
int sonix_session_stop_background(void);
bool sonix_session_client_alive(const sonix_session_t *session);
void sonix_session_detach(sonix_session_t *session);
/* Returns 1 for foreground request, -1 for stop, 0 for timeout/invalid request. */
int sonix_session_poll(sonix_session_t *session, int timeout_ms);
void sonix_session_close(sonix_session_t *session);
