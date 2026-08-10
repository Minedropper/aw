#include "cw/dsp/Dynamics.hpp"

#include <algorithm>
#include <cmath>

namespace cw::dsp {

// ---------------------------------------------------------------- Compressor

void Compressor::prepare(core::SampleRate sr, core::ChannelIndex channels) {
    sr_       = sr > 0.0 ? sr : 48000.0;
    channels_ = std::max<core::ChannelIndex>(channels, 1);
    detector_.prepare(sr_);
    slowDetector_.prepare(sr_);
    sidechainHp_.assign(channels_, Biquad{});
    setSettings(settings_);
    reset();
}

void Compressor::reset() noexcept {
    detector_.reset();
    slowDetector_.reset();
    for (auto& f : sidechainHp_) f.reset();
    envDb_ = core::kSilenceDb;
    gainReductionDb_ = 0.0;
}

void Compressor::setSettings(const CompressorSettings& s) noexcept {
    settings_ = s;
    settings_.ratio = std::max(1.0, settings_.ratio);
    settings_.kneeDb = std::max(0.0, settings_.kneeDb);

    detector_.setMode(settings_.detector);
    detector_.setTimes(settings_.attackMs, settings_.releaseMs);
    slowDetector_.setMode(settings_.detector);
    slowDetector_.setTimes(settings_.attackMs, settings_.releaseMs * 6.0);

    attackCoeff_      = core::onePoleCoeff(settings_.attackMs, sr_);
    releaseCoeff_     = core::onePoleCoeff(settings_.releaseMs, sr_);
    slowReleaseCoeff_ = core::onePoleCoeff(settings_.releaseMs * 6.0, sr_);

    if (settings_.sidechainHpHz > 0.0) {
        const auto c = BiquadDesign::make(FilterType::HighPass, settings_.sidechainHpHz,
                                          0.7071, 0.0, sr_);
        for (auto& f : sidechainHp_) f.setCoeffs(c);
    }

    // Auto makeup approximates the loss at 0 dBFS-relative programme level.
    autoMakeupDb_ = settings_.autoMakeup
        ? -computeGainDb(settings_.thresholdDb + 10.0) * 0.75
        : 0.0;
}

double Compressor::computeGainDb(double levelDb) const noexcept {
    const double over = levelDb - settings_.thresholdDb;
    const double knee = settings_.kneeDb;
    const double slope = 1.0 - 1.0 / settings_.ratio;

    if (knee > 0.0 && over > -knee * 0.5 && over < knee * 0.5) {
        const double x = over + knee * 0.5;
        return -slope * (x * x) / (2.0 * knee);   // quadratic knee interpolation
    }
    return over <= 0.0 ? 0.0 : -slope * over;
}

void Compressor::process(AudioBufferView& buffer) noexcept {
    if (buffer.empty() || settings_.ratio <= 1.0001) { gainReductionDb_ = 0.0; return; }
    const auto channels = std::min(buffer.channels(), channels_);
    const auto frames   = buffer.frames();
    const double makeup = core::dbToGain(settings_.makeupDb + autoMakeupDb_);

    double worstReduction = 0.0;

    for (core::FrameCount i = 0; i < frames; ++i) {
        // Stereo-linked detection: the loudest channel drives both, so the
        // stereo image never shifts under gain reduction.
        double detect = 0.0;
        for (core::ChannelIndex c = 0; c < channels; ++c) {
            double s = static_cast<double>(buffer.channel(c)[i]);
            if (settings_.sidechainHpHz > 0.0) s = sidechainHp_[c].processSample(s);
            detect = std::max(detect, std::fabs(s));
        }

        const double envFast = detector_.process(detect);
        const double levelDb = core::gainToDb(envFast);
        const double targetDb = computeGainDb(levelDb);

        // Program-dependent release: a fast stage handles transients while a slow
        // stage holds long-term reduction, which is what keeps speech natural.
        double coeff;
        if (targetDb < envDb_) {
            coeff = attackCoeff_;
        } else if (settings_.programRelease) {
            const double slowEnv = slowDetector_.process(detect);
            const double depth   = std::clamp(-core::gainToDb(std::max(slowEnv, 1e-9)) / 40.0, 0.0, 1.0);
            coeff = releaseCoeff_ + (slowReleaseCoeff_ - releaseCoeff_) * (1.0 - depth);
        } else {
            coeff = releaseCoeff_;
        }
        envDb_ = coeff * envDb_ + (1.0 - coeff) * targetDb;
        if (!std::isfinite(envDb_)) envDb_ = 0.0;

        worstReduction = std::min(worstReduction, envDb_);
        const double gain = core::dbToGain(envDb_) * makeup;
        for (core::ChannelIndex c = 0; c < channels; ++c)
            buffer.channel(c)[i] = static_cast<float>(static_cast<double>(buffer.channel(c)[i]) * gain);
    }
    gainReductionDb_ = worstReduction;
}

// ----------------------------------------------------------------- NoiseGate

void NoiseGate::prepare(core::SampleRate sr, core::ChannelIndex) {
    sr_ = sr > 0.0 ? sr : 48000.0;
    detector_.prepare(sr_);
    detector_.setMode(DetectorMode::Peak);
    setSettings(settings_);
    reset();
}

void NoiseGate::reset() noexcept {
    detector_.reset();
    gain_ = 1.0;
    holdCounter_ = 0;
    open_ = false;
}

void NoiseGate::setSettings(const GateSettings& s) noexcept {
    settings_ = s;
    detector_.setTimes(0.5, 20.0);
    attackCoeff_  = core::onePoleCoeff(settings_.attackMs, sr_);
    releaseCoeff_ = core::onePoleCoeff(settings_.releaseMs, sr_);
    holdSamples_  = static_cast<long>(settings_.holdMs * 0.001 * sr_);
}

void NoiseGate::process(AudioBufferView& buffer) noexcept {
    if (buffer.empty()) return;
    const auto channels    = buffer.channels();
    const double floorGain = core::dbToGain(settings_.rangeDb);
    const double openDb    = settings_.thresholdDb;
    const double closeDb   = settings_.thresholdDb - settings_.hysteresisDb;

    for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
        double detect = 0.0;
        for (core::ChannelIndex c = 0; c < channels; ++c)
            detect = std::max(detect, std::fabs(static_cast<double>(buffer.channel(c)[i])));

        const double levelDb = core::gainToDb(detector_.process(detect));
        if (levelDb > openDb) {
            open_ = true;
            holdCounter_ = holdSamples_;
        } else if (levelDb < closeDb) {
            if (holdCounter_ > 0) --holdCounter_;
            else                  open_ = false;
        }

        const double target = open_ ? 1.0 : floorGain;
        const double coeff  = target > gain_ ? attackCoeff_ : releaseCoeff_;
        gain_ = coeff * gain_ + (1.0 - coeff) * target;

        for (core::ChannelIndex c = 0; c < channels; ++c)
            buffer.channel(c)[i] = static_cast<float>(static_cast<double>(buffer.channel(c)[i]) * gain_);
    }
}

