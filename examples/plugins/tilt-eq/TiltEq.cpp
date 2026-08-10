// Example CarrierWave plugin: a single-control spectral tilt.
//
// Doubles as the host's integration test: it is built by the test suite, loaded
// through the real plugin loader, and its effect on audio is measured.

#include <cw/sdk/Plugin.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>

class TiltEq : public cw::sdk::PluginBase {
public:
    void prepare(double sampleRate, std::uint32_t, std::uint32_t) override {
        sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
        // One-pole split at 700 Hz: everything below is "low", the remainder
        // is "high", and the two are recombined with opposing gains.
        coefficient_ = std::exp(-2.0 * 3.14159265358979 * 700.0 / sampleRate_);
        state_.fill(0.0);
    }

    void reset() override { state_.fill(0.0); }

    void process(CwAudioBlock& block) override {
        const auto channels = std::min<std::uint32_t>(block.channelCount,
                                                      static_cast<std::uint32_t>(state_.size()));
        for (std::uint32_t c = 0; c < channels; ++c) {
            double filter = state_[c];
            float* samples = block.channels[c];
            for (std::uint32_t i = 0; i < block.frameCount; ++i) {
                const double x = static_cast<double>(samples[i]);
                filter = x + coefficient_ * (filter - x);
                const double high = x - filter;
                samples[i] = static_cast<float>(filter * lowGain_ + high * highGain_);
            }
            state_[c] = filter;
        }
    }

    [[nodiscard]] std::vector<CwParameterInfo> parameters() const override {
        return { CwParameterInfo{ "tilt", "Tilt", "dB", -12.0, 12.0, 0.0, 0 } };
    }

    [[nodiscard]] double parameter(std::uint32_t) const override { return tiltDb_; }

    void setParameter(std::uint32_t, double value) override {
        tiltDb_   = std::clamp(value, -12.0, 12.0);
        lowGain_  = std::pow(10.0, -tiltDb_ / 40.0);
        highGain_ = std::pow(10.0,  tiltDb_ / 40.0);
    }

    [[nodiscard]] std::string saveState() const override { return std::to_string(tiltDb_); }

    void loadState(const std::string& state) override {
        try { setParameter(0, std::stod(state)); } catch (...) { setParameter(0, 0.0); }
    }

private:
    double sampleRate_{48000.0};
    double coefficient_{0.9};
    double tiltDb_{0.0};
    double lowGain_{1.0};
    double highGain_{1.0};
    std::array<double, 8> state_{};
};

CW_REGISTER_PLUGIN(TiltEq, CwPluginKind_Dsp, "systems.carrierwave.example.tilt-eq",
                   "Tilt EQ", "CarrierWave Systems", "1.0.0",
                   "Single-control spectral tilt, shipped as a plugin SDK example")
