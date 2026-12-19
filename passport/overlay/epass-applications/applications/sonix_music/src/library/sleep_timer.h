#ifndef PASSPORT_SONIX_SLEEP_TIMER_H
#define PASSPORT_SONIX_SLEEP_TIMER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    unsigned choice;
    uint32_t deadline_ms;
} sonix_sleep_timer_t;

enum {
    SONIX_SLEEP_TRACK_END = 1,
    SONIX_SLEEP_CHOICES = 6,
};

/* Off, Track End, 15, 30, 60, 90 minutes. This is a session timer, not persistent state. */
unsigned sonix_sleep_timer_cycle(sonix_sleep_timer_t *timer, uint32_t now_ms);
unsigned sonix_sleep_timer_remaining(const sonix_sleep_timer_t *timer, uint32_t now_ms);
bool sonix_sleep_timer_is_track_end(const sonix_sleep_timer_t *timer);
bool sonix_sleep_timer_expired(const sonix_sleep_timer_t *timer, uint32_t now_ms);
void sonix_sleep_timer_clear(sonix_sleep_timer_t *timer);

#endif
