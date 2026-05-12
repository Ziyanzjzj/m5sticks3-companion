# Buddy & Character — Notes for Main Agent

Branch: `dev/C-buddy`. Owner originally Agent C (got network-cut after writing `buddy.h` and `buddy_common.h`); main agent finished the .cpp implementations.

## Files

- `src/buddy.h` — public state-machine API (unchanged from C's draft).
- `src/buddy_common.h` — shared geometry, palette, helper prototypes (unchanged from C's draft).
- `src/buddy.cpp` — state machine, renderer, IMU + button glue (main agent).
- `src/buddy_common.cpp` — canvas, palette values, helper implementations (main agent).
- `src/buddies/dog.cpp` — 7 ASCII pose functions for the dog (main agent; ported directly from docs/07-character-styles.md, swapped `Species` struct for plain extern functions).

## Design decisions

- **Single PSRAM-backed M5Canvas** owned by `buddy_common.cpp`. Buddy renderer is the only one that flushes it (`pushSprite(0,0)` per frame). Species files only draw into it via helpers — they're hardware-agnostic and trivially portable.
- **No `Species` struct** (unlike the upstream Claude Desktop Buddy reference). We only have one character; species files just export 7 functions in their own namespace. If we ever add a second character, re-introduce the struct.
- **30 FPS internal cap** (`FRAME_INTERVAL_MS = 33`). `tick()` returns immediately if not yet time for the next frame, so main loop's `delay(2)` doesn't impose any extra cost.
- **IMU policy** (per docs/06-pet-dog-design.md):
  - `|a| > 2.0 g` held 200 ms → DIZZY for 3 s.
  - `az < -0.8 g` held 5 s → SLEEP (permanent until button press).
  - Any button press while SLEEP → IDLE.
  - Detection state machines are tiny "started_ms" timestamps; thresholds reset on miss.
- **Top strip (16 px)** for `show_message()`. Auto-scrolls if string exceeds 240 px; otherwise centered. Default TTL respected.
- **Bottom strip (12 px)** shows battery %. Goes red below 20%. No connection-status indicator (net module owns that telemetry; we could add later).
- **Color palette** mirrors the PWA's `#1a1a2e / #e6a45c / #ff6b9d / #f5f1e6` so the device and phone match visually.

## Risks / TODO

1. **Not real-hardware tested.** Static analysis only. First time on a real M5StickS3, expect to tune:
   - Font size — the default 6×8 may be too small at arm's length. If so, switch to `setTextSize(2)` and adjust `BUDDY_CHAR_W/H` (and re-flow the art rows).
   - IMU axis sign — `az < -0.8` assumes M5Unified's normalized "face-up = +z" convention. If the M5StickS3 driver returns the opposite sign, the face-down detector triggers when face-up. Easy fix: flip the comparator.
2. **Sprite size is 240×135×2 bytes ≈ 65 KB**. With `setPsram(true)` this is fine on the N8R8 (8 MB PSRAM). Worth confirming on startup; if PSRAM init fails the canvas creation will silently fail to render anything.
3. **`getAccelData()` returns false on first few calls** sometimes (sensor warmup). The code handles this — the detectors stay at "started_ms = 0" until valid data arrives.
4. **No power management**. Display stays on always; with 250 mAh battery this kills the device in 2~3 hours. V2 ideas: when SLEEP state persists > 30 s, call `M5.Display.sleep()` or dim backlight; wake on any button.
5. **ASCII art row alignment matters**. Each row must be exactly 12 chars so `buddyPrintSprite` centers them consistently. The `dog.cpp` poses are double-checked. If you edit them, count characters carefully.

## Integration hints for main agent

- `_stubs.cpp` (from Agent A) duplicates these symbols. **Delete `src/_stubs.cpp` on merge** to avoid duplicate-symbol link errors.
- `main.cpp` (from Agent A) already calls `buddy::set_state(...)`, `buddy::show_message(...)`, `buddy::begin()`, `buddy::tick()`. ✅ all our API.
- `buddy.cpp` does **not** publish `pet/<id>/state` MQTT messages when state changes. That's a net-layer concern. Easiest place to wire it: in `main.cpp`'s `handleCmd()`, after `buddy::set_state(...)`, also `net::publish_json(TOPIC_SUFFIX_STATE, ...)`. Or add a `buddy::on_state_change(cb)` hook if you want decoupling.
- For the "WiFi/MQTT online?" indicator in the bottom strip: pass `net::status().mqtt_connected` to a new `buddy::set_link_status(bool)` setter if you want it visible. Not done yet to keep this commit's surface tight.
