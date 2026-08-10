# Architecture

## Layering

Dependencies point strictly downward; nothing below ever references anything
above it.

```
                 apps/cw-studio   apps/cw-cli   apps/cwd
                        \              |            /
                         \             |           /
   libs/engine  ----  libs/stream  ----+----  libs/sched
        |                   |                     |
        +--------------  libs/db  -----------------+
                             |
             libs/dsp  ---- libs/core ----  sdk (C ABI)
```

`core` depends on nothing but the standard library. `dsp` depends only on
`core`, which is why the entire signal-processing suite is testable with no
database, no filesystem and no network. The applications are the only place
where everything is composed.

## Module responsibilities

**`libs/core`** — the shared vocabulary. Sample and frame types, decibel
conversion, transport states, audio format. A type-safe publish/subscribe event
bus with both synchronous `publish()` and deferred `post()`/`pump()` delivery. A
dependency-injection container. A lock-free single-producer/single-consumer ring
buffer with cacheline-separated indices. An asynchronous logger with a bounded
drop-oldest queue and rotating file sink. Platform-appropriate application paths
plus a crash marker that survives an unclean shutdown. SHA-256, HMAC, PBKDF2,
hex and base64.

**`libs/dsp`** — planar audio buffers with explicit non-owning views, biquads
with RBJ cookbook designs, the BS.1770-4 loudness meter, true-peak metering,
dynamics, equalisers, the multiband compressor, stereo tools, FFT-based analysis,
and the composed `BroadcastProcessor` with factory presets.

**`libs/db`** — a RAII SQLite wrapper with prepared statements and transactions,
forward-only migrations keyed on `PRAGMA user_version`, domain models, and one
repository per aggregate.

**`libs/sched`** — the rotation engine (candidate scoring and rule relaxation)
and the log builder (clockwheel resolution, hard times, drift accounting).

**`libs/engine`** — sample sources, playout decks, the mixer, the routing
matrix, dead-air detection, the automation state machine and the composed
`StationEngine` that produces the health snapshot.

**`libs/stream`** — a dependency-free TCP socket, the encoder interface, the
Icecast/Shoutcast source client and the multi-target manager.

**`sdk`** — the C plugin ABI plus a header-only C++ wrapper.

**`apps/cw-studio`** — the Qt 6 operator interface. It owns no engine state: an
`EngineBridge` runs the engine on its own thread and delivers a single snapshot
per frame through a Qt signal, and every command from the interface is a queued
call. That boundary is deliberate — it is what guarantees a slow repaint, a
large library query or a blocked dialog can never delay the audio thread.

![The studio on air](images/studio-on-air.png)

## Threading model

The single hard rule: **the audio thread never blocks.**

| Thread | Responsibility | Constraints |
|---|---|---|
| Audio | `StationEngine::processBlock()` — decks, mixer, processing, metering | No allocation, no locks that can wait, no I/O. Uses `try_lock` and degrades to silence-passing rather than waiting. |
| Control | `AutomationEngine::tick()`, event pump, history writes | 10 Hz. May allocate and touch the database. |
| Stream target | One per destination: encode, connect, send, reconnect | Reads from a lock-free ring. A hung server blocks only itself. |
| Logger | Drains the log queue to sinks | Bounded queue; oldest entries are dropped rather than stalling a producer. |
| Metering | FFT for the spectrum analyser | Reads a ring the audio thread writes. |

Data crosses thread boundaries through exactly three mechanisms: lock-free rings
for sample data, atomics for scalar state (levels, positions, transport state),
and the event bus for anything else.

## Data flow, one block

```
 schedule_log ──► AutomationEngine ──► PlayoutDeck A ─┐
                       (control)                      ├─► sum
                                      PlayoutDeck B ─┘     │
                                                           ▼
   live inputs, carts ──► Mixer ──► programme bus ─────► + ─┐
                                                            ▼
                                              BroadcastProcessor
                                    (AGC → gate → EQ → dynamic EQ →
                                     de-esser → multiband → exciter →
                                     stereo → phase → maximiser → meter)
                                                            │
                          ┌─────────────────────────────────┼──────────────┐
                          ▼                                 ▼              ▼
                  DeadAirDetector                  audio device      StreamManager
                          │                                              │
                          ▼                                              ▼
                   HealthAlertEvent ──► health_event table        target threads
```

## Failure handling

Every one of these paths is exercised by a test.

| Failure | Response |
|---|---|
| Media file missing or corrupt | Skip, mark the log entry `error`, raise a warning health event, continue. Five consecutive failures switch to emergency mode. |
| Log empty | Fallback provider supplies an emergency bed; if that is unavailable, a quiet reference tone — never silence. |
| Category exhausted by separation rules | Relax artist separation, then all rest rules, in that order, logging each relaxation. |
| Streaming server unreachable | Exponential backoff to a 60 s cap, on the target thread only. Audio is unaffected. |
| Streaming server slow | The ring absorbs ~8 s; beyond that, the oldest audio is dropped and counted. The mixer never stalls. |
| Programme bus silent | Dead-air detection at frame resolution raises a critical health event. |
| Unclean shutdown | The crash marker is detected on next start and reported. |
| Database written by a newer release | Migration refuses rather than corrupting the station. |
