# Battery indicator, livelier screen, build-time config — design

Date: 2026-12-10
Branch: `feature/battery-screen-config`
Target: M-VAVE SMK-37 Pro (primary). FM-1 must keep compiling and behaving as before.

Status: approved by David on 2026-12-10.

## 1. Goals

1. A battery level indicator on the screen, from the hardware reading that already exists.
2. A screen that is more fun to watch: an ambient background and note-reactive animation.
3. A simple way to change base settings before building: one JSON file that generates a C header.

Not in scope: building or flashing the firmware, charge detection, a settings UI for the new options,
any change to MIDI behaviour beyond the configurable defaults.

## 2. Constraints (measured, not assumed)

- Display: ST7789 240x240 RGB565 on SPI at 12 MHz, dirty-row blits (`platform/src/lcd.c`,
  `platform/fm1.c:210-221`). About 0.3 ms per row, so a full 240-row redraw is ~70 ms.
- `loop()` is free-running (`platform/fm1.c:736-744`); input is scanned in the 10 kHz TIMER5 ISR, so
  MIDI timing survives a slow loop but knob-to-MIDI latency does not.
- No float, no 64-bit division, no malloc, no libc (`tools/build.py:227-237`, `platform/fm1.h:9`).
- `src/main.c` may not touch HAL registers; `tools/build.py:304-332` rejects them outside `platform/hal`.
- `tests/host_render.c` includes `src/main.c` textually, so new app code must be header-only or be added
  to that file's include list.
- No backlight control on the SMK-37 (`platform/hal/fm1_lcd_hw.h:8`), so no dimming.

## 3. Battery indicator

### Hardware facts

- SMK-37: battery on analog mux C, address 7, ADC channel 2, raw 0..1023 in `fm1_in.batt`
  (`platform/hal/smk_input.h:93`, `:560-562`). Sampled ~1.25 kHz, unfiltered.
- FM-1: `PB1` battery divider on ADC channel 3 (`platform/hal/fm1_adc.h:3-16`), never read today.
- 1S Li-ion, 4.2 V, TP4056 charger.
- Unknown everywhere: the divider ratio. No percent curve exists in any public firmware.
- No firmware reads the charger's status pins, so "charging" cannot be shown.

### Design

- `int32_t battery_raw(void)` declared in `platform/fm1.h`, implemented once in `platform/fm1.c` as
  `fm1_adc_read(FM1_ADC_BATT)`. On the SMK-37 that resolves to the `smk_input.h` stand-in
  (`platform/hal/smk_input.h:715-718`); on the FM-1 to the real ADC read. Returns 0..1023, or -1 when
  no reading exists. A stub goes into `tests/host_render.c`.
- New header-only `src/battery.h`:
  - `battery_poll(uint32_t now)`: every 500 ms take 8 samples, keep the median.
  - `battery_percent()`: linear map from `BATT_RAW_EMPTY`..`BATT_RAW_FULL` to 0..100, clamped.
  - 5% hysteresis on the reported percent so the icon does not flicker.
  - `battery_state()`: unknown / normal / low (<=30%) / critical (<=15%).
  - Calibration constants `BATT_RAW_FULL` and `BATT_RAW_EMPTY` as `#define`s in this header, marked as
    placeholders that must be measured. Not in JSON (not selected for the config file).
  - `BATT_DEBUG 1` prints the raw median next to the icon for calibration with a multimeter.
- Drawing: `draw_battery()` called from `draw_main_status()` (`src/main.c:558-585`), icon 24x11 px with
  four segments at x 96..120, y 6, between `OCT` and the mode letters. BLE stays right-aligned.
  Colour: `C_MUT` normal, amber when low, red and blinking at 2 Hz when critical. Hidden when unknown.
- The status strip region is added to the redraw path so the icon refreshes when the state changes.

### Accepted limitation

The percentage is only as good as the two calibration constants. Until they are measured the icon shows
a plausible but unverified level.

## 4. Screen

### Layout (performance page, unchanged regions)

| Region | y | Content |
| --- | --- | --- |
| status | 0..26 | OCT, mode letters, BLE, new battery icon |
| chord | 26..100 | large chord name, rule at y 100 |
| notes | 104..134 | note names |
| cc | 140..164 | transient `CCnn value` |
| stage | 164..222 | free today; hosts ripples |
| meter | 222..240 | velocity line |

### Ambient background (behind the chord text)

