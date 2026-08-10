# What is implemented, and what is not

This document exists so that nobody discovers a gap at the moment they need it.
The original specification for CarrierWave listed roughly thirty modules. A
substantial and coherent subset is finished, tested and running; the rest is
not. Both lists are below, in full.

---

## Implemented and tested

These are covered by the automated suites (`cw_test_dsp`: 24 tests, `cw_test_system`: 28 tests) and
were verified end to end by running the daemon against a real station database.

### Signal processing — `libs/dsp`
Complete. 24 tests, including verification against the EBU Tech 3341 reference
values.

- EBU R128 / ITU-R BS.1770-4 loudness: momentary, short-term, integrated with
  absolute (−70 LUFS) and relative (−10 LU) gating, loudness range per Tech 3342
- True-peak metering, 4× polyphase oversampling with a Kaiser-windowed sinc
- Parametric EQ (12 bands) and dynamic EQ (6 bands)
- Compressor with soft knee, stereo link, programme-dependent release, sidechain
  high-pass and auto make-up
- Noise gate with hold and hysteresis, AGC, de-esser
- Look-ahead brickwall limiter (sliding-minimum, overshoot-free) and maximiser
- Multiband compressor with Linkwitz-Riley crossovers and all-pass phase
  compensation, so the recombined output stays flat
- Stereo enhancer with running correlation and automatic mono-compatibility
  protection, phase rotator, psychoacoustic exciter
- FFT spectrum analyser and triggered oscilloscope, both lock-free from the
  audio thread
- Complete broadcast chain with FM, DAB, streaming, podcast and transparent
  factory presets

### Persistence — `libs/db`
Complete. Four forward-only migrations covering stations, users, permissions,
audit log, encrypted settings, categories, media (with FTS5 full-text search),
play history, clockwheels, schedule log, advertisers, campaigns, spot log,
cartwall, stream targets, stream health, recordings, health events and workspace
layouts. WAL mode, transactions, integrity checking.

### Scheduling — `libs/sched`
Complete. Rotation scoring across rest time, play balance, daypart energy, tempo
flow and Camelot-wheel key compatibility; separation rules enforced in SQL;
graduated rule relaxation so a category can never come back empty; clockwheel
resolution with hard-time handling and drift reporting; deterministic given a
seed.

### Playout — `libs/engine`
Complete. WAV/RF64 reader (PCM 8/16/24/32 and IEEE float, with mono upmix),
playout decks with cue points and click-free fades, mixer with programme/cue/
record buses and constant-power panning, N×M routing matrix with smoothed
crosspoints, frame-accurate dead-air detection, and an automation engine with
look-ahead loading, intro/outro-aware transitions, beat alignment, loudness
matching and automatic recovery from unplayable items.

### Credentials — `libs/core`, `libs/db`
Complete. AES-256-GCM implemented in-tree and verified against NIST SP 800-38D
test cases 13, 14 and 16; PBKDF2-derived master key; per-secret random nonces;
the setting key authenticated as associated data so a ciphertext cannot be moved
between settings; tamper and wrong-passphrase detection that throws rather than
returning empty; passphrase rotation that decrypts everything before rewriting
anything. The daemon and CLI both use it, and the master passphrase is read from
`CW_MASTER_PASSPHRASE` or `CW_MASTER_PASSPHRASE_FILE`.

### Plugin host — `libs/engine`
Complete. `dlopen`/`LoadLibrary` loading with `RTLD_LOCAL` isolation, ABI
version validation before any other descriptor field is read, descriptor
sanity checks, per-plugin error recording so one broken library never stops the
scan, instantiation as a normal `IDspModule` in the air chain, parameter
enumeration, and opaque state save/restore. Tested against a real example
plugin (`examples/plugins/tilt-eq`) built and loaded through the real loader.

### Studio GUI — `apps/cw-studio`
Complete for the panels listed here, built and run against Qt 6.4. Dockable,
tabbable panels with saved workspace layouts (stored per station in the
database, so a layout follows the operator between machines); dark and light
themes; transport toolbar carrying the on-air state; two playout decks with
circular time displays that mark the intro and outro windows on the ring; live
programme metering (peak/RMS with peak hold, EBU R128 momentary/short-term/
integrated against the station target, true-peak ceiling, correlation, log
spectrum); mixer strips with fader, pan, mute, solo and per-channel meters;
library browser with search and category filtering; playout log with unresolved
and error states highlighted; cartwall; processing preset control; station
health dashboard with stream status and event history; routing matrix editor;
plugin browser that also lists rejected plugins and why.

