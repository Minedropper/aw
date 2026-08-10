// CarrierWave DSP - Look-ahead brickwall limiter and loudness maximizer
#pragma once

#include "cw/dsp/AudioBuffer.hpp"

#include <vector>

namespace cw::dsp {

struct LimiterSettings {
    double ceilingDb    = -1.0;   ///< output ceiling (dBFS, or dBTP when oversampled)
    double lookaheadMs  = 3.0;
    double releaseMs    = 60.0;
    double kneeDb       = 1.0;
    bool   truePeak     = true;   ///< 4x oversampled detection
    bool   stereoLink   = true;
};

/// Zero-overshoot look-ahead limiter.
///
/// The gain signal is computed from a delayed-lookahead peak detector and then
/// smoothed with a **maximum-hold cascade**, guaranteeing that the gain curve
/// reaches its minimum exactly when the offending sample arrives - no overshoot,
/// no pumping on isolated transients.
class Limiter {
public:
    void prepare(core::SampleRate sr, core::ChannelIndex channels);
    void reset() noexcept;

    void setSettings(const LimiterSettings& s);
    [[nodiscard]] const LimiterSettings& settings() const noexcept { return settings_; }

    void process(AudioBufferView& buffer) noexcept;

    [[nodiscard]] double gainReductionDb() const noexcept { return gainReductionDb_; }
    [[nodiscard]] core::FrameCount latencyFrames() const noexcept { return lookahead_; }

private:
    [[nodiscard]] double detectTruePeak(const AudioBufferView& buffer, core::FrameCount i,
                                        core::ChannelIndex channels) noexcept;

    LimiterSettings    settings_{};
    core::SampleRate   sr_{48000.0};
    core::ChannelIndex channels_{2};

    std::vector<std::vector<float>> delayLine_;   // [channel][lookahead]
    std::vector<float>              gainLine_;    // smoothed gain history
    std::vector<float>              peakLine_;    // sliding max-hold window
    core::FrameCount                lookahead_{144};
    core::FrameCount                writePos_{0};
    double                          envelope_{1.0};
    double                          releaseCoeff_{0.0};
    double                          gainReductionDb_{0.0};
    // 2x half-band interpolation state for inter-sample peak estimation.
    std::vector<double>             prev1_, prev2_, prev3_;
};

struct MaximizerSettings {
    double driveDb    = 0.0;
    double ceilingDb  = -0.3;
    double characterMix = 0.35;   ///< 0 = clean limiting, 1 = full soft saturation
    double releaseMs  = 45.0;
};

/// Loudness maximizer: soft-saturating gain stage feeding the brickwall limiter.
/// Adds density without the intermodulation artefacts of hard clipping.
class Maximizer {
public:
    void prepare(core::SampleRate sr, core::ChannelIndex channels);
    void reset() noexcept;
    void setSettings(const MaximizerSettings& s);
    void process(AudioBufferView& buffer) noexcept;
    [[nodiscard]] double gainReductionDb() const noexcept { return limiter_.gainReductionDb(); }
    [[nodiscard]] core::FrameCount latencyFrames() const noexcept { return limiter_.latencyFrames(); }

private:
    MaximizerSettings settings_{};
    Limiter           limiter_;
};

} // namespace cw::dsp