- Region y 26..164, redrawn at `DMB_AMBIENT_FPS` (default 8) with a low-contrast drifting gradient plus
  one or two slow sine ribbons, integer math only, colour derived from the theme background and accent.
- Each ambient redraw repaints the region and redraws the chord name, note names and CC toast on top,
  because there is no clipping API for the anti-aliased text.
- Cost: ~138 rows ≈ 41 ms per ambient frame. Low contrast is deliberate so 8 fps reads as slow drift.

### Note-reactive ripples (stage band)

- Region y 164..222, redrawn at `DMB_RIPPLE_FPS` (default 25). Cost ~58 rows ≈ 17 ms per frame.
- Every note-on (keys, pads, MIDI in) spawns a ripple in a fixed pool of `DMB_RIPPLE_COUNT` (default 8)
  entries: x from pitch (0..127 mapped to 16..224), radius growth and brightness from velocity, colour
  from pitch class through the existing `hsv565()` (`src/main.c:394`).
- Ripple lifetime ~450 ms, drawn as an expanding ring with an integer midpoint circle.
- The two regions never redraw in the same frame: a frame updates the stage band, and every Nth frame
  the ambient region instead, so worst-case frame time stays ~41 ms and typical is ~17 ms.
- Both are disabled when `DMB_AMBIENT` / `DMB_RIPPLES` are 0, or when the page is not `PG_MAIN`.

### Rejected alternatives

- Full-page ambient at ~10 fps: choppy and adds knob latency.
- Ambient only in the stage band: smooth, but not behind the chord text as requested.

## 5. Build-time config

### Files

- `settings.json` (repo root, committed): the file a user edits.
- `tools/gen_config.py`: validates and writes `src/app_config.h`. Committed output, so the Docker build
  and the host tests need no change.
- `src/app_config.h` (generated, committed): `DMB_*` macros plus `DMB_BUILD_ID`.
- `src/main.c` includes it; every macro has an `#ifndef` fallback in the code so a missing or partial
  header still compiles.

### Schema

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

`pad_type` is `"cc"` or `"note"`; with `"note"` pads send `pad_first + i` as notes. Wheels and pedal keep
their fixed defaults (pitch bend, CC 1, CC 64).

### Validation (generator fails loudly)

- channel 1..16; keys_base_note 0..127; all CC and note numbers 0..127; fader_cc exactly 8 entries.
- colours 0..255 per channel; pad_brightness 0..255.
- ambient_fps 1..15, ripple_fps 5..30, ripple_count 1..8 (pool is fixed at 8).
- bpm 40..240; transpose -24..24.
- Unknown keys are an error, so typos do not silently do nothing.

### Applying the defaults

- `cfg_defaults()` (`src/main.c:956-996`) takes display and startup values from the macros.
- MIDI defaults are applied right after `map_default()` (`src/mapping.h:88-130`) in the same function:
  channel for every slot, keys base note, pad type and number, knob and fader CCs, button CCs.
- `cfg_t` gains `uint16_t build_id` and `CFG_VERSION` goes from 4 to 5. `cfg_load()` already rejects a
  version mismatch and falls back to defaults, so a unit with old saved settings resets once to the
  new build's defaults. Saved settings otherwise keep working as before.

## 6. Files touched

| File | Change |
| --- | --- |
| `platform/fm1.h` | declare `battery_raw()` |
| `platform/fm1.c` | implement `battery_raw()` |
| `tests/host_render.c` | stub `battery_raw()`, include `src/battery.h` and `src/app_config.h` |
| `src/battery.h` | new, header-only |
| `src/app_config.h` | new, generated |
| `src/main.c` | include both headers, battery poll and icon, ambient and ripple layers, config defaults |
| `src/mapping.h` | no change expected; overrides applied from `main.c` |
| `tools/gen_config.py` | new |
| `settings.json` | new |
| `README.md` | document `settings.json`, the battery calibration and the debug flag |

## 7. Verification

- No chip build, no flashing, no hardware test.
- `tests/run.sh` on the host if a C compiler is available on this machine; otherwise the code is
  reviewed but not compiled, and that is stated in the final report.
- `tools/gen_config.py` is plain Python and can be run and checked locally: valid file generates,
  invalid file fails with a clear message.

## 8. Risks

- Battery percent is uncalibrated until the two constants are measured.
- Ambient redraw of the chord area is the expensive part; if the unit feels laggy, lower
  `ambient_fps` or turn `ambient` off in `settings.json`.
- `CFG_VERSION` bump discards existing saved settings once per unit.
