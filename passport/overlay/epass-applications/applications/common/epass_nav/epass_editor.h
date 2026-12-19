#pragma once

#include "epass_adjust.h"
#include "hal_input.h"

/* The caller owns the persisted value. Only EPASS_EDIT_SAVE commits a draft. */
typedef enum {
    EPASS_EDIT_IDLE,
    EPASS_EDIT_CHANGED,
    EPASS_EDIT_SAVE,
    EPASS_EDIT_CANCEL
} epass_edit_result_t;

typedef enum { EPASS_EDIT_CHOICE, EPASS_EDIT_REPEAT, EPASS_EDIT_ACCELERATE } epass_edit_mode_t;

typedef struct {
    int min, max, value;
    epass_edit_mode_t mode;
    epass_adjust_t hold;
    bool at_edge;
} epass_editor_t;

static inline void epass_editor_begin(epass_editor_t *ed, int min, int max, int value,
                                      epass_edit_mode_t mode)
{
    if (max < min)
        max = min;
    *ed = (epass_editor_t){.min = min,
                           .max = max,
                           .mode = mode,
                           .value = value < min   ? min
                                    : value > max ? max
                                                  : value};
}

static inline epass_edit_result_t epass_editor_step(epass_editor_t *ed, int delta, bool clamp)
{
    int64_t next = (int64_t)ed->value + delta;
    if (clamp) {
        if (next < ed->min)
            next = ed->min;
        if (next > ed->max)
            next = ed->max;
    } else {
        int64_t n = (int64_t)ed->max - ed->min + 1;
        next = ed->min + ((next - ed->min) % n + n) % n;
    }
    if (next == ed->value)
        return EPASS_EDIT_IDLE;
    ed->value = (int)next;
    return EPASS_EDIT_CHANGED;
}

static inline epass_edit_result_t epass_editor_event(epass_editor_t *ed, const hal_input_event_t *e,
                                                     uint32_t now)
{
    if (e->repeat)
        return EPASS_EDIT_IDLE;
    if (e->key == HAL_KEY_3 || e->key == HAL_KEY_4) {
        if (!e->pressed)
            return EPASS_EDIT_IDLE;
        epass_adjust_cancel(&ed->hold);
        return e->key == HAL_KEY_3 ? EPASS_EDIT_SAVE : EPASS_EDIT_CANCEL;
    }
    if (e->key != HAL_KEY_1 && e->key != HAL_KEY_2)
        return EPASS_EDIT_IDLE;
    int dir = e->key == HAL_KEY_1 ? -1 : 1;
    if (ed->mode == EPASS_EDIT_CHOICE)
        return e->pressed ? epass_editor_step(ed, dir, false) : EPASS_EDIT_IDLE;
    if (e->pressed) {
        if (ed->hold.dir == dir)
            return EPASS_EDIT_IDLE;
        ed->at_edge = dir < 0 ? ed->value == ed->min : ed->value == ed->max;
        epass_adjust_begin(&ed->hold, dir, now);
        if (!ed->at_edge)
            return epass_editor_step(ed, dir, true);
    } else if (epass_adjust_end(&ed->hold, dir, now) == EPASS_ADJUST_SHORT && ed->at_edge) {
        /* Only a short tap wraps. Holding at an edge must never jump to the other end. */
        return epass_editor_step(ed, dir, false);
    }
    return EPASS_EDIT_IDLE;
}

static inline epass_edit_result_t epass_editor_tick(epass_editor_t *ed, uint32_t now)
{
    uint32_t held;
    bool fast = ed->mode == EPASS_EDIT_ACCELERATE;
    if (!epass_adjust_poll_ex(&ed->hold, now, fast ? 150u : 180u, &held))
        return EPASS_EDIT_IDLE;
    return epass_editor_step(ed, ed->hold.dir * (fast && held >= 1200 ? 2 : 1), true);
}
