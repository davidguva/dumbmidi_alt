/* Battery level from the raw divider reading. Header-only; the only outside call is battery_raw(). */
#pragma once
#include <stdint.h>

/* CALIBRATION: placeholders, and they are per board: the SMK-37 reads a mux channel, the FM-1 reads
 * PB1, and the two dividers need not match. Measure both on a real unit (BATT_DEBUG 1 shows the raw
 * value on screen): charge the pack fully and note the raw value -> BATT_RAW_FULL; let it run down to
 * the cutoff and note the raw value -> BATT_RAW_EMPTY. No public firmware documents this divider.
 * The two pairs hold the same numbers until someone measures them. */
#if BOARD_SMK37
#ifndef BATT_RAW_FULL
#define BATT_RAW_FULL 900
#endif
#ifndef BATT_RAW_EMPTY
#define BATT_RAW_EMPTY 600
#endif
#else
#ifndef BATT_RAW_FULL
#define BATT_RAW_FULL 900
#endif
#ifndef BATT_RAW_EMPTY
#define BATT_RAW_EMPTY 600
#endif
#endif
/* 1: print the raw median next to the icon (calibration) */
#ifndef BATT_DEBUG
#define BATT_DEBUG 0
#endif

#define BATT_POLL_MS 500u
#define BATT_SAMPLES 8
#define BATT_HYST 5 /* percent: the shown level only moves when it differs by more than this */
#define BATT_LOW_PCT 30
#define BATT_CRIT_PCT 15

enum { BATT_UNKNOWN = 0, BATT_NORMAL, BATT_LOW, BATT_CRITICAL };

static int32_t batt_raw = -1; /* median of the last batch; -1: no reading yet */
static uint8_t batt_pct = 0;
static uint8_t batt_pct_shown = 0;
static uint8_t batt_state = BATT_UNKNOWN;
static uint8_t batt_changed = 1;
static uint32_t batt_next;

static void battery_poll(uint32_t now) {
  if ((int32_t)(now - batt_next) < 0) {
    return;
  }
  batt_next = now + BATT_POLL_MS;
  int32_t s[BATT_SAMPLES];
  int got = 0;
  for (int i = 0; i < BATT_SAMPLES; i++) {
    int32_t r = battery_raw();
    if (r >= 0) {
      s[got++] = r;
    }
  }
  if (!got) {
    batt_raw = -1;
    if (batt_state != BATT_UNKNOWN) {
      batt_state = BATT_UNKNOWN;
      batt_changed = 1;
    }
    return;
  }
  for (int i = 1; i < got; i++) { /* insertion sort, at most 8 entries */
    int32_t v = s[i];
    int j = i - 1;
    while (j >= 0 && s[j] > v) {
      s[j + 1] = s[j];
      j--;
    }
    s[j + 1] = v;
  }
  batt_raw = (got & 1) ? s[got / 2] : (s[got / 2 - 1] + s[got / 2]) / 2;
  int span = BATT_RAW_FULL - BATT_RAW_EMPTY;
  int pct = span > 0 ? (int)((batt_raw - BATT_RAW_EMPTY) * 100 / span) : 0;
  if (pct < 0) {
    pct = 0;
  }
  if (pct > 100) {
    pct = 100;
  }
  batt_pct = (uint8_t)pct;
  if (batt_pct > batt_pct_shown + BATT_HYST || batt_pct + BATT_HYST < batt_pct_shown || batt_pct == 0 ||
      batt_pct == 100) {
    batt_pct_shown = batt_pct;
    batt_changed = 1; /* the gauge follows the level, not only the state */
  }
  uint8_t st = batt_pct_shown <= BATT_CRIT_PCT ? BATT_CRITICAL
                : batt_pct_shown <= BATT_LOW_PCT ? BATT_LOW
                                                 : BATT_NORMAL;
  if (st != batt_state) {
    batt_state = st;
    batt_changed = 1;
  }
}

/* 1 once after a state change, then 0: the caller redraws the icon */
static int battery_take_changed(void) {
  int c = batt_changed;
  batt_changed = 0;
  return c;
}
