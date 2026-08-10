# CarrierWave Broadcast Suite

A professional radio broadcast platform: playout automation, music scheduling,
on-air signal processing and multi-target streaming, built in modern C++23.

CarrierWave is designed around one principle that governs every decision in the
codebase: **the station must never go silent.** Every failure mode — a missing
file, a stalled disk, a dead streaming server, an empty log, an unclean
shutdown — has a defined recovery path that keeps audio on air.

---

## Status

| Component | State |
|---|---|
| DSP engine (loudness, dynamics, multiband, stereo, analysis) | Complete, 24 tests |
| Studio GUI (dockable panels, meters, themes, workspaces) | Complete |
| Persistence (SQLite schema, migrations, repositories) | Complete |
| Music scheduling (rotation rules, clockwheels, log builder) | Complete |
| Playout engine (decks, mixer, routing, dead-air, automation) | Complete |
| Streaming (Icecast 2 / Shoutcast source client, multi-target) | Complete for PCM; other codecs need the FFmpeg backend |
| Plugin SDK (C ABI + C++ wrapper) | Complete |
| Plugin host (loading, ABI checks, hosting) | Complete, with example plugin |
| Credential encryption (AES-256-GCM, NIST-verified) | Complete |
| CLI (`cw-cli`) and daemon (`cwd`) | Complete |
| Studio GUI (`cw-studio`, Qt 6) | Complete |
| CI, packaging, installers | Complete |

**Read [`docs/LIMITATIONS.md`](docs/LIMITATIONS.md) before deploying.** It states
plainly what is finished, what is partial, and what has not been built yet.

---

## Building

Requirements: a C++23 compiler (GCC 13+, Clang 17+, MSVC 19.38+), CMake 3.24+,
and SQLite 3. Everything else is optional.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
cd build && ctest --output-on-failure
```

Optional integrations are detected at configure time and degrade cleanly when
absent:

| Option | Default | Effect when missing |
|---|---|---|
| `CW_BUILD_GUI` | ON | Qt 6 not found → GUI is skipped, headless build proceeds |
| `CW_WITH_FFMPEG` | ON | Only WAV playback; MP3/AAC/Opus streaming reports a clear configuration error |
| `CW_WITH_OPENSSL` | ON | No TLS streaming; password hashing is unaffected (PBKDF2 is built in) |
| `CW_BUILD_TESTS` | ON | — |
| `CW_ENABLE_ASAN` / `CW_ENABLE_TSAN` | OFF | Sanitiser builds for CI |

---

## Quick start

```bash
# 1. Create a station with the standard broadcast category structure
cw-cli init --station "Demo FM" --preset stream

# 2. Import a music library and a jingle package
cw-cli scan --station "Demo FM" --path /library/music   --category A
cw-cli scan --station "Demo FM" --path /library/jingles --category JIN

# 3. Measure loudness and detect cue points (EBU R128)
cw-cli analyse --station "Demo FM"

# 4. Define an hour and assign it to the week
cw-cli clock-create --station "Demo FM" --name "Standard Hour" \
       --pattern JIN,A,A,A,COM,A,A,B,A,JIN,A,C
cw-cli clock-assign --station "Demo FM" --clock "Standard Hour" \
       --days 0-6 --hours 0-23

# 5. Build 24 hours of log and inspect it
cw-cli build-log --station "Demo FM" --hours 24
cw-cli log       --station "Demo FM" --hours 2

# 6. Go on air
cwd --station "Demo FM" --bed /library/emergency.wav
```

`cw-cli status --station "Demo FM"` gives the operator report: library counts per
category, pending log depth, recent plays, stream targets and health events.

---

## Architecture

```
apps/cw-studio   Qt 6 studio application: decks, mixer, meters, log, cartwall
apps/cw-cli      administration, library analysis, offline processing
apps/cwd         headless 24/7 playout and streaming daemon
     |
libs/engine      playout decks, mixer, routing matrix, automation, dead-air
libs/sched       rotation rules, clockwheels, deterministic log builder
libs/stream      encoders, Icecast/Shoutcast source clients, multi-target fan-out
libs/db          SQLite schema, migrations, repositories
libs/dsp         loudness, dynamics, EQ, multiband, stereo, analysis
libs/core        types, event bus, DI container, lock-free ring, logging, crypto
sdk              C-ABI plugin interface + header-only C++ wrapper
```

Dependencies point strictly downward. `core` knows about nothing; `dsp` knows
only `core`; the applications compose the rest. This is what makes the headless
daemon buildable without Qt and the DSP suite testable without a database.

### Threading

- **Audio thread** — the only thread that touches sample data on the critical
  path. It never allocates, never locks (it uses `try_lock` and degrades), and
  never performs I/O. Streaming targets receive audio through a lock-free ring.
- **Control thread** — advances the log, handles transitions, pumps the event
  bus, writes history. Runs at 10 Hz.
- **Target threads** — one per streaming destination. A hung server blocks only
  its own thread; the mixer is unaffected.
- **Logger thread** — drains a bounded queue so a slow disk cannot stall
  playout.

### Key design decisions

**PBKDF2 and SHA-256 are implemented in-tree.** Operator authentication must
behave identically on every platform and in every build configuration. Making it
depend on an optional OpenSSL would mean a build without OpenSSL either fails to
authenticate or silently weakens. Both are unacceptable for a system with an
audit trail.

**The WAV reader is built in.** Carts, jingles, beds and sweepers are almost
always uncompressed. The most common file type in a radio station must not
depend on an optional component.

**The loudness histogram is bounded.** The EBU R128 integrated measurement uses
a fixed 2000-bin histogram rather than an unbounded block list, so memory does
not grow across a 24/7 run.

**Separation rules are enforced in SQL.** A large library is never pulled into
memory to schedule an hour.

**The log builder is deterministic.** Same seed, same database, same start time
produces the same hour — which is what makes scheduling testable and makes a
rebuilt log reproducible after an operator edit.

---

## Documentation

- [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) — module boundaries, threading, data flow
- [`docs/OPERATIONS.md`](docs/OPERATIONS.md) — deployment, monitoring, recovery
- [`docs/PLUGIN_SDK.md`](docs/PLUGIN_SDK.md) — writing and loading plugins
- [`docs/LIMITATIONS.md`](docs/LIMITATIONS.md) — what is and is not implemented
- [`CHANGELOG.md`](CHANGELOG.md) — release history

---

## Licence

Proprietary. © CarrierWave Systems.
