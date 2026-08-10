#include "cw/dsp/Stereo.hpp"

#include <algorithm>
#include <cmath>

namespace cw::dsp {

// ------------------------------------------------------------ StereoEnhancer

void StereoEnhancer::prepare(core::SampleRate sr, core::ChannelIndex) {
    sr_        = sr > 0.0 ? sr : 48000.0;
    smoothing_ = core::onePoleCoeff(50.0, sr_);
    setSettings(settings_);
    reset();
}

void StereoEnhancer::reset() noexcept {
    bassLpL_.reset(); bassLpR_.reset(); bassHpL_.reset(); bassHpR_.reset();
    std::fill(haasDelay_.begin(), haasDelay_.end(), 0.0f);
    haasWrite_ = 0;
    sumLR_ = sumLL_ = sumRR_ = 0.0;
    correlation_  = 1.0;
    appliedWidth_ = 1.0;
}

void StereoEnhancer::setSettings(const StereoEnhancerSettings& s) {
    settings_ = s;
    if (settings_.bassMonoHz > 0.0) {
        const auto lp = BiquadDesign::make(FilterType::LowPass,  settings_.bassMonoHz, 0.7071, 0.0, sr_);
        const auto hp = BiquadDesign::make(FilterType::HighPass, settings_.bassMonoHz, 0.7071, 0.0, sr_);
        bassLpL_.setCoeffs(lp); bassLpR_.setCoeffs(lp);
        bassHpL_.setCoeffs(hp); bassHpR_.setCoeffs(hp);
    }
    haasSamples_ = static_cast<std::size_t>(std::max(0.0, settings_.haasDelayMs) * 0.001 * sr_);
    haasDelay_.assign(std::max<std::size_t>(haasSamples_ + 1, 2), 0.0f);
    haasWrite_ = 0;
}

void StereoEnhancer::process(AudioBufferView& buffer) noexcept {
    if (buffer.channels() < 2 || buffer.empty()) return;

    Sample* left  = buffer.channel(0);
    Sample* right = buffer.channel(1);

    const double targetWidth = std::clamp(settings_.widthPercent, 0.0, 400.0) / 100.0;

    for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
        double l = static_cast<double>(left[i]);
        double r = static_cast<double>(right[i]);

        // Running correlation with a ~50 ms memory.
        sumLR_ = smoothing_ * sumLR_ + (1.0 - smoothing_) * (l * r);
        sumLL_ = smoothing_ * sumLL_ + (1.0 - smoothing_) * (l * l);
        sumRR_ = smoothing_ * sumRR_ + (1.0 - smoothing_) * (r * r);
        const double denom = std::sqrt(sumLL_ * sumRR_);
        if (denom > 1e-12) correlation_ = std::clamp(sumLR_ / denom, -1.0, 1.0);

        // Mono-compatibility guard: as correlation drops towards the floor, the
        // applied width is pulled back to unity so the mono sum stays intact.
        double width = targetWidth;
        if (settings_.monoCompatible && correlation_ < settings_.correlationFloor + 0.4) {
            const double span   = 0.4;
            const double excess = std::clamp((settings_.correlationFloor + span - correlation_) / span, 0.0, 1.0);
            width = 1.0 + (targetWidth - 1.0) * (1.0 - excess);
        }
        appliedWidth_ += (width - appliedWidth_) * 0.001;

        double bassL = 0.0, bassR = 0.0;
        if (settings_.bassMonoHz > 0.0) {
            bassL = bassLpL_.processSample(l);
            bassR = bassLpR_.processSample(r);
            l = bassHpL_.processSample(l);
            r = bassHpR_.processSample(r);
        }

        double mid  = 0.5 * (l + r);
        double side = 0.5 * (l - r) * appliedWidth_;

        if (haasSamples_ > 0) {
            const std::size_t readPos = (haasWrite_ + haasDelay_.size() - haasSamples_) % haasDelay_.size();
            const double delayed = static_cast<double>(haasDelay_[readPos]);
            haasDelay_[haasWrite_] = static_cast<float>(side);
            haasWrite_ = (haasWrite_ + 1) % haasDelay_.size();
            side = 0.6 * side + 0.4 * delayed;
        }

        const double bassMono = 0.5 * (bassL + bassR);
        left[i]  = static_cast<float>(mid + side + bassMono);
        right[i] = static_cast<float>(mid - side + bassMono);
    }
}

