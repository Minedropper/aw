# Changelog

All notable changes to CarrierWave are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and the project uses
[semantic versioning](https://semver.org/spec/v2.0.0.html).

## [1.0.0] - 2026-08-10

First complete build of the headless broadcast engine.

### Added

**Signal processing.** Full EBU R128 / ITU-R BS.1770-4 loudness measurement with
gating and loudness range, 4x oversampled true-peak metering, parametric and
dynamic equalisers, compressor, noise gate, AGC, de-esser, look-ahead brickwall
limiter, maximiser, phase-compensated multiband compressor, stereo enhancer with
mono-compatibility protection, phase rotator, psychoacoustic exciter, FFT
spectrum analyser and triggered oscilloscope. Factory presets for FM, DAB,
internet radio, podcast and transparent measurement.

**Persistence.** SQLite schema in four forward-only migrations covering
stations, users, permissions, audit trail, media library with full-text search,
play history, clockwheels, schedule log, traffic, cartwall, stream targets,
stream health, recordings and health events.

**Scheduling.** Rotation engine scoring rest time, play balance, daypart energy,
tempo flow and harmonic key compatibility, with separation rules enforced in SQL
and graduated relaxation so a category never returns empty. Deterministic
clockwheel-driven log builder with hard-time handling and drift reporting.

**Playout.** WAV/RF64 reader, playout decks with cue points and click-free
fades, mixer with programme, cue and record buses, N x M routing matrix with
smoothed crosspoints, frame-accurate dead-air detection, and an automation
engine with look-ahead loading, intro/outro-aware transitions, beat alignment,
per-item loudness matching and automatic recovery from unplayable content.

**Streaming.** Icecast 2 and Shoutcast source clients with ICY metadata,
exponential reconnect backoff and full isolation between targets. Linear PCM
encoder.

**Applications.** `cw-cli` for station administration, library analysis and
offline processing; `cwd`, the headless 24/7 playout daemon with emergency
fallback and health-event persistence.

**Plugin SDK.** Stable C ABI with a header-only C++ wrapper, covering DSP,
source, encoder, metadata, controller, automation and theme plugin kinds.

**Infrastructure.** CMake build with cleanly optional Qt, FFmpeg and OpenSSL
integration; GitHub Actions workflows for matrix builds, sanitiser and coverage
runs, nightly soak testing and signed releases; CPack packaging for Windows
NSIS, Debian and macOS disk images, plus an AppImage script and a hardened
systemd unit.

### Fixed during development

- `AudioBuffer` copy and move left the channel pointer table aliasing the source
  buffer, so a copied buffer wrote into the original.
- The multiband compressor did not phase-compensate bands split off early, so
  recombination was not flat. Bands now pass through the remaining crossovers as
  all-pass filters.
- A short item with no outro marker satisfied the default two-second outro
  window immediately, so automation fired the next item on top of it. The window
  is now capped at half the item length.

### Known limitations

See `docs/LIMITATIONS.md`. In short: there is no GUI, no audio device backend,
no encoders beyond linear PCM, and no credential encryption yet.

## [1.1.0] - 2026-08-10

### Added

**Credential encryption.** AES-256-GCM implemented in-tree and verified against
the NIST SP 800-38D test vectors, with a PBKDF2-derived master key, per-secret
random nonces and the setting key authenticated as associated data. The new
`CredentialStore` encrypts stream passwords and API tokens at rest, detects
tampering and wrong passphrases loudly rather than silently, and supports
passphrase rotation. The daemon and CLI both read the master passphrase from
`CW_MASTER_PASSPHRASE` or `CW_MASTER_PASSPHRASE_FILE`.

**Plugin host.** Native plugin loading through `dlopen`/`LoadLibrary` with
`RTLD_LOCAL` isolation, ABI validation before any descriptor field is trusted,
per-plugin error reporting, instantiation as a regular DSP chain module,
parameter enumeration and opaque state save/restore. Ships with a working
example plugin that the test suite builds and loads through the real loader.

**CLI commands.** `stream-add` and `stream-list` (with up-front codec
availability checking), `credentials` for managing and rotating secrets without
ever printing them, and `plugins` for listing discovered and rejected plugins.

### Fixed

- `Statement::bind(int, const char*)` resolved to the `bool` overload through
  the standard pointer-to-bool conversion, so every call passing a string
  literal silently stored the integer 1 instead of the text. This corrupted the
  credential store's salt record. An explicit `const char*` overload now takes
  precedence, with a regression test.

## [1.2.0] - 2026-08-10

### Added

**Studio GUI (`cw-studio`).** A complete Qt 6 operator interface: dockable and
tabbable panels with workspace layouts saved per station in the database, dark
and light themes, a transport toolbar carrying the on-air state, two playout
decks with circular time displays marking the intro and outro windows, live
programme metering (peak with hold, EBU R128 momentary/short-term/integrated
against the station target, true peak, correlation, log-frequency spectrum),
mixer strips, library browser, playout log, cartwall, processing control,
station health dashboard, routing matrix editor and a plugin browser that also
reports rejected plugins and why.

The engine runs on a dedicated thread and the interface consumes snapshots
through Qt signals, so a slow repaint can never delay audio. A `--capture`
option renders the window to PNG for documentation and for layout regression
checks on machines with no display.

### Fixed

Building the interface exposed three faults in the automation core that were
invisible from the command line, because the log recorded the intended
behaviour rather than the actual one:

- A deck in the `Cueing` state was treated as free, so the item already cued on
  it was overwritten on the next tick. Items were marked cued in the log and
  then **silently skipped** — five consecutive tracks were lost in testing.
- Look-ahead loading was abandoned during a crossfade, because the outgoing deck
  reports `Ending` and the retry condition tested `loaded()`, which a finished
  deck still satisfies. Prefetching is now separated from handing the file to a
  deck, so the next item is opened as soon as it is known.
- A transition could fire onto an empty deck, which is precisely how a playout
  system produces dead air. Transitions onto an unloaded deck are now refused
  and retried.

Automation status is now derived from the decks themselves rather than from
internal bookkeeping, so the now-playing and next readouts cannot disagree with
what is actually on air.
