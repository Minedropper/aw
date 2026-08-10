#include "cw/dsp/TruePeak.hpp"

#include <algorithm>
#include <cmath>

namespace cw::dsp {
namespace {

/// Zeroth-order modified Bessel function of the first kind (Kaiser window).
double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    for (int k = 1; k < 40; ++k) {
        term *= (x * 0.5) / k;
        const double contribution = term * term;
        sum += contribution;
        if (contribution < 1e-16 * sum) break;
    }
    return sum;
}

} // namespace

void TruePeakMeter::prepare(core::SampleRate sampleRate, core::ChannelIndex channels, int oversample) {
    // BS.1770-4 requires at least 4x for base rates up to 96 kHz; higher base
    // rates already resolve inter-sample peaks well enough with 2x.
    oversample_ = std::max(2, oversample);
    if (sampleRate > 96000.0) oversample_ = std::max(2, oversample_ / 2);

    channels_ = std::max<core::ChannelIndex>(channels, 1);
    designFilter(12);

    history_.assign(channels_, std::vector<double>(static_cast<std::size_t>(tapsPerPhase_), 0.0));
    writeIndex_.assign(channels_, 0);
    maxDbtp_ = -200.0;
}

void TruePeakMeter::designFilter(int tapsPerPhase) {
    tapsPerPhase_ = tapsPerPhase;
    const int totalTaps = tapsPerPhase_ * oversample_;
    const double beta   = 9.0;                 // ~ -80 dB stopband
    const double centre = (totalTaps - 1) / 2.0;
    const double i0beta = besselI0(beta);

    std::vector<double> proto(static_cast<std::size_t>(totalTaps));
    for (int n = 0; n < totalTaps; ++n) {
        const double t    = n - centre;
        const double x    = core::kPi * t / oversample_;
        const double sinc = (std::fabs(x) < 1e-12) ? 1.0 : std::sin(x) / x;
        const double r    = 2.0 * n / (totalTaps - 1) - 1.0;
        const double win  = besselI0(beta * std::sqrt(std::max(0.0, 1.0 - r * r))) / i0beta;
        proto[static_cast<std::size_t>(n)] = sinc * win;
    }

    // Normalise each polyphase branch to unity DC gain so a DC input of 1.0
    // interpolates to exactly 1.0 (otherwise true peak reads high on square waves).
    phases_.assign(static_cast<std::size_t>(oversample_), {});
    for (int p = 0; p < oversample_; ++p) {
        auto& phase = phases_[static_cast<std::size_t>(p)];
        phase.resize(static_cast<std::size_t>(tapsPerPhase_));
        double sum = 0.0;
        for (int k = 0; k < tapsPerPhase_; ++k) {
            const int idx = k * oversample_ + p;
            phase[static_cast<std::size_t>(k)] =
                idx < totalTaps ? proto[static_cast<std::size_t>(idx)] : 0.0;
            sum += phase[static_cast<std::size_t>(k)];
        }
        if (std::fabs(sum) > 1e-12)
            for (auto& c : phase) c /= sum;
    }
}

void TruePeakMeter::reset() noexcept {
    for (auto& h : history_) std::fill(h.begin(), h.end(), 0.0);
    std::fill(writeIndex_.begin(), writeIndex_.end(), 0);
}

double TruePeakMeter::process(const AudioBufferView& buffer) noexcept {
    if (buffer.empty() || phases_.empty()) return -200.0;
    const auto channels = std::min(buffer.channels(), channels_);
    const auto taps     = static_cast<std::size_t>(tapsPerPhase_);

    double blockPeak = 0.0;
    for (core::ChannelIndex c = 0; c < channels; ++c) {
        const Sample* in   = buffer.channel(c);
        auto&         hist = history_[c];
        auto&         wi   = writeIndex_[c];

        for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
            hist[wi] = static_cast<double>(in[i]);
            wi = (wi + 1) % taps;

            for (const auto& phase : phases_) {
                double acc = 0.0;
                std::size_t idx = wi;                 // oldest sample
                for (std::size_t k = 0; k < taps; ++k) {
                    acc += phase[taps - 1 - k] * hist[idx];
                    idx = (idx + 1) % taps;
                }
                blockPeak = std::max(blockPeak, std::fabs(acc));
            }
        }
    }
    const double dbtp = core::gainToDb(blockPeak);
    maxDbtp_ = std::max(maxDbtp_, dbtp);
    return dbtp;
}

} // namespace cw::dsp
