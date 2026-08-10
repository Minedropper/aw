// CarrierWave DSP - Dynamics processors (gate, compressor, AGC, de-esser, limiter)
#pragma once

#include "cw/dsp/AudioBuffer.hpp"
#include "cw/dsp/Biquad.hpp"

#include <vector>

namespace cw::dsp {

enum class DetectorMode : std::uint8_t { Peak, Rms };

/// Envelope follower with independent attack/release and optional RMS averaging.
class EnvelopeFollower {
public:
    void prepare(core::SampleRate sr) noexcept { sr_ = sr; recompute(); }
    void setTimes(double attackMs, double releaseMs) noexcept {
        attackMs_ = attackMs; releaseMs_ = releaseMs; recompute();
    }
    void setMode(DetectorMode mode) noexcept { mode_ = mode; }
    void reset() noexcept { env_ = 0.0; rms_ = 0.0; }

    [[nodiscard]] inline double process(double input) noexcept {
        double rectified;
        if (mode_ == DetectorMode::Rms) {
            rms_ = rmsCoeff_ * rms_ + (1.0 - rmsCoeff_) * input * input;
            rectified = std::sqrt(rms_);
        } else {
            rectified = std::fabs(input);
        }
        const double coeff = rectified > env_ ? attackCoeff_ : releaseCoeff_;
        env_ = coeff * env_ + (1.0 - coeff) * rectified;
        return env_;
    }

    [[nodiscard]] double value() const noexcept { return env_; }

private:
    void recompute() noexcept {
        attackCoeff_  = core::onePoleCoeff(attackMs_, sr_);
        releaseCoeff_ = core::onePoleCoeff(releaseMs_, sr_);
        rmsCoeff_     = core::onePoleCoeff(10.0, sr_);
    }

    core::SampleRate sr_{48000.0};
    DetectorMode mode_{DetectorMode::Peak};
    double attackMs_{5.0}, releaseMs_{100.0};
    double attackCoeff_{0.0}, releaseCoeff_{0.0}, rmsCoeff_{0.0};
    double env_{0.0}, rms_{0.0};
};

struct CompressorSettings {
    double thresholdDb   = -18.0;
    double ratio         = 3.0;      ///< 1.0 = bypass, >= 20 behaves as limiting
    double kneeDb        = 6.0;      ///< total soft-knee width
    double attackMs      = 10.0;
    double releaseMs     = 120.0;
    double makeupDb      = 0.0;
    double sidechainHpHz = 0.0;      ///< 0 disables the sidechain high-pass
    bool   autoMakeup    = false;
    bool   programRelease = true;    ///< dual time-constant, broadcast style
    DetectorMode detector = DetectorMode::Rms;
};

/// Feed-forward compressor with log-domain gain computation and true stereo linking.
class Compressor {
public:
    void prepare(core::SampleRate sr, core::ChannelIndex channels);
    void reset() noexcept;

    void setSettings(const CompressorSettings& s) noexcept;
    [[nodiscard]] const CompressorSettings& settings() const noexcept { return settings_; }

    void process(AudioBufferView& buffer) noexcept;

    /// Gain reduction currently applied, in dB (always <= 0).
    [[nodiscard]] double gainReductionDb() const noexcept { return gainReductionDb_; }

private:
    [[nodiscard]] double computeGainDb(double levelDb) const noexcept;

    CompressorSettings settings_{};
    core::SampleRate   sr_{48000.0};
    core::ChannelIndex channels_{2};
    EnvelopeFollower   detector_;
    EnvelopeFollower   slowDetector_;
    std::vector<Biquad> sidechainHp_;
    double envDb_{0.0};
    double attackCoeff_{0.0}, releaseCoeff_{0.0}, slowReleaseCoeff_{0.0};
    double gainReductionDb_{0.0};
    double autoMakeupDb_{0.0};
};

struct GateSettings {
    double thresholdDb = -45.0;
    double rangeDb     = -60.0;   ///< attenuation when fully closed
    double attackMs    = 1.0;
    double holdMs      = 120.0;
    double releaseMs   = 250.0;
    double hysteresisDb = 3.0;    ///< closes at threshold - hysteresis
};

/// Broadcast noise gate with hold time and hysteresis - keeps mic channels clean
/// without chattering on breath or room tone.
class NoiseGate {
public:
    void prepare(core::SampleRate sr, core::ChannelIndex channels);
    void reset() noexcept;
    void setSettings(const GateSettings& s) noexcept;
    void process(AudioBufferView& buffer) noexcept;
    [[nodiscard]] bool open() const noexcept { return open_; }
    [[nodiscard]] double attenuationDb() const noexcept { return core::gainToDb(gain_); }

private:
    GateSettings     settings_{};
    core::SampleRate sr_{48000.0};
    EnvelopeFollower detector_;
    double  gain_{1.0};
    double  attackCoeff_{0.0}, releaseCoeff_{0.0};
    long    holdSamples_{0}, holdCounter_{0};
    bool    open_{false};
};

struct AgcSettings {
    double targetDb    = -18.0;
    double maxGainDb   = 12.0;
    double minGainDb   = -12.0;
    double attackMs    = 250.0;
    double releaseMs   = 2000.0;
    double gateDb      = -50.0;   ///< freeze the AGC below this input level
    double windowMs    = 400.0;
};

/// Slow automatic gain control used ahead of the processing chain so that guest
/// mics, phone-ins and legacy carts arrive at a consistent level.
class Agc {
public:
    void prepare(core::SampleRate sr, core::ChannelIndex channels);
    void reset() noexcept;
    void setSettings(const AgcSettings& s) noexcept;
    void process(AudioBufferView& buffer) noexcept;
    [[nodiscard]] double currentGainDb() const noexcept { return gainDb_; }

private:
    AgcSettings      settings_{};
    core::SampleRate sr_{48000.0};
    EnvelopeFollower detector_;
    double gainDb_{0.0};
    double attackCoeff_{0.0}, releaseCoeff_{0.0};
};

struct DeEsserSettings {
    double frequencyHz = 6500.0;
    double thresholdDb = -28.0;
    double ratio       = 4.0;
    double rangeDb     = -12.0;
    double bandwidth   = 1.4;   ///< Q of the detection band
    bool   listen      = false; ///< monitor the sibilance band only
};

/// Split-band de-esser: detects energy in the sibilance band and applies gain
/// reduction to that band only, leaving the rest of the spectrum untouched.
class DeEsser {
public:
    void prepare(core::SampleRate sr, core::ChannelIndex channels);
    void reset() noexcept;
    void setSettings(const DeEsserSettings& s) noexcept;
    void process(AudioBufferView& buffer) noexcept;
    [[nodiscard]] double gainReductionDb() const noexcept { return reductionDb_; }

private:
    DeEsserSettings    settings_{};
    core::SampleRate   sr_{48000.0};
    core::ChannelIndex channels_{2};
    std::vector<Biquad> bandFilter_;   // extracts the sibilance band
    EnvelopeFollower    detector_;
    double reductionDb_{0.0};
};

} // namespace cw::dsp
