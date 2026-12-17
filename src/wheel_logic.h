/*
 * wheel_logic.h - pure decision logic for WheelLock (no Windows headers).
 *
 * Kept separate so it can be unit-tested on any OS.
 *
 * Modes:
 *   WL_NORMAL     - everything passes untouched (state right after start)
 *   WL_DOWN_ONLY  - wheel-up events are dropped, wheel-down passes
 *   WL_UP_ONLY    - wheel-down events are dropped, wheel-up passes
 *
 * Switching: a double-click of the "trigger" button (left or right, chosen
 * by the app) toggles NORMAL -> DOWN -> UP -> DOWN -> UP ...
 *   - swallow_second = 1 (right-click trigger): the 2nd press and its release
 *     are consumed, so apps only see one right-click.
 *   - swallow_second = 0 (left-click trigger): nothing is consumed, apps still
 *     get their normal double-click.
 *   - toggle_cooldown: after a switch, no new switch for this many ms, so a
 *     triple/quad click can't switch twice.
 *
 * While locked (DOWN only / UP only):
 *   - step_delay: allowed-direction wheel events closer than this to the last
 *     accepted one are dropped (one roll = one step, no double steps).
 *   - fixed = 1: an accepted event is dropped too and reported as WL_BLOCK_STEP;
 *     the app then injects a scroll of a fixed size, so every step is equal.
 *     With step_delay = 0 a step needs one full notch (120) of wheel travel,
 *     so tiny high-resolution events add up instead of each being a step.
 */
#ifndef WHEEL_LOGIC_H
#define WHEEL_LOGIC_H

#include <stdint.h>

typedef enum { WL_NORMAL = 0, WL_DOWN_ONLY = 1, WL_UP_ONLY = 2 } wl_mode;
typedef enum {
    WL_PASS = 0,          /* let the event through                         */
    WL_BLOCK = 1,         /* drop the event                                */
    WL_BLOCK_TOGGLED = 2, /* mode switched; drop this press                */
    WL_PASS_TOGGLED = 3,  /* mode switched; let this press through         */
    WL_BLOCK_STEP = 4     /* drop it; the app injects one fixed-size step  */
} wl_result;

typedef struct {
    wl_mode  mode;
    /* double-click switch */
    int      swallow_second;   /* config: consume 2nd press+release          */
    int      have_prev;        /* an earlier press is waiting for a partner  */
    int      prev_released;    /* ...and we saw its release                  */
    uint32_t prev_time;
    long     prev_x, prev_y;
    int      swallowing;       /* we blocked a press, so block its release   */
    uint32_t dbl_time;         /* max ms between the two presses             */
    long     dbl_cx, dbl_cy;   /* max distance box (full width / height)     */
    int      have_toggle;
    uint32_t last_toggle;
    uint32_t toggle_cooldown;  /* config: ms after a switch with no switch   */
    /* wheel */
    int      fixed;            /* config: replace steps by fixed-size steps  */
    uint32_t step_delay;       /* config: min ms between accepted steps      */
    int      have_step;
    uint32_t last_step;
    uint32_t accum;            /* fixed + no delay: wheel travel since last step */
    int      have_wheel;
    uint32_t last_wheel;       /* time of the last allowed-direction wheel event */
} wl_state;

/* Defaults = plain behaviour: swallow 2nd click, no cooldown, no delay, no
 * fixed steps. The app then calls wl_configure / sets toggle_cooldown. */
static inline void wl_init(wl_state *s, uint32_t dbl_time, long cx, long cy)
{
    s->mode = WL_NORMAL;
    s->swallow_second = 1;
    s->have_prev = 0;
    s->prev_released = 0;
    s->prev_time = 0;
    s->prev_x = s->prev_y = 0;
    s->swallowing = 0;
    s->dbl_time = dbl_time;
    s->dbl_cx = cx < 1 ? 1 : cx;
    s->dbl_cy = cy < 1 ? 1 : cy;
    s->have_toggle = 0;
    s->last_toggle = 0;
    s->toggle_cooldown = 0;
    s->fixed = 0;
    s->step_delay = 0;
    s->have_step = 0;
    s->last_step = 0;
    s->accum = 0;
    s->have_wheel = 0;
    s->last_wheel = 0;
}