// -------------------------------------------------------------- PhaseRotator

void PhaseRotator::prepare(core::SampleRate sr, core::ChannelIndex channels) {
    sr_ = sr > 0.0 ? sr : 48000.0;
    sections_.assign(static_cast<std::size_t>(std::max(1, stages_)),
                     std::vector<Biquad>(std::max<core::ChannelIndex>(channels, 1)));
    setFrequency(freq_);
}

void PhaseRotator::reset() noexcept {
    for (auto& stage : sections_) for (auto& f : stage) f.reset();
    asymmetry_ = 1.0;
}

void PhaseRotator::setStages(int stages) noexcept {
    stages_ = std::clamp(stages, 1, 8);
    if (!sections_.empty()) {
        const auto channels = sections_.front().size();
        sections_.assign(static_cast<std::size_t>(stages_), std::vector<Biquad>(channels));
        setFrequency(freq_);
    }
}

void PhaseRotator::setFrequency(double hz) {
    freq_ = std::clamp(hz, 20.0, 2000.0);
    const auto coeffs = BiquadDesign::make(FilterType::AllPass, freq_, 0.7071, 0.0, sr_);
    for (auto& stage : sections_) for (auto& f : stage) f.setCoeffs(coeffs);
}

void PhaseRotator::process(AudioBufferView& buffer) noexcept {
    if (!enabled_ || buffer.empty() || sections_.empty()) return;
    const auto channels = std::min<std::size_t>(buffer.channels(), sections_.front().size());

    double positivePeak = 1e-9, negativePeak = 1e-9;
    for (std::size_t c = 0; c < channels; ++c) {
        Sample* p = buffer.channel(static_cast<core::ChannelIndex>(c));
        for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
            double x = static_cast<double>(p[i]);
            for (auto& stage : sections_) x = stage[c].processSample(x);
            p[i] = static_cast<float>(x);
            positivePeak = std::max(positivePeak,  x);
            negativePeak = std::max(negativePeak, -x);
        }
    }
    asymmetry_ = positivePeak / negativePeak;
}

// ------------------------------------------------------------------- Exciter

void Exciter::prepare(core::SampleRate sr, core::ChannelIndex channels) {
    sr_ = sr > 0.0 ? sr : 48000.0;
    highpass_.assign(std::max<core::ChannelIndex>(channels, 1), Biquad{});
    postShelf_.assign(std::max<core::ChannelIndex>(channels, 1), Biquad{});
    setSettings(settings_);
}

void Exciter::reset() noexcept {
    for (auto& f : highpass_)  f.reset();
    for (auto& f : postShelf_) f.reset();
}

void Exciter::setSettings(const ExciterSettings& s) {
    settings_ = s;
    const auto hp = BiquadDesign::make(FilterType::HighPass, settings_.crossoverHz, 0.7071, 0.0, sr_);
    for (auto& f : highpass_) f.setCoeffs(hp);
    // Gentle tilt on the generated harmonics keeps them from sounding brittle.
    const auto shelf = BiquadDesign::make(FilterType::HighShelf, 11000.0, 0.7071, -2.0, sr_);
    for (auto& f : postShelf_) f.setCoeffs(shelf);
}

void Exciter::process(AudioBufferView& buffer) noexcept {
    if (buffer.empty() || settings_.amount <= 0.0) return;
    const auto   channels = std::min<std::size_t>(buffer.channels(), highpass_.size());
    const double drive    = core::dbToGain(settings_.driveDb);
    const double amount   = std::clamp(settings_.amount, 0.0, 1.0);

    for (std::size_t c = 0; c < channels; ++c) {
        Sample* p = buffer.channel(static_cast<core::ChannelIndex>(c));
        for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
            const double x    = static_cast<double>(p[i]);
            const double band = highpass_[c].processSample(x) * drive;
            const double harm = settings_.evenHarmonics
                ? (band * band * (band < 0.0 ? -1.0 : 1.0))   // 2nd order, sign preserved
                : std::tanh(band * 2.0) - band * 0.5;         // odd-order residue
            const double shaped = postShelf_[c].processSample(harm);
            p[i] = static_cast<float>(x + shaped * amount);
        }
    }
}

} // namespace cw::dsp
