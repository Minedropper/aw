// CarrierWave DSP - Stereo imaging, phase correction and harmonic excitation
#pragma once

#include "cw/dsp/AudioBuffer.hpp"
#include "cw/dsp/Biquad.hpp"
#include "cw/dsp/Dynamics.hpp"

#include <vector>

namespace cw::dsp {

struct StereoEnhancerSettings {
    double widthPercent    = 120.0;  ///< 0 = mono, 100 = unchanged, 200 = double width
    double bassMonoHz      = 120.0;  ///< sum to mono below this frequency (0 disables)
    double haasDelayMs     = 0.0;    ///< subtle side-channel delay for depth
    bool   monoCompatible  = true;   ///< clamp width when correlation goes negative
    double correlationFloor = -0.2;  ///< minimum acceptable correlation
};

/// Mid/side stereo enhancer with mono-compatibility protection.
///
/// FM and DAB transmitters penalise out-of-phase content, so the enhancer watches
/// the running correlation coefficient and pulls the width back automatically
/// whenever the signal would become mono-incompatible.
class StereoEnhancer {
public:
    void prepare(core::SampleRate sr, core::ChannelIndex channels);
    void reset() noexcept;
    void setSettings(const StereoEnhancerSettings& s);
    [[nodiscard]] const StereoEnhancerSettings& settings() const noexcept { return settings_; }

    void process(AudioBufferView& buffer) noexcept;

    /// Running Pearson correlation between L and R in [-1, +1].
    [[nodiscard]] double correlation() const noexcept { return correlation_; }
    /// Effective width after mono-compatibility limiting, as a linear factor.
    [[nodiscard]] double appliedWidth() const noexcept { return appliedWidth_; }

private:
    StereoEnhancerSettings settings_{};
    core::SampleRate       sr_{48000.0};
    Biquad                 bassLpL_, bassLpR_, bassHpL_, bassHpR_;
    std::vector<float>     haasDelay_;
    std::size_t            haasWrite_{0};
    std::size_t            haasSamples_{0};
    double                 sumLR_{0.0}, sumLL_{0.0}, sumRR_{0.0};
    double                 correlation_{1.0};
    double                 appliedWidth_{1.0};
    double                 smoothing_{0.0};
};

/// Broadcast phase rotator: a cascade of all-pass sections that reduces waveform
/// asymmetry (typical of close-miked voice) so the following clipper/limiter can
/// achieve more modulation for the same peak level.
class PhaseRotator {
public:
    void prepare(core::SampleRate sr, core::ChannelIndex channels);
    void reset() noexcept;
    void setStages(int stages) noexcept;
    void setFrequency(double hz);
    void setEnabled(bool enabled) noexcept { enabled_ = enabled; }
    [[nodiscard]] bool enabled() const noexcept { return enabled_; }

    void process(AudioBufferView& buffer) noexcept;

    /// Ratio of positive to negative peak over the last block; 1.0 = symmetric.
    [[nodiscard]] double asymmetry() const noexcept { return asymmetry_; }

private:
    core::SampleRate                 sr_{48000.0};
    double                           freq_{200.0};
    int                              stages_{4};
    std::vector<std::vector<Biquad>> sections_;  // [stage][channel]
    bool                             enabled_{true};
    double                           asymmetry_{1.0};
};

struct ExciterSettings {
    double crossoverHz = 3500.0;
    double amount      = 0.25;   ///< 0..1 blend of generated harmonics
    double driveDb     = 0.0;
    bool   evenHarmonics = false; ///< asymmetric (tube-like) instead of odd (tape-like)
};

/// Psychoacoustic exciter: generates harmonics from the upper band only and
/// blends them back, adding perceived presence without raising peak level.
class Exciter {
public:
    void prepare(core::SampleRate sr, core::ChannelIndex channels);
    void reset() noexcept;
    void setSettings(const ExciterSettings& s);
    void process(AudioBufferView& buffer) noexcept;

private:
    ExciterSettings     settings_{};
    core::SampleRate    sr_{48000.0};
    std::vector<Biquad> highpass_;
    std::vector<Biquad> postShelf_;
};

/// Goniometer / correlation source data for the UI vector scope.
struct StereoScopeFrame {
    float mid{0.0f};
    float side{0.0f};
};

} // namespace cw::dsp