static inline void wl_configure(wl_state *s, int swallow_second, int fixed, uint32_t step_delay)
{
    if (s->swallow_second != swallow_second) s->have_prev = 0;  /* trigger changed */
    s->swallow_second = swallow_second;
    s->fixed = fixed;
    s->step_delay = step_delay;
    s->accum = 0;
}

static inline wl_mode wl_next_mode(wl_mode m)
{
    return (m == WL_DOWN_ONLY) ? WL_UP_ONLY : WL_DOWN_ONLY;
}

static inline void wl_set_mode(wl_state *s, wl_mode m)
{
    s->mode = m;
    s->have_step = 0;
    s->accum = 0;
}

static inline long wl_abs(long v) { return v < 0 ? -v : v; }

/* Trigger button pressed. Returns WL_BLOCK_TOGGLED / WL_PASS_TOGGLED when this
 * press completed a double-click (mode changed), else WL_PASS. */
static inline wl_result wl_on_tdown(wl_state *s, uint32_t t, long x, long y)
{
    /* Safety: if a swallowed press never got its release, stop swallowing so
     * we can never eat the release of a normal click. */
    s->swallowing = 0;

    int cooling = s->have_toggle &&
                  (uint32_t)(t - s->last_toggle) < s->toggle_cooldown;

    if (!cooling && s->have_prev && s->prev_released &&
        (uint32_t)(t - s->prev_time) <= s->dbl_time &&   /* wrap-safe */
        wl_abs(x - s->prev_x) * 2 <= s->dbl_cx &&
        wl_abs(y - s->prev_y) * 2 <= s->dbl_cy) {
        s->mode = wl_next_mode(s->mode);
        s->have_prev = 0;          /* a third click starts a fresh pair */
        s->have_toggle = 1;
        s->last_toggle = t;
        s->have_step = 0;
        s->accum = 0;
        if (s->swallow_second) {
            s->swallowing = 1;
            return WL_BLOCK_TOGGLED;
        }
        return WL_PASS_TOGGLED;
    }
    s->have_prev = 1;
    s->prev_released = 0;
    s->prev_time = t;
    s->prev_x = x;
    s->prev_y = y;
    return WL_PASS;
}

/* Trigger button released. Blocks only the release of a swallowed press. */
static inline wl_result wl_on_tup(wl_state *s)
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

/* Direction check only. delta > 0 = up (away from you), delta < 0 = down. */
static inline wl_result wl_on_wheel(const wl_state *s, int delta)
{
    if (s->mode == WL_DOWN_ONLY && delta > 0) return WL_BLOCK;
    if (s->mode == WL_UP_ONLY   && delta < 0) return WL_BLOCK;
    return WL_PASS;
}

/* Full wheel decision at time t (ms): direction, input delay, fixed steps. */
static inline wl_result wl_on_wheel_t(wl_state *s, int delta, uint32_t t)
{
    if (s->mode == WL_NORMAL || delta == 0) return WL_PASS;
    if (wl_on_wheel(s, delta) == WL_BLOCK) return WL_BLOCK;
    if (s->have_step && (uint32_t)(t - s->last_step) < s->step_delay)
        return WL_BLOCK;                         /* too soon after last step */
    if (s->fixed && s->step_delay == 0) {
        /* No delay: a step per full notch of travel, so a high-resolution
         * wheel's many tiny events can't each become a whole step. Leftover
         * travel from an earlier roll (> 300 ms ago) is forgotten. */
        if (s->have_wheel && (uint32_t)(t - s->last_wheel) > 300) s->accum = 0;
        s->have_wheel = 1;
        s->last_wheel = t;
        s->accum += (uint32_t)(delta < 0 ? -delta : delta);
        if (s->accum < 120) return WL_BLOCK;
        s->accum -= 120;
        if (s->accum > 120 * 4) s->accum = 120 * 4;   /* never build up a big backlog */
    }
    s->have_step = 1;
    s->last_step = t;
    return s->fixed ? WL_BLOCK_STEP : WL_PASS;
}

/* Backwards-compatible names (right-click trigger). */
#define wl_on_rdown wl_on_tdown
#define wl_on_rup   wl_on_tup

static inline const char *wl_mode_name(wl_mode m)
{
    switch (m) {
    case WL_DOWN_ONLY: return "DOWN only";
    case WL_UP_ONLY:   return "UP only";
    default:           return "Normal";
    }
}

#endif /* WHEEL_LOGIC_H */
