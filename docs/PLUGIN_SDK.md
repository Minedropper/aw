# Plugin SDK

Plugins are shared libraries exporting one C entry point. The ABI is C on
purpose: a plugin built with a different compiler or standard library must still
load safely into a running playout system.

> The SDK and its ABI are complete. The **host-side loader** — the code that
> scans a plugin directory, validates ABI versions and instantiates plugins — is
> not yet implemented. See `docs/LIMITATIONS.md`.

## A minimal DSP plugin

```cpp
#include <cw/sdk/Plugin.h>
#include <cmath>

class TiltEq : public cw::sdk::PluginBase {
public:
    void prepare(double sampleRate, std::uint32_t, std::uint32_t) override {
        sampleRate_ = sampleRate;
        state_.fill(0.0);
    }

    void process(CwAudioBlock& block) override {
        const double coeff = std::exp(-2.0 * 3.14159265 * 700.0 / sampleRate_);
        for (std::uint32_t c = 0; c < block.channelCount && c < state_.size(); ++c) {
            for (std::uint32_t i = 0; i < block.frameCount; ++i) {
                const double x = block.channels[c][i];
                state_[c] = x + coeff * (state_[c] - x);       // one-pole low
                const double low  = state_[c];
                const double high = x - low;
                block.channels[c][i] =
                    static_cast<float>(low * lowGain_ + high * highGain_);
            }
        }
    }

    std::vector<CwParameterInfo> parameters() const override {
        return { { "tilt", "Tilt", "dB", -6.0, 6.0, 0.0, 0 } };
    }

    double parameter(std::uint32_t) const override { return tiltDb_; }

    void setParameter(std::uint32_t, double value) override {
        tiltDb_   = value;
        lowGain_  = std::pow(10.0, -value / 40.0);
        highGain_ = std::pow(10.0,  value / 40.0);
    }

private:
    double sampleRate_{48000.0};
    double tiltDb_{0.0}, lowGain_{1.0}, highGain_{1.0};
    std::array<double, 8> state_{};
};

CW_REGISTER_PLUGIN(TiltEq, CwPluginKind_Dsp, "com.example.tilt-eq",
                   "Tilt EQ", "Example Audio", "1.0.0",
                   "Single-control spectral tilt")
```

Build it as a shared library against `cw::sdk` and nothing else:

```cmake
add_library(tilt_eq MODULE TiltEq.cpp)
target_link_libraries(tilt_eq PRIVATE cw::sdk)
set_target_properties(tilt_eq PROPERTIES PREFIX "" SUFFIX ".cwplugin")
```

## Rules

**`process()` runs on the audio thread.** No allocation, no locks, no file or
network access, no logging. Anything else risks a dropout on air.

**`prepare()` is where you allocate.** It is called before playback and whenever
the sample rate or block size changes.

**Report your latency.** If your plugin delays the signal, call
`host->reportLatency()` from `prepare()` so the host can compensate. A plugin
that lies about its latency will pull the whole air chain out of alignment.

**Validate the ABI version.** The host refuses any plugin whose `abiVersion`
does not match `CW_PLUGIN_ABI_VERSION`. Rebuild against the SDK shipped with the
release you target.

## Plugin kinds

| Kind | Purpose |
|---|---|
| `Dsp` | Audio processing modules for the insert chain |
| `Source` | Input devices and network receivers |
| `Encoder` | Streaming codecs and delivery targets |
| `Metadata` | Now-playing exporters, RDS, HD Radio |
| `Controller` | Hardware surfaces, MIDI, Stream Deck |
| `Automation` | Alternative scheduling and selection strategies |
| `Theme` | UI theme packages |