The engine runs on its own thread and the UI reads snapshots delivered through
Qt signals, so a slow repaint can never delay audio. A `--capture` option
renders the window to PNG, which is how the layout is checked in an environment
with no display.

### Applications
`cw-cli` (init, scan, analyse, search, clock-create, clock-assign, build-log,
log, status, user-add, user-list, audit, measure, process, selftest) and `cwd`
(headless daemon with emergency fallback, health-event persistence and
now-playing metadata push).

### Infrastructure
CMake build with cleanly optional dependencies, four GitHub Actions workflows
(matrix build, sanitiser and coverage testing, nightly soak, signed release),
CPack packaging for NSIS/DEB/DMG, an AppImage script, a systemd unit with
real-time scheduling limits, and macOS/Windows signing scripts.

---

## Partially implemented

**Streaming — `libs/stream`.** The Icecast 2 and Shoutcast source-client
protocols are complete and correct: handshake, authentication, ICY metadata over
a separate admin request, exponential reconnect backoff capped at 60 s, an
8-second ring buffer, per-target statistics, and full isolation between targets.
The **PCM/L16 encoder is the only encoder implemented**. MP3, AAC, Opus and FLAC
require the FFmpeg backend, which is not written — `makeEncoder()` returns a
precise error naming the missing component rather than failing silently. RTMP,
SRT, HLS, MPEG-TS and RTP have database schema and configuration support but no
transport implementation.

**Audio device I/O.** The engine is device-agnostic and correct, but no ASIO,
WASAPI, CoreAudio, ALSA, JACK or PortAudio backend is wired up. `cwd` paces
against the wall clock, which is why it runs correctly in CI and containers, but
a production install needs a real device callback driving `processBlock()`.

**Metadata.** The library scanner reads WAV headers and derives titles from
filenames. There is no ID3, Vorbis-comment or BWF tag reader, so artist, album
and year stay empty on import until set another way.

*(Credential encryption moved to the implemented list in this revision.)*

---

## Not implemented

The following were in the specification and have **no implementation**. Some
have supporting database schema, which is noted where relevant.

*(The studio GUI moved to the implemented list in this revision.)*
- **Cartwall persistence** — the cartwall plays instantly from the studio and
  mixes onto the programme bus through its own channels, but assignments live
  only for the session; the `cart_page` and `cart_button` tables are not yet
  read or written, so a layout is lost when the studio closes.
- **Voice tracking** — recording against surrounding items with ducking.
- **Time delay and profanity delay** — the dump-and-rebuild buffer.
- **Aircheck recorder, audio archive, podcast production** — schema exists
  (`recording`), capture and export do not.
- **Traffic and commercial scheduling** — schema exists (`advertiser`,
  `campaign`, `spot_log`); the break-filling and reconciliation logic does not.
- **News insertion** — `insertNow()` provides the mechanism; there is no news
  service integration or scheduled bulletin handling.
- **Emergency Broadcast System** — no EAS/CAP handling.
- **Stream monitor and signal watchdog** — per-target statistics are collected
  and health events are persisted, but there is no listener-count polling,
  external stream verification or escalation.
- **Backup automation** — no scheduled database or library backup.
- **Audio fingerprinting** — the `fingerprint` column is never populated.
- **AI playlist generation** — no local model integration.
- **Intro/outro auto-detection** — the fields exist and the transition engine
  uses them, but nothing detects them automatically; `analyse` sets cue points
  only.
- **Beat matching** — transitions align to whole beats when BPM is known, but
  nothing detects BPM, and there is no time-stretching beat match.
- **NDI, RTP and Dante inputs; virtual and browser audio inputs.**
- **Hardware control** — Stream Deck and MIDI surfaces.
- **Multi-station profiles** — the schema is multi-station throughout, but each
  `cwd` process serves exactly one station.
- **Theme SDK and extension SDK** — the plugin SDK defines a `Theme` plugin kind,
  but there is no theme loading mechanism (it would live in the unbuilt GUI).
*(The plugin host moved to the implemented list in this revision.)*

---

## Honest summary

What exists is a working headless broadcast system: it imports a library,
measures it to broadcast standards, schedules music by real rotation rules,
plays it out with professional transitions, processes it through a full on-air
chain, recovers from failures, and can feed an Icecast server in linear PCM.

What does not exist is the operator-facing half — the GUI — and the long tail of
station-integration features. The gap between "the audio engine is finished" and
"a station can run on this" is now real audio device I/O and the FFmpeg
encoders. Those two are the honest remaining prerequisites for a first
production deployment.
