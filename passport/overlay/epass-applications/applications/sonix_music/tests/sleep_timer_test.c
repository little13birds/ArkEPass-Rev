#include "sleep_timer.h"

#include <assert.h>
#include <stdint.h>

int main(void)
{
    sonix_sleep_timer_t timer = {0};
    uint32_t now = UINT32_MAX - 30000u;
    assert(sonix_sleep_timer_cycle(&timer, now) == 15);
    assert(sonix_sleep_timer_remaining(&timer, now) == 15);
    assert(!sonix_sleep_timer_expired(&timer, now + 14u * 60000u));
    assert(sonix_sleep_timer_remaining(&timer, now + 14u * 60000u) == 1);
    assert(sonix_sleep_timer_expired(&timer, now + 15u * 60000u));
    sonix_sleep_timer_clear(&timer);
    assert(!sonix_sleep_timer_expired(&timer, now + 20u * 60000u));
    assert(sonix_sleep_timer_cycle(&timer, now) == 15);
    assert(sonix_sleep_timer_cycle(&timer, now) == 30);
    assert(sonix_sleep_timer_cycle(&timer, now) == 60);
    assert(sonix_sleep_timer_cycle(&timer, now) == 90);
    assert(sonix_sleep_timer_cycle(&timer, now) == 0);
    assert(!sonix_sleep_timer_expired(&timer, now));
    return 0;
}
