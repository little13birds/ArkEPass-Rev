#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { EPASS_ADJUST_HOLD_MS = 400 };

typedef enum {
    EPASS_ADJUST_NONE,
    EPASS_ADJUST_SHORT,
    EPASS_ADJUST_LONG,
} epass_adjust_release_t;

typedef struct {
    uint32_t hold_ms;
    unsigned step;
} epass_ramp_tier_t;

typedef struct {
    int dir;
    uint32_t started_ms;
    uint32_t next_ms;
    bool repeated;
} epass_adjust_t;

static inline unsigned epass_ramp_step(const epass_ramp_tier_t *tiers, size_t count,
                                       uint32_t held_ms)
{
    unsigned step = (tiers && count > 0) ? tiers[0].step : 1u;
    for (size_t i = 0; i < count; ++i) {
        if (held_ms >= tiers[i].hold_ms)
            step = tiers[i].step;
        else
            break;
    }
    return step;
}

static inline void epass_adjust_cancel(epass_adjust_t *adjust)
{
    *adjust = (epass_adjust_t){0};
}

static inline void epass_adjust_begin(epass_adjust_t *adjust, int dir, uint32_t now)
{
    adjust->dir = dir;
    adjust->started_ms = now;
    adjust->next_ms = now + EPASS_ADJUST_HOLD_MS;
    adjust->repeated = false;
}

/* One adjustment per poll at most: a delayed UI frame never causes a burst. */
static inline bool epass_adjust_poll_ex(epass_adjust_t *adjust, uint32_t now,
                                        uint32_t interval_ms, uint32_t *held_ms)
{
    if (!adjust->dir || (int32_t)(now - adjust->next_ms) < 0)
        return false;
    uint32_t held = now - adjust->started_ms;
    adjust->repeated = true;
    adjust->next_ms = now + (interval_ms ? interval_ms : 180u);
    if (held_ms)
        *held_ms = held;
    return true;
}

static inline bool epass_adjust_poll(epass_adjust_t *adjust, uint32_t now,
                                     uint32_t *held_ms)
{
    return epass_adjust_poll_ex(adjust, now, 180u, held_ms);
}

static inline epass_adjust_release_t epass_adjust_end(epass_adjust_t *adjust,
                                                       int dir, uint32_t now)
{
    if (adjust->dir != dir)
        return EPASS_ADJUST_NONE;
    epass_adjust_release_t result = adjust->repeated ||
        (uint32_t)(now - adjust->started_ms) >= EPASS_ADJUST_HOLD_MS
        ? EPASS_ADJUST_LONG : EPASS_ADJUST_SHORT;
    epass_adjust_cancel(adjust);
    return result;
}
