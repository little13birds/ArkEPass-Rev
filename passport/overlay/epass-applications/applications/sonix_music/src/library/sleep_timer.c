#include "sleep_timer.h"

static const unsigned minutes[SONIX_SLEEP_CHOICES] = {0, 0, 15, 30, 60, 90};

unsigned sonix_sleep_timer_cycle(sonix_sleep_timer_t *timer, uint32_t now_ms)
{
    timer->choice = (timer->choice + 1) % SONIX_SLEEP_CHOICES;
    timer->deadline_ms = minutes[timer->choice] ? now_ms + minutes[timer->choice] * 60000u : 0;
    return minutes[timer->choice];
}

unsigned sonix_sleep_timer_remaining(const sonix_sleep_timer_t *timer, uint32_t now_ms)
{
    if (timer->choice <= SONIX_SLEEP_TRACK_END || (int32_t)(timer->deadline_ms - now_ms) <= 0)
        return 0;
    uint32_t delta = timer->deadline_ms - now_ms;
    return (delta + 59999u) / 60000u;
}

bool sonix_sleep_timer_is_track_end(const sonix_sleep_timer_t *timer)
{
    return timer->choice == SONIX_SLEEP_TRACK_END;
}

bool sonix_sleep_timer_expired(const sonix_sleep_timer_t *timer, uint32_t now_ms)
{
    return timer->choice > SONIX_SLEEP_TRACK_END && (int32_t)(now_ms - timer->deadline_ms) >= 0;
}

void sonix_sleep_timer_clear(sonix_sleep_timer_t *timer)
{
    timer->choice = 0;
    timer->deadline_ms = 0;
}
