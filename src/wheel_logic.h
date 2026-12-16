/*
 * wheel_logic.h - pure decision logic for WheelLock (no Windows headers).
 *
 * Kept separate so it can be unit-tested on any OS.
 *
 * Modes:
 *   WL_NORMAL     - everything passes (state right after the app starts)
 *   WL_DOWN_ONLY  - wheel-up events are dropped, wheel-down passes
 *   WL_UP_ONLY    - wheel-down events are dropped, wheel-up passes
 *
 * A double right-click (second press within the double-click time and
 * distance of the first) toggles NORMAL -> DOWN -> UP -> DOWN -> UP ...
 * The second press and its release are swallowed so apps only see one
 * ordinary right-click. Every other mouse event passes untouched.
 */
#ifndef WHEEL_LOGIC_H
#define WHEEL_LOGIC_H

#include <stdint.h>

typedef enum { WL_NORMAL = 0, WL_DOWN_ONLY = 1, WL_UP_ONLY = 2 } wl_mode;
typedef enum { WL_PASS = 0, WL_BLOCK = 1, WL_BLOCK_TOGGLED = 2 } wl_result;

typedef struct {
    wl_mode  mode;
    int      have_prev;      /* an earlier right-press is waiting for a partner */
    int      prev_released;  /* ...and we saw its release (never pair a held button) */
    uint32_t prev_time;      /* time (ms) of that press */
    long     prev_x, prev_y; /* position of that press */
    int      swallowing;     /* we blocked a press, so block its release too */
    uint32_t dbl_time;       /* max ms between the two presses */
    long     dbl_cx, dbl_cy; /* max distance box (full width / height) */
} wl_state;

static inline void wl_init(wl_state *s, uint32_t dbl_time, long cx, long cy)
{
    s->mode = WL_NORMAL;
    s->have_prev = 0;
    s->prev_released = 0;
    s->prev_time = 0;
    s->prev_x = s->prev_y = 0;
    s->swallowing = 0;
    s->dbl_time = dbl_time;
    s->dbl_cx = cx < 1 ? 1 : cx;
    s->dbl_cy = cy < 1 ? 1 : cy;
}

static inline wl_mode wl_next_mode(wl_mode m)
{
    return (m == WL_DOWN_ONLY) ? WL_UP_ONLY : WL_DOWN_ONLY;
}

static inline void wl_set_mode(wl_state *s, wl_mode m)
{
    s->mode = m;
}

static inline long wl_abs(long v) { return v < 0 ? -v : v; }

/* Right button pressed. Returns WL_BLOCK_TOGGLED when this press completed a
 * double right-click (mode changed, press must be swallowed), else WL_PASS. */
static inline wl_result wl_on_rdown(wl_state *s, uint32_t t, long x, long y)
{
    /* Safety: if a swallowed press never got its release, stop swallowing so
     * we can never eat the release of a normal click. */
    s->swallowing = 0;

    if (s->have_prev && s->prev_released &&
        (uint32_t)(t - s->prev_time) <= s->dbl_time &&   /* wrap-safe */
        wl_abs(x - s->prev_x) * 2 <= s->dbl_cx &&
        wl_abs(y - s->prev_y) * 2 <= s->dbl_cy) {
        s->mode = wl_next_mode(s->mode);
        s->have_prev = 0;          /* a third click starts a fresh pair */
        s->swallowing = 1;
        return WL_BLOCK_TOGGLED;
    }
    s->have_prev = 1;
    s->prev_released = 0;
    s->prev_time = t;
    s->prev_x = x;
    s->prev_y = y;
    return WL_PASS;
}

/* Right button released. Blocks only the release of a swallowed press. */
static inline wl_result wl_on_rup(wl_state *s)
{
    if (s->swallowing) {
        s->swallowing = 0;
        return WL_BLOCK;
    }
    s->prev_released = 1;
    return WL_PASS;
}

/* Any other mouse button pressed: like Windows, that breaks a double-click. */
static inline void wl_on_other_button(wl_state *s)
{
    s->have_prev = 0;
}

/* Vertical wheel. delta > 0 = up (away from you), delta < 0 = down. */
static inline wl_result wl_on_wheel(const wl_state *s, int delta)
{
    if (s->mode == WL_DOWN_ONLY && delta > 0) return WL_BLOCK;
    if (s->mode == WL_UP_ONLY   && delta < 0) return WL_BLOCK;
    return WL_PASS;
}

static inline const char *wl_mode_name(wl_mode m)
{
    switch (m) {
    case WL_DOWN_ONLY: return "DOWN only";
    case WL_UP_ONLY:   return "UP only";
    default:           return "Normal";
    }
}

#endif /* WHEEL_LOGIC_H */
