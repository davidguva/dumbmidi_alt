# Battery Indicator, Livelier Screen, Build-Time Config — Implementation Plan

> **As built (branch `feature/battery-screen-config`, 2026-12-10):** the code blocks below are the
> plan, not the firmware. What shipped differs in these points:
>
> - the colours are per channel (`DMB_C_BG_R` / `_G` / `_B`), not the `DMB_C_*_RGB` shape the plan shows:
>   `RGB(r, g, b)` counts its arguments before it expands them, so it cannot take one macro for three
>   channels;
> - the ambient layer repaints only its band (y 26..163), and the text helpers re-tint that band with the
>   drift instead of clearing it flat, so the band keeps its colour while the unit is played;
> - a ripple frame runs only while a ring is alive: the frame that retires the last ring still runs and
>   leaves the band clean, and after that the band is not repainted until a new ring is spawned;
> - the ambient layer and the ripples are the SMK-37's (`#if BOARD_SMK37`); the battery icon is on both
>   boards;
> - a ripple's brightness fades with the ring's age, not with its velocity (the plan's code, not the
>   design spec's wording);
> - the frame-cost model does not hold while playing: a note change dirties rows 0..239 (the whole screen,
>   ~72 ms), and the two layers' flushes add up to ~74 % of the main loop's time, so the "~41 ms
>   worst-case frame" only covers the ambient-only and ripple-only passes.

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a battery level icon, an ambient background with note-reactive ripples, and a `settings.json` → `src/app_config.h` build-time config to the DUMBMIDI firmware.

**Architecture:** The app is one file, `src/main.c` (~1975 lines), compiled into the chip firmware and also textually included by `tests/host_render.c` for host tests. New app code stays header-only (`src/battery.h`, generated `src/app_config.h`). One new platform call, `battery_raw()`, hides the board difference (SMK-37 analog mux C address 7; FM-1 ADC channel 3). Screen work is split into two independently redrawn regions so no frame costs more than ~41 ms.

**Tech Stack:** C (gnu11, no libc, no float, no malloc), JieLi pi32v2 toolchain via Docker (not run here), Python 3 for the config generator, GitHub Actions for the compile gate.

**Spec:** `docs/superpowers/specs/2026-12-10-battery-screen-config-design.md`

## Global Constraints

- Target board is the SMK-37 Pro; the FM-1 build (`BOARD_SMK37=0`) must keep compiling and behaving as today.
- No float, no 64-bit division, no `malloc`/`free`/`printf`/`strlen`/`sin` — `tools/build.py:227-237` rejects them. Integer math only.
- `src/**` must not contain HAL register macros, `volatile` casts or register literals — `tools/build.py:304-332` (`mmio_check`) fails the build otherwise. All hardware access goes through `platform/fm1.h`.
- New app code must be header-only or added to the include list in `tests/host_render.c`, which includes `src/main.c` textually (`tests/host_render.c:244`).
- Screen: 240x240, RGB565, ~0.3 ms per dirty row. Never redraw the whole screen on a timer.
- Memory caps: XIP app ~581 KiB, RAM 96 KiB, POOL 336 KiB (`platform/app.ld:13-17`).
- Every new macro gets an `#ifndef` fallback in `src/main.c` equal to today's behaviour, so a missing or partial `src/app_config.h` still compiles.
- This machine has no C compiler (`gcc`, `clang`, `cc`, `cl` all absent). Host tests and the chip build cannot be run locally; the compile gate is the GitHub Actions run in Task 8. Python 3.14 is available, so `tools/gen_config.py` is tested locally.
- Branch: `feature/battery-screen-config`. Commit after every task. Do not touch `main`.

## File map

| File | Responsibility |
| --- | --- |
| `platform/fm1.h` | declare `battery_raw()` |
| `platform/fm1.c` | implement `battery_raw()` for both boards |
| `tests/host_render.c` | stub `battery_raw()`, assert the battery poll |
| `src/battery.h` | new: sampling, median, percent, hysteresis, state |
| `src/app_config.h` | new, generated: `DMB_*` macros |
| `settings.json` | new: the file a user edits |
| `tools/gen_config.py` | new: validate `settings.json`, write `src/app_config.h` |
| `src/main.c` | icon, ambient, ripples, config defaults |
| `README.md` | document config, calibration, debug flag |

---

### Task 1: Platform battery API

**Files:**
- Modify: `platform/fm1.h` (after line 153, `uint32_t master_knob(void);`)
- Modify: `platform/fm1.c` (add near the other small public wrappers, after `platform_poll()` ends at line 659)
- Modify: `tests/host_render.c` (add stub before `#include "../src/main.c"` at line 244)

**Interfaces:**
- Consumes: nothing.
- Produces: `int32_t battery_raw(void)` — returns 0..1023, or -1 when there is no reading.

- [ ] **Step 1: Declare the API in `platform/fm1.h`**

Insert after `uint32_t master_knob(void);`:

```c
/* ---- battery: the raw divider reading, 0..1023, or -1 when there is none (never sampled, or the
 * conversion timed out). SMK-37: analog mux C, address 7. FM-1: PB1 on ADC channel 3. The divider ratio
 * is not documented anywhere: the app maps raw values to a level with its own calibration constants.
 * Poll it from loop(), a few times a second; it is not filtered. */
int32_t battery_raw(void);
```

- [ ] **Step 2: Implement it in `platform/fm1.c`**

`platform/fm1.c` includes `smk_input.h` on the SMK-37 (line 20) and `fm1_adc.h` on the FM-1 (line 28); both provide `fm1_adc_read()` and `FM1_ADC_BATT` (the SMK stand-in returns `fm1_in.batt`, or -1 while it is still 0). One implementation covers both. Add after `platform_poll()`:

```c
int32_t battery_raw(void) {
  return fm1_adc_read(FM1_ADC_BATT);
}
```

- [ ] **Step 3: Stub it for the host test**

In `tests/host_render.c`, before `#include "../src/main.c"`:

```c
/* ---- the battery: -1 until the test switches it on */
static int32_t host_batt = -1;
int32_t battery_raw(void) { return host_batt; }
```

- [ ] **Step 4: Check it compiles conceptually**

No local compiler. Verify by reading: `fm1.h` is included by both `fm1.c` and `host_render.c`; `fm1_adc_read` and `FM1_ADC_BATT` are in scope in `fm1.c` for both boards (`platform/hal/smk_input.h:710-718`, `platform/hal/fm1_adc.h:16,29`).

- [ ] **Step 5: Commit**

```bash
git add platform/fm1.h platform/fm1.c tests/host_render.c
git commit -m "Add battery_raw() platform call for both boards"
```

---

### Task 2: Battery sampling, percent and icon

**Files:**
- Create: `src/battery.h`
- Modify: `src/main.c` (includes at 14-16; palette at 19-25; `draw_main_status` at 558-585; `draw_perform` at 847-862; `loop()` tail at 1968-1970)
- Modify: `tests/host_render.c` (assertion in `main()`)

**Interfaces:**
- Consumes: `int32_t battery_raw(void)` from Task 1.
- Produces: `void battery_poll(uint32_t now)`, `int battery_take_changed(void)`, `uint8_t batt_state`, `int32_t batt_raw`, `uint8_t batt_pct_shown`, `enum { BATT_UNKNOWN, BATT_NORMAL, BATT_LOW, BATT_CRITICAL }`.

- [ ] **Step 1: Write `src/battery.h`**

```c
/* Battery level from the raw divider reading. Header-only; the only outside call is battery_raw(). */
#pragma once
#include <stdint.h>

/* CALIBRATION: placeholders. Measure both on a real unit (BATT_DEBUG 1 shows the raw value on screen):
 * charge the pack fully and note the raw value -> BATT_RAW_FULL; let it run down to the cutoff and note
 * the raw value -> BATT_RAW_EMPTY. No public firmware documents this divider. */
#ifndef BATT_RAW_FULL
#define BATT_RAW_FULL 900
#endif
#ifndef BATT_RAW_EMPTY
#define BATT_RAW_EMPTY 600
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
  if (batt_raw >= 0 && (int32_t)(now - batt_next) < 0) {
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
```

- [ ] **Step 2: Include it and add the icon colours in `src/main.c`**

After `#include "mapping.h"` (line 16):

```c
#include "battery.h"
```

After `#define C_SEL RGB(14, 46, 48)` (line 25):

```c
#define C_BATT_LOW RGB(255, 170, 40)
#define C_BATT_CRIT RGB(255, 70, 60)
```

- [ ] **Step 3: Add `draw_battery()` and the dirty flag**

Add above `draw_main_status()` (line 558):

```c
/* the battery icon: its own strip between OCT and the mode letters, redrawn on its own (d_batt) */
static uint8_t d_batt = 1;

static void draw_battery(void) {
  rect(88, 0, 48, 26, C_BG);
  if (batt_state == BATT_UNKNOWN) {
    return;
  }
  if (batt_state == BATT_CRITICAL && ((millis() / 250u) & 1u)) {
    return; /* 2 Hz blink while critical */
  }
  uint16_t col = batt_state == BATT_CRITICAL ? C_BATT_CRIT : batt_state == BATT_LOW ? C_BATT_LOW : C_MUT;
  const int x = 96, y = 7, w = 24, h = 11;
  frame(x, y, w, h, col);
  rect(x + w, y + 3, 2, 5, col); /* the nub */
  int segs = (batt_pct_shown * 4 + 99) / 100; /* 0..4 */
  for (int i = 0; i < segs; i++) {
    rect(x + 2 + i * 5, y + 2, 4, h - 4, col);
  }
#if BATT_DEBUG
  char b[12];
  format_int(b, batt_raw);
  aa_text(x + w + 6, 1, b, C_MUT, AA_SMALL);
#endif
}
```

- [ ] **Step 4: Call it from the status strip and the redraw path**

In `draw_main_status()`, after the `BLE` block (line 584), add:

```c
  draw_battery();
```

In `draw_perform()` (line 847), before `d_page = d_chord = ... = 0;` add:

```c
  if (d_batt) {
    draw_battery();
    d_batt = 0;
  }
```

- [ ] **Step 5: Poll in `loop()`**

In `loop()`, before `redraw();` (line 1970):

```c
  {
    static uint32_t blink_at;
    uint32_t now = millis();
    battery_poll(now);
    if (battery_take_changed() || (batt_state == BATT_CRITICAL && (now / 250u) != (blink_at / 250u))) {
      d_batt = 1;
    }
    blink_at = now;
  }
```

- [ ] **Step 6: Assert it in the host test**

In `tests/host_render.c`, in `main()` right after `setup(); tick(); ppm("build/host-perform.ppm");` (lines 323-325) add:

```c
  /* the battery: no reading yet -> unknown; a reading -> a level */
  if (batt_state != BATT_UNKNOWN) {
    printf("battery: a level before any reading\n");
    return 1;
  }
  host_batt = 750;
  for (int i = 0; i < 60; i++) tick(); /* 600 ms: one poll batch */
  if (batt_state != BATT_NORMAL || batt_raw != 750) {
    printf("battery: state %d raw %d, want %d and 750\n", batt_state, batt_raw, BATT_NORMAL);
    return 1;
  }
```

- [ ] **Step 7: Check for conflicts**

Confirm by reading: the strip x 88..136 does not overlap `OCT` (drawn from x 14, `AA_SMALL` 13 px tall, at most ~7 glyphs wide ≈ 60 px) nor the mode letters (from x 150). `format_int` and `aa_text` are already used in `main.c`.

- [ ] **Step 8: Commit**

```bash
git add src/battery.h src/main.c tests/host_render.c
git commit -m "Add battery sampling and status-strip icon"
```

---

### Task 3: Config generator and `settings.json`

**Files:**
- Create: `settings.json`
- Create: `tools/gen_config.py`
- Create: `src/app_config.h` (generated, committed)

**Interfaces:**
- Consumes: nothing.
- Produces: `src/app_config.h` with the macros listed below; `DMB_BUILD_ID` (16-bit CRC of the generated body).

- [ ] **Step 1: Write `settings.json`**

```json
{
  "midi": {
    "channel": 1,
    "keys_base_note": 48,
    "pad_type": "cc",
    "pad_first": 102,
    "knob_cc_a_first": 21,
    "knob_cc_b_first": 31,
    "fader_cc": [7, 11, 91, 93, 71, 74, 72, 73],
    "button_cc_first": 41
  },
  "display": {
    "background": [8, 10, 14],
    "text": [232, 238, 246],
    "muted": [112, 124, 142],
    "accent": [64, 224, 196],
    "pad_brightness": 150,
    "ambient": true,
    "ambient_fps": 8,
    "ripples": true,
    "ripple_fps": 25,
    "ripple_count": 8
  },
  "startup": {
    "ble": true,
    "arp": false,
    "chord": false,
    "scale": false,
    "bpm": 120,
    "transpose": 0
  }
}
```

- [ ] **Step 2: Write `tools/gen_config.py`**

```python
#!/usr/bin/env python3
"""settings.json -> src/app_config.h.

Run from anywhere: python tools/gen_config.py
The header is committed, so the Docker build and the host tests need no change.
Every value is validated; anything wrong stops the script with a message naming the key.
"""
import json
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "settings.json"
OUT = ROOT / "src" / "app_config.h"

SCHEMA = {
    "midi": ["channel", "keys_base_note", "pad_type", "pad_first", "knob_cc_a_first", "knob_cc_b_first",
             "fader_cc", "button_cc_first"],
    "display": ["background", "text", "muted", "accent", "pad_brightness", "ambient", "ambient_fps",
                "ripples", "ripple_fps", "ripple_count"],
    "startup": ["ble", "arp", "chord", "scale", "bpm", "transpose"],
}


def fail(msg):
    raise SystemExit(f"settings.json: {msg}")


def section(cfg, name):
    s = cfg.get(name)
    if not isinstance(s, dict):
        fail(f'"{name}" must be an object')
    bad = sorted(set(s) - set(SCHEMA[name]))
    if bad:
        fail(f'unknown key in "{name}": {", ".join(bad)}')
    missing = sorted(set(SCHEMA[name]) - set(s))
    if missing:
        fail(f'missing key in "{name}": {", ".join(missing)}')
    return s


def num(v, lo, hi, what):
    if isinstance(v, bool) or not isinstance(v, int):
        fail(f"{what} must be an integer")
    if not lo <= v <= hi:
        fail(f"{what} must be {lo}..{hi}, got {v}")
    return v


def flag(v, what):
    if not isinstance(v, bool):
        fail(f"{what} must be true or false")
    return 1 if v else 0


def rgb(v, what):
    if not isinstance(v, list) or len(v) != 3:
        fail(f"{what} must be [r, g, b]")
    return ", ".join(str(num(c, 0, 255, f"{what} channel")) for c in v)


def main():
    try:
        cfg = json.loads(SRC.read_text(encoding="utf-8"))
    except FileNotFoundError:
        fail("file not found")
    except json.JSONDecodeError as e:
        fail(f"not valid JSON: {e}")
    if not isinstance(cfg, dict):
        fail("the top level must be an object")
    bad = sorted(set(cfg) - set(SCHEMA))
    if bad:
        fail(f"unknown section: {', '.join(bad)}")

    m, d, s = section(cfg, "midi"), section(cfg, "display"), section(cfg, "startup")

    channel = num(m["channel"], 1, 16, "midi.channel")
    keys = num(m["keys_base_note"], 0, 127, "midi.keys_base_note")
    if m["pad_type"] not in ("cc", "note"):
        fail('midi.pad_type must be "cc" or "note"')
    pad_note = 1 if m["pad_type"] == "note" else 0
    pad_first = num(m["pad_first"], 0, 112, "midi.pad_first")  # 16 pads: the last one must stay <= 127
    ka = num(m["knob_cc_a_first"], 0, 120, "midi.knob_cc_a_first")  # 8 knobs
    kb = num(m["knob_cc_b_first"], 0, 120, "midi.knob_cc_b_first")
    faders = m["fader_cc"]
    if not isinstance(faders, list) or len(faders) != 8:
        fail("midi.fader_cc must be a list of 8 numbers (bank A then bank B)")
    fader_cc = ", ".join(str(num(v, 0, 127, "midi.fader_cc entry")) for v in faders)
    btn = num(m["button_cc_first"], 0, 122, "midi.button_cc_first")  # 6 buttons

    pad_bright = num(d["pad_brightness"], 8, 255, "display.pad_brightness")
    amb_fps = num(d["ambient_fps"], 1, 15, "display.ambient_fps")
    rip_fps = num(d["ripple_fps"], 5, 30, "display.ripple_fps")
    rip_n = num(d["ripple_count"], 1, 8, "display.ripple_count")

    bpm = num(s["bpm"], 40, 240, "startup.bpm")
    transpose = num(s["transpose"], -24, 24, "startup.transpose")

    lines = [
        "/* Generated by tools/gen_config.py from settings.json. Do not edit: change settings.json and re-run.",
        " * python tools/gen_config.py */",
        "#pragma once",
        "",
        f"#define DMB_MIDI_CHANNEL {channel}",
        f"#define DMB_KEYS_BASE_NOTE {keys}",
        f"#define DMB_PAD_TYPE_NOTE {pad_note}",
        f"#define DMB_PAD_FIRST {pad_first}",
        f"#define DMB_KNOB_CC_A_FIRST {ka}",
        f"#define DMB_KNOB_CC_B_FIRST {kb}",
        f"#define DMB_FADER_CC {{ {fader_cc} }}",
        f"#define DMB_BUTTON_CC_FIRST {btn}",
        "",
        f"#define DMB_C_BG_RGB {rgb(d['background'], 'display.background')}",
        f"#define DMB_C_TXT_RGB {rgb(d['text'], 'display.text')}",
        f"#define DMB_C_MUT_RGB {rgb(d['muted'], 'display.muted')}",
        f"#define DMB_C_ACC_RGB {rgb(d['accent'], 'display.accent')}",
        f"#define DMB_PAD_BRIGHT {pad_bright}",
        f"#define DMB_AMBIENT {flag(d['ambient'], 'display.ambient')}",
        f"#define DMB_AMBIENT_FPS {amb_fps}",
        f"#define DMB_RIPPLES {flag(d['ripples'], 'display.ripples')}",
        f"#define DMB_RIPPLE_FPS {rip_fps}",
        f"#define DMB_RIPPLE_COUNT {rip_n}",
        "",
        f"#define DMB_START_BLE {flag(s['ble'], 'startup.ble')}",
        f"#define DMB_START_ARP {flag(s['arp'], 'startup.arp')}",
        f"#define DMB_START_CHORD {flag(s['chord'], 'startup.chord')}",
        f"#define DMB_START_SCALE {flag(s['scale'], 'startup.scale')}",
        f"#define DMB_START_BPM {bpm}",
        f"#define DMB_START_TRANSPOSE {transpose}",
        "",
    ]
    body = "\n".join(lines)
    build_id = zlib.crc32(body.encode("utf-8")) & 0xFFFF
    OUT.write_text(body + f"#define DMB_BUILD_ID 0x{build_id:04X}\n", encoding="utf-8", newline="\n")
    print(f"wrote {OUT.relative_to(ROOT)} (build id 0x{build_id:04X})")


if __name__ == "__main__":
    sys.exit(main())
```

- [ ] **Step 3: Run it and check the output**

Run: `python tools/gen_config.py`
Expected: `wrote src\app_config.h (build id 0x....)`, and the header contains `DMB_MIDI_CHANNEL 1`, `DMB_PAD_TYPE_NOTE 0`, `DMB_FADER_CC { 7, 11, 91, 93, 71, 74, 72, 73 }`, `DMB_AMBIENT 1`, `DMB_BUILD_ID 0x....`.

- [ ] **Step 4: Check that invalid input fails**

Run each and expect a non-zero exit with the named key:

```bash
python -c "import json,pathlib;p=pathlib.Path('settings.json');d=json.loads(p.read_text());d['midi']['channel']=17;p.write_text(json.dumps(d))"; python tools/gen_config.py
python -c "import json,pathlib;p=pathlib.Path('settings.json');d=json.loads(p.read_text());d['display']['ambient_fps']=40;p.write_text(json.dumps(d))"; python tools/gen_config.py
python -c "import json,pathlib;p=pathlib.Path('settings.json');d=json.loads(p.read_text());d['midi']['knob_cc_a_first']=999;p.write_text(json.dumps(d))"; python tools/gen_config.py
```

Expected messages: `midi.channel must be 1..16, got 17`, `display.ambient_fps must be 1..15, got 40`, `midi.knob_cc_a_first must be 0..120, got 999`.

- [ ] **Step 5: Restore `settings.json` and regenerate**

Run: `git checkout settings.json` then `python tools/gen_config.py`
Expected: the file is back to the defaults from Step 1 and the header is regenerated.

- [ ] **Step 6: Commit**

```bash
git add settings.json tools/gen_config.py src/app_config.h
git commit -m "Add settings.json and the config header generator"
```

---

### Task 4: Apply the config in `main.c`

**Files:**
- Modify: `src/main.c` (includes 14-16; palette 19-25; `cfg_t` 47-62; `cfg_defaults` 956-996; `cfg_load` 1013-1020; `setup` 1443-1449)

**Interfaces:**
- Consumes: the `DMB_*` macros from Task 3.
- Produces: `static void cfg_apply_build_map(void)`; `cfg.build_id`.

- [ ] **Step 1: Include the header and add fallbacks**

After `#include "battery.h"`:

```c
#include "app_config.h"

/* every setting falls back to today's behaviour when the generated header is missing or partial */
#ifndef DMB_MIDI_CHANNEL
#define DMB_MIDI_CHANNEL 1
#endif
#ifndef DMB_KEYS_BASE_NOTE
#define DMB_KEYS_BASE_NOTE 48
#endif
#ifndef DMB_PAD_TYPE_NOTE
#define DMB_PAD_TYPE_NOTE 0
#endif
#ifndef DMB_PAD_FIRST
#define DMB_PAD_FIRST 102
#endif
#ifndef DMB_KNOB_CC_A_FIRST
#define DMB_KNOB_CC_A_FIRST 21
#endif
#ifndef DMB_KNOB_CC_B_FIRST
#define DMB_KNOB_CC_B_FIRST 31
#endif
#ifndef DMB_FADER_CC
#define DMB_FADER_CC { 7, 11, 91, 93, 71, 74, 72, 73 }
#endif
#ifndef DMB_BUTTON_CC_FIRST
#define DMB_BUTTON_CC_FIRST 41
#endif
#ifndef DMB_C_BG_RGB
#define DMB_C_BG_RGB 8, 10, 14
#endif
#ifndef DMB_C_TXT_RGB
#define DMB_C_TXT_RGB 232, 238, 246
#endif
#ifndef DMB_C_MUT_RGB
#define DMB_C_MUT_RGB 112, 124, 142
#endif
#ifndef DMB_C_ACC_RGB
#define DMB_C_ACC_RGB 64, 224, 196
#endif
#ifndef DMB_PAD_BRIGHT
#define DMB_PAD_BRIGHT 150
#endif
#ifndef DMB_AMBIENT
#define DMB_AMBIENT 0
#endif
#ifndef DMB_AMBIENT_FPS
#define DMB_AMBIENT_FPS 8
#endif
#ifndef DMB_RIPPLES
#define DMB_RIPPLES 0
#endif
#ifndef DMB_RIPPLE_FPS
#define DMB_RIPPLE_FPS 25
#endif
#ifndef DMB_RIPPLE_COUNT
#define DMB_RIPPLE_COUNT 8
#endif
#ifndef DMB_START_BLE
#define DMB_START_BLE 1
#endif
#ifndef DMB_START_ARP
#define DMB_START_ARP 0
#endif
#ifndef DMB_START_CHORD
#define DMB_START_CHORD 0
#endif
#ifndef DMB_START_SCALE
#define DMB_START_SCALE 0
#endif
#ifndef DMB_START_BPM
#define DMB_START_BPM 120
#endif
#ifndef DMB_START_TRANSPOSE
#define DMB_START_TRANSPOSE 0
#endif
#ifndef DMB_BUILD_ID
#define DMB_BUILD_ID 0
#endif
```

- [ ] **Step 2: Route the palette through the config**

Replace lines 19-24 with:

```c
#define C_BG RGB(DMB_C_BG_RGB)
#define C_CARD RGB(19, 23, 30)
#define C_LINE RGB(38, 45, 56)
#define C_TXT RGB(DMB_C_TXT_RGB)
#define C_MUT RGB(DMB_C_MUT_RGB)
#define C_ACC RGB(DMB_C_ACC_RGB)
```

`C_CARD`, `C_LINE`, `C_SEL` keep their values; only the four theme colours come from the config.

- [ ] **Step 3: Add `build_id` to `cfg_t` and bump the version**

`#define CFG_VERSION 4u` becomes `#define CFG_VERSION 5u`. In `cfg_t`, after `uint8_t board;` add:

```c
  uint16_t build_id; /* DMB_BUILD_ID of the firmware that wrote these settings */
```

- [ ] **Step 4: Write `cfg_apply_build_map()`**

Add above `cfg_defaults()`:

```c
static const uint8_t BUILD_FADER_CC[8] = DMB_FADER_CC;

/* the build's MIDI defaults, on top of mapping.h's table */
static void cfg_apply_build_map(void) {
  for (int i = 0; i < N_MAP; i++) {
    cfg.map[i].chan = DMB_MIDI_CHANNEL;
  }
  cfg.map[map_of(CTL_KEYS, 0)].num = DMB_KEYS_BASE_NOTE;
  for (int i = 0; i < N_PAD; i++) {
    map_t* m = &cfg.map[map_of(CTL_PAD, i)];
    m->type = DMB_PAD_TYPE_NOTE ? MSG_NOTE : MSG_CC;
    m->num = (uint8_t)(DMB_PAD_FIRST + i);
  }
  for (int i = 0; i < N_KNOB; i++) {
    int bank = i / N_KNOB_PHYS, phys = i % N_KNOB_PHYS;
    cfg.map[map_of(CTL_KNOB, i)].num = (uint8_t)((bank ? DMB_KNOB_CC_B_FIRST : DMB_KNOB_CC_A_FIRST) + phys);
  }
  for (int i = 0; i < N_FADER; i++) {
    cfg.map[map_of(CTL_FADER, i)].num = BUILD_FADER_CC[i < 8 ? i : 0];
  }
  for (int i = 0; i < N_BUTTON; i++) {
    cfg.map[map_of(CTL_BUTTON, i)].num = (uint8_t)(DMB_BUTTON_CC_FIRST + i);
  }
}
```

- [ ] **Step 5: Use the config in `cfg_defaults()`**

Replace these assignments:

```c
  cfg.transpose = 0;          ->  cfg.transpose = DMB_START_TRANSPOSE;
  cfg.pad_bright = 150;       ->  cfg.pad_bright = DMB_PAD_BRIGHT;
  cfg.ble_on = 1;             ->  cfg.ble_on = DMB_START_BLE;
  cfg.arp_on = 0;             ->  cfg.arp_on = DMB_START_ARP;
  cfg.arp_bpm = 120;          ->  cfg.arp_bpm = DMB_START_BPM;
  cfg.chord_on = 0;           ->  cfg.chord_on = DMB_START_CHORD;
  cfg.scale_on = 0;           ->  cfg.scale_on = DMB_START_SCALE;
```

Add `cfg.build_id = DMB_BUILD_ID;` after `cfg.board = ...`, and call `cfg_apply_build_map();` as the last statement of the function (after the `map_default` loop).

- [ ] **Step 6: Reset saved settings when the build changed**

In `cfg_load()`, extend the rejection condition:

```c
  if (settings_load(&cfg, sizeof cfg) || cfg.magic != CFG_MAGIC || cfg.version != CFG_VERSION ||
      cfg.board != (BOARD_SMK37 ? 1 : 0) || cfg.build_id != DMB_BUILD_ID) {
```

- [ ] **Step 7: Keep the fork's forced pad setup, but from the config**

In `setup()`, the pad loop (lines 1443-1449) re-applies `map_default(CTL_PAD, ...)` on every boot. Replace that call with the build values so the config is not lost:

```c
for (int p = 0; p < 16; p++) {
  cfg.pad_rgb[p] = colors[p % 8];

  /* Force custom pad MIDI mappings (from settings.json) */
  map_t* pm = &cfg.map[map_of(CTL_PAD, p)];
  map_default(CTL_PAD, p, BOARD_SMK37, pm);
  pm->type = DMB_PAD_TYPE_NOTE ? MSG_NOTE : MSG_CC;
  pm->num = (uint8_t)(DMB_PAD_FIRST + p);
  pm->chan = DMB_MIDI_CHANNEL;
}
```

- [ ] **Step 8: Check the host test's expectations still hold**

Read `tests/host_render.c`: it expects knob bank B to send CC 31 (`DMB_KNOB_CC_B_FIRST` 31) and keys from note 48 on the SMK (`DMB_KEYS_BASE_NOTE` 48). With the default `settings.json` these are unchanged.

- [ ] **Step 9: Commit**

```bash
git add src/main.c src/app_config.h settings.json
git commit -m "Apply settings.json defaults to palette, startup state and MIDI mapping"
```

---

### Task 5: Ambient background

**Files:**
- Modify: `src/main.c` (drawing helpers 543-622; `draw_perform` 847-862)

**Interfaces:**
- Consumes: `DMB_AMBIENT`, `DMB_AMBIENT_FPS`, palette macros.
- Produces: `static uint8_t amb_pass;` (1 while an ambient frame repaints the text area), `static void draw_ambient(uint32_t t)`.

- [ ] **Step 1: Add the background helper and the ambient layer**

Add above `draw_header()` (line 543):

```c
/* ---- the ambient layer: a slow, low-contrast drift behind the chord text (y 26..164).
 * amb_pass is 1 while an ambient frame is repainting that area: the text helpers then skip their
 * background clears, because the ambient layer has just painted it. */
static uint8_t amb_pass;
static uint32_t amb_at;

static void bg_rect(int x, int y, int w, int h) {
  if (!amb_pass) {
    rect(x, y, w, h, C_BG);
  }
}

static void draw_ambient(uint32_t t) {
  for (int y = 26; y < 164; y++) {
    uint32_t ph = t / 16u + (uint32_t)y * 3u;
    uint32_t tri = (ph & 255u) < 128u ? (ph & 255u) : 255u - (ph & 255u); /* 0..255 */
    rect(0, y, SCREEN_W, 1, blend565(C_BG, C_ACC, (int)(tri / 8u)));     /* at most 1/8 toward the accent */
  }
  int ry = 26 + (int)((t / 40u) % 138u); /* one slow ribbon travelling down the area */
  rect(0, ry, SCREEN_W, 2, blend565(C_BG, C_ACC, 40));
}
```

- [ ] **Step 2: Make the text helpers ambient-aware**

Replace the background clears in the five performance-page helpers:

- `draw_main_status()`: `rect(0, 0, SCREEN_W, 26, C_BG);` → `bg_rect(0, 0, SCREEN_W, 26);`
- `draw_main_chord()`: `rect(0, 26, SCREEN_W, 74, C_BG);` → `bg_rect(0, 26, SCREEN_W, 74);`
- `draw_main_notes()`: `rect(0, 104, SCREEN_W, 30, C_BG);` → `bg_rect(0, 104, SCREEN_W, 30);`
- `draw_main_cc()`: `rect(0, 140, SCREEN_W, 24, C_BG);` → `bg_rect(0, 140, SCREEN_W, 24);`
- `draw_main_meter()`: `rect(0, 222, SCREEN_W, 18, C_BG);` → `bg_rect(0, 222, SCREEN_W, 18);`

The rule at y 100 in `draw_main_chord()` and the meter line in `draw_main_meter()` stay as they are.

- [ ] **Step 3: Schedule ambient frames in `draw_perform()`**

Replace the body of `draw_perform()` with:

```c
static void draw_perform(void) {
  uint32_t now = millis();
  int amb = DMB_AMBIENT && (now - amb_at >= 1000u / DMB_AMBIENT_FPS);
  if (d_page) {
    clear(C_BG);
  }
  if (amb) {
    amb_pass = 1;
    draw_ambient(now);
    amb_at = now;
    d_chord = d_notes = d_foot = 1; /* the text goes back on top of the new background */
  }
  if (d_page || d_chord || d_notes || d_pills || d_foot) {
    build_note_text();
  }
  if (d_page || d_head || d_chord || d_notes || d_foot) {
    draw_main_status();
    draw_main_chord();
    draw_main_notes();
    draw_main_cc();
    draw_main_meter();
  }
  amb_pass = 0;
  if (d_batt) {
    draw_battery();
    d_batt = 0;
  }
  d_page = d_chord = d_notes = d_pills = d_foot = d_head = 0;
}
```

- [ ] **Step 4: Check the interaction with the status strip**

The ambient area starts at y 26, so the status strip (y 0..26) and the battery icon are never touched by it. `draw_main_status()` is not forced on an ambient frame, so it keeps its own dirty flag.

- [ ] **Step 5: Commit**

```bash
git add src/main.c
git commit -m "Add the ambient background layer behind the chord text"
```

---

### Task 6: Note-reactive ripples

**Files:**
- Modify: `src/main.c` (`note_add` 319-327; `draw_perform`; new code near the ambient layer)

**Interfaces:**
- Consumes: `DMB_RIPPLES`, `DMB_RIPPLE_FPS`, `DMB_RIPPLE_COUNT`, `hsv565()`, `bright565()`.
- Produces: `static void ripple_spawn(int note, int vel)`, `static void draw_ripples(uint32_t now)`.

- [ ] **Step 1: Add the ripple pool and drawing**

Add after `draw_ambient()`:

```c
/* ---- note-reactive ripples in the stage band (y 164..222): one ring per note-on, x from the pitch,
 * colour from the pitch class, size and brightness from the velocity. Fixed pool, no allocation. */
#define RIPPLE_MS 450u
#define RIPPLE_Y0 164
#define RIPPLE_Y1 222
#define RIPPLE_CY 193

typedef struct {
  uint8_t on;
  uint8_t note;
  uint8_t vel;
  uint32_t born;
} ripple_t;

static ripple_t ripples[DMB_RIPPLE_COUNT];
static uint32_t rip_at;

static void ripple_spawn(int note, int vel) {
  if (!DMB_RIPPLES || note < 0 || note > 127) {
    return;
  }
  int slot = 0;
  uint32_t oldest = 0xFFFFFFFFu;
  for (int i = 0; i < DMB_RIPPLE_COUNT; i++) {
    if (!ripples[i].on) {
      slot = i;
      break;
    }
    if (ripples[i].born < oldest) {
      oldest = ripples[i].born;
      slot = i;
    }
  }
  ripples[slot].on = 1;
  ripples[slot].note = (uint8_t)note;
  ripples[slot].vel = (uint8_t)(vel > 127 ? 127 : vel);
  ripples[slot].born = millis();
}

/* a pixel clipped to the stage band */
static void px_band(int x, int y, uint16_t c) {
  if ((unsigned)x < SCREEN_W && y >= RIPPLE_Y0 && y < RIPPLE_Y1) {
    pixel(x, y, c);
  }
}

static void ring_band(int cx, int cy, int r, uint16_t c) { /* midpoint circle, clipped by px_band */
  int x = r, y = 0, err = 1 - r;
  while (x >= y) {
    px_band(cx + x, cy + y, c), px_band(cx - x, cy + y, c);
    px_band(cx + x, cy - y, c), px_band(cx - x, cy - y, c);
    px_band(cx + y, cy + x, c), px_band(cx - y, cy + x, c);
    px_band(cx + y, cy - x, c), px_band(cx - y, cy - x, c);
    y++;
    if (err < 0) {
      err += 2 * y + 1;
    } else {
      x--;
      err += 2 * (y - x) + 1;
    }
  }
}

static void draw_ripples(uint32_t now) {
  rect(0, RIPPLE_Y0, SCREEN_W, RIPPLE_Y1 - RIPPLE_Y0, C_BG);
  for (int i = 0; i < DMB_RIPPLE_COUNT; i++) {
    if (!ripples[i].on) {
      continue;
    }
    uint32_t age = now - ripples[i].born;
    if (age >= RIPPLE_MS) {
      ripples[i].on = 0;
      continue;
    }
    int cx = 16 + ripples[i].note * (SCREEN_W - 32) / 127;
    int r = 4 + (int)(age * (14u + ripples[i].vel / 6u) / RIPPLE_MS);
    uint32_t fade = 255u - age * 200u / RIPPLE_MS; /* 255 -> 55 */
    uint16_t col = bright565(hsv565((uint32_t)ripples[i].note * 2u, 200, 255), fade);
    ring_band(cx, RIPPLE_CY, r, col);
  }
}
```

- [ ] **Step 2: Spawn a ripple on every note-on**

In `note_add(int n, int v)` (line 319), after `ui_note_dirty();` add:

```c
  ripple_spawn(n, v);
```

`note_add()` is the single entry point for keys, pads and MIDI-in notes, so this covers all sources.

- [ ] **Step 3: Schedule ripple frames, never together with an ambient frame**

In `draw_perform()`, after the ambient block and before `if (d_page || d_chord ...)`:

```c
  if (!amb && DMB_RIPPLES && (now - rip_at >= 1000u / DMB_RIPPLE_FPS)) {
    draw_ripples(now);
    rip_at = now;
  }
```

- [ ] **Step 4: Check the cost and the clipping**

A ripple frame dirties y 164..222 (58 rows, ~17 ms) and an ambient frame y 26..164 (138 rows, ~41 ms). They never run in the same pass. `px_band` keeps rings inside the band, so a large radius cannot spill into the note names or the velocity line.

- [ ] **Step 5: Commit**

```bash
git add src/main.c
git commit -m "Add note-reactive ripples in the stage band"
```

---

### Task 7: Documentation

**Files:**
- Modify: `README.md` (a new section after "## Develop")

**Interfaces:**
- Consumes: the final behaviour from Tasks 1-6.
- Produces: user-facing docs.

- [ ] **Step 1: Add a "Configure before building" section**

Insert after the "## Develop" section's command list:

```markdown
### Configure before building

`settings.json` in the repo root holds the base settings. Edit it, regenerate the header, then build:

```sh
python tools/gen_config.py   # writes src/app_config.h (committed, so a plain ./fm1 build works too)
./fm1 build
```

| Section | Keys |
| --- | --- |
| `midi` | `channel` (1..16), `keys_base_note`, `pad_type` (`"cc"` or `"note"`), `pad_first`, `knob_cc_a_first`, `knob_cc_b_first`, `fader_cc` (8 numbers), `button_cc_first` |
| `display` | `background`, `text`, `muted`, `accent` (each `[r, g, b]`), `pad_brightness`, `ambient`, `ambient_fps` (1..15), `ripples`, `ripple_fps` (5..30), `ripple_count` (1..8) |
| `startup` | `ble`, `arp`, `chord`, `scale`, `bpm` (40..240), `transpose` (-24..24) |

The generator validates every value and stops with a message naming the key. These values are the
factory defaults: settings saved in flash win until the build changes (`DMB_BUILD_ID`), which resets
them once.

### Battery

The battery icon in the status strip comes from the hardware's divider reading. The divider ratio is
not documented anywhere, so the two constants at the top of `src/battery.h` (`BATT_RAW_FULL`,
`BATT_RAW_EMPTY`) are placeholders until you measure them: build with `BATT_DEBUG 1` to show the raw
value next to the icon, note it at full charge and at the cutoff, and put those two numbers in.
There is no charging indicator: no firmware reads the charger's status pins.
```

- [ ] **Step 2: Commit**

```bash
git add README.md
git commit -m "Document settings.json and battery calibration"
```

---

### Task 8: Compile gate in CI

**Files:** none (verification only).

**Interfaces:**
- Consumes: all previous tasks pushed to `feature/battery-screen-config`.
- Produces: a green GitHub Actions run proving the host tests and the chip build pass.

- [ ] **Step 1: Push the branch**

```bash
git push
```

- [ ] **Step 2: Run the build workflow on the branch**

The workflow `.github/workflows/build.yml` runs `tests/run.sh` and `./fm1 build`; it triggers on `push` to `main`, on pull requests and on `workflow_dispatch`. Run it on the branch with the GitHub App:

```bash
mcode-tools connector tool connector__github__actions_run_trigger   # read the schema first
mcode-tools connector call connector__github__actions_run_trigger --args '{"method":"run","owner":"davidguva","repo":"dumbmidi_alt","workflow_id":"build.yml","ref":"feature/battery-screen-config"}'
```

(Use the exact argument names from the inspected schema; the call above shows the intent.)

- [ ] **Step 3: Read the run**

```bash
mcode-tools connector tools --keyword "actions"
mcode-tools connector call connector__github__actions_list --args '{"method":"list_workflow_runs","owner":"davidguva","repo":"dumbmidi_alt","workflow_id":"build.yml"}'
```

Then read the job log for the run on `feature/battery-screen-config`.

- [ ] **Step 4: Fix what fails**

Expected failure classes and where to look:

| Failure | Where |
| --- | --- |
| `mmio_check` rejects a register macro in `src/` | the new code touched a HAL macro; move it to `platform/` |
| link check rejects a libc symbol | a `printf`/`strlen`/float slipped into `src/battery.h` or `main.c` |
| `host_render` assertion | `tests/host_render.c` battery block, or a behaviour change in `main.c` |
| `undefined reference` in the host test | a new non-header source file in `src/`; add it to `tests/host_render.c` |
| size limit | `platform/app.ld` caps; lower `DMB_RIPPLE_COUNT` or shorten the ambient loop |

Fix, commit, push, re-run. Do not report success until the run is green.

- [ ] **Step 5: Report**

State in the final report: what was implemented, the CI run URL and result, and that nothing was flashed or tested on hardware. The battery percentage remains uncalibrated until the two constants are measured.
