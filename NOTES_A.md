# Agent A — handoff notes

Branch: `dev/A-skeleton`. This worktree only contains the firmware skeleton +
network layer. Audio and buddy are intentionally stubs.

## Files created

| File | Purpose |
|---|---|
| `platformio.ini` | board=`m5stack-stamps3`, 8MB flash, Arduino framework, lib_deps for M5Unified / ArduinoJson / PubSubClient / AnimatedGIF. `build_src_filter` also pulls in `src/buddies/` for Agent C. |
| `src/config.h` | Topic suffix macros, intervals, MQTT buffer size (4096), WUFF audio header layout. |
| `src/secrets.example.h` | Template for WiFi / MQTT / PET_ID. **User must copy to `src/secrets.h`** (already gitignored). |
| `src/net.h` / `src/net.cpp` | WiFi + MQTT(TLS) with exponential-backoff reconnect, suffix-based publish/subscribe API, periodic 30 s status JSON. |
| `src/audio.h`, `src/buddy.h` | Public interface stubs matching the spec in the task brief. |
| `src/_stubs.cpp` | Empty implementations of audio + buddy. **Delete this file when Agents B and C land their real .cpp files**, otherwise multiple-definition link errors. |
| `src/main.cpp` | Glue: `setup()` calls `net::begin/buddy::begin/audio::begin`, registers handlers for `cmd`, `msg/to-pet`, `audio/to-pet`. `loop()` ticks each subsystem. |

## Build status

Local `pio` is **not installed** on this machine, so a full PlatformIO build
was not run. As a sanity check I built a small Arduino-shape stub of
`<M5Unified.h>`, `<WiFi.h>`, `<WiFiClientSecure.h>`, `<PubSubClient.h>`,
`<Arduino.h>`, `<ArduinoJson.h>` and ran `g++ -fsyntax-only -std=c++17` over
`net.cpp`, `main.cpp` and `_stubs.cpp` — **all three pass with zero
diagnostics**. Real types from those libraries are more permissive than my
stubs, so a `pio run` is very likely to succeed.

To actually compile, on a machine with PlatformIO:
```bash
cp src/secrets.example.h src/secrets.h    # then edit it
pio run
```

## Topic contract (re-stated for B/C)

All MQTT topics are `pet/<PET_ID>/<suffix>`. Suffix macros live in
`config.h` so you can `net::publish(TOPIC_SUFFIX_STATE, ...)` etc.

Subscribed (phone -> pet):
- `cmd` — JSON, handled in `main.cpp::handleCmd`
- `msg/to-pet` — UTF-8 text, handled in `main.cpp::handleMsg`
- `audio/to-pet` — WUFF-framed PCM, handled in `main.cpp::handleAudio`

Published (pet -> phone, do these yourselves):
- `state` — when buddy state changes (Agent C)
- `status` — auto, every 30 s from `net::tick` (already done here)
- `msg/from-pet` — short text the pet "says" (whoever needs it)
- `audio/from-pet` — Agent B should prefix the WUFF header and call
  `net::publish(TOPIC_SUFFIX_AUDIO_FROM, ...)` per chunk.

WUFF chunk header (8 bytes):
```
'W' 'U' 'F' 'F' | sample_rate (u16 LE) | channels (u8) | bits (u8)
```

## For Agent B (audio)

- Replace `_stubs.cpp` audio block with `src/audio.cpp`.
- When you receive a chunk via `on_record_chunk`, build the 8-byte WUFF
  header in a small temp buffer and call `net::publish` with
  `TOPIC_SUFFIX_AUDIO_FROM`. MQTT buffer is already 4096 bytes; keep chunks
  <= ~2 KB to stay safe.
- Default sample rate is 16 kHz. Stay <= 191 volume on battery.

## For Agent C (buddy / characters)

- Replace `_stubs.cpp` buddy block with `src/buddy.cpp` and per-character
  files under `src/buddies/dog.cpp` etc. (`build_src_filter` already covers
  that subdir).
- Publish state changes via `net::publish_json(TOPIC_SUFFIX_STATE, ...)`.
- `current_state()` / `set_state()` / `show_message()` must match the
  signatures in `buddy.h` exactly — `main.cpp` calls them.

## For the main agent (merge)

- Three things will conflict if not coordinated:
  1. `_stubs.cpp` must be **deleted** once both Agent B and Agent C add
     their real .cpp files.
  2. `platformio.ini`'s `lib_deps` may need additions (AnimatedGIF is
     already there for C; B may want a DSP / resample lib).
  3. `main.cpp` handler functions might want to fan out events to buddy
     state changes that Agent C defines — current mapping is a reasonable
     default.
- Nothing was pushed; commit is local on `dev/A-skeleton`.
