/* Unit tests for wheel_logic.h. Build & run:  gcc -Wall -Wextra -o t tests/test_logic.c && ./t */
#include <stdio.h>
#include <stdlib.h>
#include "../src/wheel_logic.h"

static int fails = 0, checks = 0;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { fails++; \
    printf("FAIL line %d: %s\n", __LINE__, msg); } } while (0)

static wl_state fresh(void) { wl_state s; wl_init(&s, 500, 8, 8); return s; }

/* one full click: press + release; returns the press result, *up gets release result */
static wl_result click(wl_state *s, uint32_t t, long x, long y, wl_result *up)
{
    wl_result d = wl_on_rdown(s, t, x, y);
    wl_result u = wl_on_rup(s);
    if (up) *up = u;
    return d;
}

int main(void)
{
    wl_result up;

    /* 1. starts in normal mode, wheel passes both ways */
    { wl_state s = fresh();
      CHECK(s.mode == WL_NORMAL, "starts NORMAL");
      CHECK(wl_on_wheel(&s, 120) == WL_PASS, "normal: up passes");
      CHECK(wl_on_wheel(&s, -120) == WL_PASS, "normal: down passes");
      CHECK(wl_on_wheel(&s, 0) == WL_PASS, "normal: zero passes"); }

    /* 2. single right click passes untouched and keeps mode */
    { wl_state s = fresh();
      CHECK(click(&s, 1000, 50, 50, &up) == WL_PASS, "single click press passes");
      CHECK(up == WL_PASS, "single click release passes");
      CHECK(s.mode == WL_NORMAL, "single click: no mode change"); }

    /* 3. double right-click -> DOWN only; 2nd press+release swallowed */
    { wl_state s = fresh();
      CHECK(click(&s, 1000, 50, 50, &up) == WL_PASS && up == WL_PASS, "dbl: 1st click passes");
      CHECK(click(&s, 1200, 51, 49, &up) == WL_BLOCK_TOGGLED, "dbl: 2nd press swallowed+toggled");
      CHECK(up == WL_BLOCK, "dbl: 2nd release swallowed");
      CHECK(s.mode == WL_DOWN_ONLY, "dbl: now DOWN only");
      CHECK(wl_on_wheel(&s, 120) == WL_BLOCK, "down-only: up blocked");
      CHECK(wl_on_wheel(&s, 15) == WL_BLOCK, "down-only: small hi-res up blocked");
      CHECK(wl_on_wheel(&s, -120) == WL_PASS, "down-only: down passes");
      CHECK(wl_on_wheel(&s, -15) == WL_PASS, "down-only: small hi-res down passes");
      /* release after the toggle must not swallow later normal clicks */
      CHECK(click(&s, 5000, 50, 50, &up) == WL_PASS && up == WL_PASS, "later single click passes");

      /* 4. double again -> UP only */
      CHECK(click(&s, 5300, 50, 50, &up) == WL_BLOCK_TOGGLED && up == WL_BLOCK, "2nd dbl toggles");
      CHECK(s.mode == WL_UP_ONLY, "now UP only");
      CHECK(wl_on_wheel(&s, -120) == WL_BLOCK, "up-only: down blocked");
      CHECK(wl_on_wheel(&s, 120) == WL_PASS, "up-only: up passes");

      /* 5. and back to DOWN (never back to NORMAL by clicking) */
      click(&s, 9000, 10, 10, NULL);
      CHECK(click(&s, 9100, 10, 10, NULL) == WL_BLOCK_TOGGLED, "3rd dbl toggles");
      CHECK(s.mode == WL_DOWN_ONLY, "UP -> DOWN"); }

    /* 6. too slow = two normal clicks */
    { wl_state s = fresh();
      click(&s, 1000, 50, 50, NULL);
      CHECK(click(&s, 1501, 50, 50, &up) == WL_PASS && up == WL_PASS, "501 ms apart: no toggle");
      CHECK(s.mode == WL_NORMAL, "slow: still NORMAL");
      /* exactly at the limit counts as double (Windows uses <=) */
      CHECK(click(&s, 2001, 50, 50, &up) == WL_BLOCK_TOGGLED, "exactly 500 ms: toggles"); }

    /* 7. too far apart = two normal clicks */
    { wl_state s = fresh();
      click(&s, 1000, 50, 50, NULL);
      CHECK(click(&s, 1100, 55, 50, NULL) == WL_PASS, "5 px apart (box 8 -> +-4): no toggle");
      CHECK(s.mode == WL_NORMAL, "far: still NORMAL"); }
    { wl_state s = fresh();
      click(&s, 1000, 50, 50, NULL);
      CHECK(click(&s, 1100, 54, 46, NULL) == WL_BLOCK_TOGGLED, "exactly 4 px both axes: toggles"); }
    { wl_state s = fresh();
      click(&s, 1000, 50, 50, NULL);
      CHECK(click(&s, 1100, 50, 300, NULL) == WL_PASS, "250 px apart vertically: no toggle"); }

    /* 8. triple click toggles once; 4 quick clicks toggle twice */
    { wl_state s = fresh();
      click(&s, 1000, 5, 5, NULL);
      click(&s, 1100, 5, 5, NULL);
      CHECK(click(&s, 1200, 5, 5, &up) == WL_PASS && up == WL_PASS, "3rd click passes normally");
      CHECK(s.mode == WL_DOWN_ONLY, "triple: toggled once");
      CHECK(click(&s, 1300, 5, 5, NULL) == WL_BLOCK_TOGGLED, "4th click pairs with 3rd");
      CHECK(s.mode == WL_UP_ONLY, "quad: toggled twice"); }

    /* 9. tick-count wrap-around (GetTickCount wraps every 49.7 days) */
    { wl_state s = fresh();
      click(&s, 0xFFFFFF00u, 1, 1, NULL);
      CHECK(click(&s, 0x00000050u, 1, 1, NULL) == WL_BLOCK_TOGGLED, "wrap: 336 ms across wrap toggles");
      wl_state s2 = fresh();
      click(&s2, 0x00000050u, 1, 1, NULL);
      CHECK(click(&s2, 0xFFFFFF00u, 1, 1, NULL) == WL_PASS, "time going backwards: no toggle"); }

    /* 10. a lost release never makes us eat a later normal release */
    { wl_state s = fresh();
      click(&s, 1000, 5, 5, NULL);
      CHECK(wl_on_rdown(&s, 1100, 5, 5) == WL_BLOCK_TOGGLED, "toggle press");
      /* release lost (e.g. hook skipped); next real click arrives */
      CHECK(wl_on_rdown(&s, 4000, 5, 5) == WL_PASS, "next press passes");
      CHECK(wl_on_rup(&s) == WL_PASS, "its release passes (not eaten)"); }

    /* 11. right-drag (press, move, release) then single click elsewhere */
    { wl_state s = fresh();
      CHECK(wl_on_rdown(&s, 1000, 100, 100) == WL_PASS, "drag press passes");
      CHECK(wl_on_rup(&s) == WL_PASS, "drag release passes");
      CHECK(click(&s, 1300, 400, 100, NULL) == WL_PASS, "click far from drag start: no toggle"); }

    /* 12. menu-set mode, then double-click continues the cycle */
    { wl_state s = fresh();
      wl_set_mode(&s, WL_UP_ONLY);
      click(&s, 1000, 0, 0, NULL); click(&s, 1050, 0, 0, NULL);
      CHECK(s.mode == WL_DOWN_ONLY, "from menu UP -> dbl -> DOWN");
      wl_set_mode(&s, WL_NORMAL);
      CHECK(wl_on_wheel(&s, 120) == WL_PASS && wl_on_wheel(&s, -120) == WL_PASS, "menu NORMAL passes all");
      click(&s, 3000, 0, 0, NULL); click(&s, 3050, 0, 0, NULL);
      CHECK(s.mode == WL_DOWN_ONLY, "NORMAL -> dbl -> DOWN"); }

    /* 13. negative screen coords (multi-monitor left of primary) */
    { wl_state s = fresh();
      click(&s, 1000, -1500, -20, NULL);
      CHECK(click(&s, 1100, -1497, -23, NULL) == WL_BLOCK_TOGGLED, "negative coords double works"); }

    /* 15. 1st press never released (lost/held) -> 2nd press must NOT be eaten */
    { wl_state s = fresh();
      CHECK(wl_on_rdown(&s, 1000, 5, 5) == WL_PASS, "press 1 (release lost)");
      CHECK(wl_on_rdown(&s, 1100, 5, 5) == WL_PASS, "press 2 passes: never pair an unreleased press");
      CHECK(wl_on_rup(&s) == WL_PASS, "release 2 passes");
      CHECK(s.mode == WL_NORMAL, "no toggle"); }

    /* 16. right, left, right (fast) is not a double right-click (matches Windows) */
    { wl_state s = fresh();
      click(&s, 1000, 5, 5, NULL);
      wl_on_other_button(&s);
      CHECK(click(&s, 1150, 5, 5, &up) == WL_PASS && up == WL_PASS, "R,L,R: 2nd right click passes");
      CHECK(s.mode == WL_NORMAL, "R,L,R: no toggle");
      CHECK(click(&s, 1300, 5, 5, NULL) == WL_BLOCK_TOGGLED, "...a real double after it still works"); }

    /* 17. wheel between the two clicks does not break the double (also matches Windows) */
    { wl_state s = fresh();
      click(&s, 1000, 5, 5, NULL);
      wl_on_wheel(&s, -120);
      CHECK(click(&s, 1150, 5, 5, NULL) == WL_BLOCK_TOGGLED, "R,wheel,R toggles"); }

    /* 14. random fuzz: invariants hold for 200k random events */
    { wl_state s = fresh(); uint32_t t = 0; srand(12345);
      int pending_swallow = 0, bad = 0;
      for (int i = 0; i < 200000; i++) {
          int ev = rand() % 4;
          t += (uint32_t)(rand() % 700);
          if (ev == 3) {
              wl_on_other_button(&s);
          } else if (ev == 0) {
              wl_result r = wl_on_rdown(&s, t, rand() % 12, rand() % 12);
              pending_swallow = (r == WL_BLOCK_TOGGLED);
              wl_result u = wl_on_rup(&s);
              if ((u == WL_BLOCK) != pending_swallow) bad++;
              pending_swallow = 0;
          } else {
              int d = (rand() % 2 ? 1 : -1) * (1 + rand() % 240);
              wl_result r = wl_on_wheel(&s, d);
              if (s.mode == WL_NORMAL && r != WL_PASS) bad++;
              if (s.mode == WL_DOWN_ONLY && (r == WL_BLOCK) != (d > 0)) bad++;
              if (s.mode == WL_UP_ONLY && (r == WL_BLOCK) != (d < 0)) bad++;
          }
      }
      CHECK(bad == 0, "fuzz invariants"); }

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
