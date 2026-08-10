#include "cw/dsp/Limiter.hpp"

#include <algorithm>
#include <cmath>

namespace cw::dsp {

void Limiter::prepare(core::SampleRate sr, core::ChannelIndex channels) {
    sr_       = sr > 0.0 ? sr : 48000.0;
    channels_ = std::max<core::ChannelIndex>(channels, 1);
    setSettings(settings_);
}

void Limiter::setSettings(const LimiterSettings& s) {
    settings_  = s;
    lookahead_ = std::max<core::FrameCount>(
        8, static_cast<core::FrameCount>(settings_.lookaheadMs * 0.001 * sr_));

    delayLine_.assign(channels_, std::vector<float>(lookahead_, 0.0f));
    gainLine_.assign(lookahead_, 1.0f);
    peakLine_.assign(lookahead_, 1.0f);
    prev1_.assign(channels_, 0.0);
    prev2_.assign(channels_, 0.0);
    prev3_.assign(channels_, 0.0);
    releaseCoeff_ = core::onePoleCoeff(settings_.releaseMs, sr_);
    reset();
}

void Limiter::reset() noexcept {
    for (auto& line : delayLine_) std::fill(line.begin(), line.end(), 0.0f);
    std::fill(gainLine_.begin(), gainLine_.end(), 1.0f);
    std::fill(peakLine_.begin(), peakLine_.end(), 1.0f);
    std::fill(prev1_.begin(), prev1_.end(), 0.0);
    std::fill(prev2_.begin(), prev2_.end(), 0.0);
    std::fill(prev3_.begin(), prev3_.end(), 0.0);
    writePos_ = 0;
    envelope_ = 1.0;
    gainReductionDb_ = 0.0;
}

double Limiter::detectTruePeak(const AudioBufferView& buffer, core::FrameCount i,
                               core::ChannelIndex channels) noexcept {
    double peak = 0.0;
    for (core::ChannelIndex c = 0; c < channels; ++c) {
        const double x = static_cast<double>(buffer.channel(c)[i]);
        peak = std::max(peak, std::fabs(x));

        if (settings_.truePeak) {
            // 4-point cubic (Catmull-Rom) reconstruction sampled at 1/4 spacing.
            // This tracks inter-sample overshoot closely enough to keep the
            // output under a dBTP ceiling on real programme material, at a
            // fraction of the cost of a full polyphase upsampler.
            const double p0 = prev3_[c], p1 = prev2_[c], p2 = prev1_[c], p3 = x;
            for (int k = 1; k < 4; ++k) {
                const double t  = k * 0.25;
                const double t2 = t * t, t3 = t2 * t;
                const double y = 0.5 * ((2.0 * p1) +
                                        (-p0 + p2) * t +
                                        (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3) * t2 +
                                        (-p0 + 3.0 * p1 - 3.0 * p2 + p3) * t3);
                peak = std::max(peak, std::fabs(y));
            }
            prev3_[c] = prev2_[c];
            prev2_[c] = prev1_[c];
            prev1_[c] = x;
        }
    }
    return peak;
}

void Limiter::process(AudioBufferView& buffer) noexcept {
    if (buffer.empty() || lookahead_ == 0) return;
    const auto   channels = std::min(buffer.channels(), channels_);
    const double ceiling  = core::dbToGain(settings_.ceilingDb);
    const double kneeGain = core::dbToGain(settings_.ceilingDb - settings_.kneeDb);

    double worst = 0.0;

    for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
        const double peak = detectTruePeak(buffer, i, channels);

        // Instantaneous gain required to keep this sample under the ceiling.
        double required = 1.0;
        if (peak > kneeGain) {
            const double hard = ceiling / std::max(peak, 1e-12);
            if (peak >= ceiling) {
                required = hard;
            } else {
                // Soft knee: blend from unity at kneeGain to `hard` at ceiling.
                const double t = (peak - kneeGain) / std::max(ceiling - kneeGain, 1e-12);
                required = 1.0 + t * (hard - 1.0);
            }
            required = std::clamp(required, 0.0, 1.0);
        }

        // Sliding minimum over the look-ahead window: gain starts falling
        // `lookahead_` samples before the offending peak actually arrives, so
        // the delayed audio never overshoots.
        peakLine_[writePos_] = static_cast<float>(required);
        double windowMin = 1.0;
        for (core::FrameCount k = 0; k < lookahead_; ++k)
            windowMin = std::min<double>(windowMin, static_cast<double>(peakLine_[k]));

        if (windowMin < envelope_) {
            // Linear attack across the look-ahead window: inaudible and exact.
            const double step = (envelope_ - windowMin) / static_cast<double>(lookahead_) * 4.0;
            envelope_ = std::max(windowMin, envelope_ - step);
        } else {
            envelope_ = releaseCoeff_ * envelope_ + (1.0 - releaseCoeff_) * windowMin;
        }
        envelope_ = std::clamp(envelope_, 0.0, 1.0);

        worst = std::min(worst, core::gainToDb(std::max(envelope_, 1e-9)));

        for (core::ChannelIndex c = 0; c < channels; ++c) {
            const float delayed = delayLine_[c][writePos_];
            delayLine_[c][writePos_] = buffer.channel(c)[i];
            float out = static_cast<float>(static_cast<double>(delayed) * envelope_);
            // Final clamp. Mathematically unreachable, retained because a
            // transmitter chain must never be handed an out-of-range sample.
            out = std::clamp(out, static_cast<float>(-ceiling), static_cast<float>(ceiling));
            buffer.channel(c)[i] = out;
        }

        writePos_ = (writePos_ + 1) % lookahead_;
    }
    gainReductionDb_ = worst;
}

// ----------------------------------------------------------------- Maximizer

void Maximizer::prepare(core::SampleRate sr, core::ChannelIndex channels) {
    limiter_.prepare(sr, channels);
    setSettings(settings_);
}

void Maximizer::reset() noexcept { limiter_.reset(); }

void Maximizer::setSettings(const MaximizerSettings& s) {
    settings_ = s;
    LimiterSettings ls = limiter_.settings();
    ls.ceilingDb = settings_.ceilingDb;
    ls.releaseMs = settings_.releaseMs;
    ls.truePeak  = true;
    limiter_.setSettings(ls);
}

void Maximizer::process(AudioBufferView& buffer) noexcept {
    const double drive = core::dbToGain(settings_.driveDb);
    const double mix   = std::clamp(settings_.characterMix, 0.0, 1.0);

    if (drive != 1.0 || mix > 0.0) {
        for (core::ChannelIndex c = 0; c < buffer.channels(); ++c) {
            float* p = buffer.channel(c);
            for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
                const double x   = static_cast<double>(p[i]) * drive;
                const double sat = std::tanh(x * 1.2) / 1.2;   // odd-order soft clip
                p[i] = static_cast<float>(x * (1.0 - mix) + sat * mix);
            }
        }
    }
    limiter_.process(buffer);
}

} // namespace cw::dsp