// ----------------------------------------------------------------------- AGC

void Agc::prepare(core::SampleRate sr, core::ChannelIndex) {
    sr_ = sr > 0.0 ? sr : 48000.0;
    detector_.prepare(sr_);
    detector_.setMode(DetectorMode::Rms);
    setSettings(settings_);
    reset();
}

void Agc::reset() noexcept { detector_.reset(); gainDb_ = 0.0; }

void Agc::setSettings(const AgcSettings& s) noexcept {
    settings_ = s;
    detector_.setTimes(settings_.windowMs * 0.25, settings_.windowMs);
    attackCoeff_  = core::onePoleCoeff(settings_.attackMs, sr_);
    releaseCoeff_ = core::onePoleCoeff(settings_.releaseMs, sr_);
}

void Agc::process(AudioBufferView& buffer) noexcept {
    if (buffer.empty()) return;
    const auto channels = buffer.channels();

    for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
        double detect = 0.0;
        for (core::ChannelIndex c = 0; c < channels; ++c)
            detect = std::max(detect, std::fabs(static_cast<double>(buffer.channel(c)[i])));

        const double levelDb = core::gainToDb(detector_.process(detect));
        if (levelDb > settings_.gateDb) {
            const double desired = std::clamp(settings_.targetDb - levelDb,
                                              settings_.minGainDb, settings_.maxGainDb);
            const double coeff = desired < gainDb_ ? attackCoeff_ : releaseCoeff_;
            gainDb_ = coeff * gainDb_ + (1.0 - coeff) * desired;
        }
        const double gain = core::dbToGain(gainDb_);
        for (core::ChannelIndex c = 0; c < channels; ++c)
            buffer.channel(c)[i] = static_cast<float>(static_cast<double>(buffer.channel(c)[i]) * gain);
    }
}

// ------------------------------------------------------------------ DeEsser

void DeEsser::prepare(core::SampleRate sr, core::ChannelIndex channels) {
    sr_       = sr > 0.0 ? sr : 48000.0;
    channels_ = std::max<core::ChannelIndex>(channels, 1);
    bandFilter_.assign(channels_, Biquad{});
    detector_.prepare(sr_);
    detector_.setMode(DetectorMode::Peak);
    setSettings(settings_);
    reset();
}

void DeEsser::reset() noexcept {
    for (auto& f : bandFilter_) f.reset();
    detector_.reset();
    reductionDb_ = 0.0;
}

void DeEsser::setSettings(const DeEsserSettings& s) noexcept {
    settings_ = s;
    const auto band = BiquadDesign::make(FilterType::BandPass, settings_.frequencyHz,
                                         settings_.bandwidth, 0.0, sr_);
    for (auto& f : bandFilter_) f.setCoeffs(band);
    detector_.setTimes(1.0, 40.0);
}

void DeEsser::process(AudioBufferView& buffer) noexcept {
    if (buffer.empty()) return;
    const auto channels = std::min(buffer.channels(), channels_);
    double worst = 0.0;

    for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
        double bandSamples[8]{};
        double detect = 0.0;
        for (core::ChannelIndex c = 0; c < channels && c < 8; ++c) {
            bandSamples[c] = bandFilter_[c].processSample(static_cast<double>(buffer.channel(c)[i]));
            detect = std::max(detect, std::fabs(bandSamples[c]));
        }

        const double levelDb = core::gainToDb(detector_.process(detect));
        double reduceDb = 0.0;
        if (levelDb > settings_.thresholdDb) {
            const double over = levelDb - settings_.thresholdDb;
            reduceDb = std::max(settings_.rangeDb, -over * (1.0 - 1.0 / std::max(1.0, settings_.ratio)));
        }
        worst = std::min(worst, reduceDb);

        const double bandGain = core::dbToGain(reduceDb) - 1.0;  // delta applied to band only
        for (core::ChannelIndex c = 0; c < channels && c < 8; ++c) {
            const double out = settings_.listen
                ? bandSamples[c] * core::dbToGain(reduceDb)
                : static_cast<double>(buffer.channel(c)[i]) + bandSamples[c] * bandGain;
            buffer.channel(c)[i] = static_cast<float>(out);
        }
    }
    reductionDb_ = worst;
}

} // namespace cw::dsp
