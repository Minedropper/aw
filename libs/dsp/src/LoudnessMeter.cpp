#include "cw/dsp/LoudnessMeter.hpp"
#include "cw/dsp/TruePeak.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace cw::dsp {
namespace {

// BS.1770-4 channel weights: L/R/C = 1.0, Ls/Rs = 1.41 (+1.5 dB), LFE excluded.
double weightForChannel(core::ChannelIndex index, core::ChannelIndex total) {
    if (total <= 2) return 1.0;
    switch (index) {
    case 0: case 1: case 2: return 1.0;  // L, R, C
    case 3:                 return 0.0;  // LFE - excluded from loudness
    default:                return 1.41; // surrounds
    }
}

} // namespace

void LoudnessMeter::prepare(core::SampleRate sampleRate, core::ChannelIndex channels) {
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    channels_   = std::max<core::ChannelIndex>(channels, 1);

    shelf_.assign(channels_, Biquad{});
    highpass_.assign(channels_, Biquad{});
    const auto shelfCoeffs = BiquadDesign::kWeightingShelf(sampleRate_);
    const auto hpCoeffs    = BiquadDesign::kWeightingHighPass(sampleRate_);
    for (core::ChannelIndex c = 0; c < channels_; ++c) {
        shelf_[c].setCoeffs(shelfCoeffs);
        highpass_[c].setCoeffs(hpCoeffs);
    }

    channelWeights_.resize(channels_);
    for (core::ChannelIndex c = 0; c < channels_; ++c)
        channelWeights_[c] = weightForChannel(c, channels_);

    // 100 ms sub-block granularity gives us 400 ms blocks at 75 % overlap.
    subBlockFrames_      = static_cast<std::size_t>(std::llround(sampleRate_ * 0.1));
    shortTermStepFrames_ = static_cast<std::size_t>(std::llround(sampleRate_ * 1.0));

    histogram_.assign(kHistogramBins, 0u);
    shortTermHistogram_.assign(kHistogramBins, 0u);
    subBlockSum_.assign(channels_, 0.0);
    reset();
}

void LoudnessMeter::reset() {
    for (auto& f : shelf_)    f.reset();
    for (auto& f : highpass_) f.reset();
    std::fill(subBlockSum_.begin(), subBlockSum_.end(), 0.0);
    subBlockFill_ = 0;
    subBlockEnergy_.clear();
    shortTermStepFill_ = 0;
    momentary_  = -70.0;
    shortTerm_  = -70.0;
    truePeak_   = -200.0;
    samplePeak_ = -200.0;
    resetIntegration();
}

void LoudnessMeter::resetIntegration() noexcept {
    std::fill(histogram_.begin(), histogram_.end(), 0u);
    std::fill(shortTermHistogram_.begin(), shortTermHistogram_.end(), 0u);
    gatingBlockCount_ = 0;
}

double LoudnessMeter::energyToLufs(double energy) noexcept {
    return energy > 1e-15 ? (-0.691 + 10.0 * std::log10(energy)) : -200.0;
}

void LoudnessMeter::pushBlockEnergy(double subBlockMeanSquare) noexcept {
    subBlockEnergy_.push_back(subBlockMeanSquare);
    if (subBlockEnergy_.size() > 30) subBlockEnergy_.pop_front();

    // Momentary: mean of the last 4 sub-blocks (400 ms).
    if (subBlockEnergy_.size() >= 4) {
        double sum = 0.0;
        for (std::size_t i = subBlockEnergy_.size() - 4; i < subBlockEnergy_.size(); ++i)
            sum += subBlockEnergy_[i];
        const double energy = sum / 4.0;
        momentary_ = energyToLufs(energy);

        // Gating block for the integrated measurement (BS.1770-4 clause 6.2.2).
        if (momentary_ > -70.0) {
            const int bin = static_cast<int>((momentary_ - kHistogramFloor) / kBinWidth);
            if (bin >= 0 && bin < kHistogramBins) {
                ++histogram_[static_cast<std::size_t>(bin)];
                ++gatingBlockCount_;
            }
        }
    }

    // Short term: mean of the last 30 sub-blocks (3 s).
    if (subBlockEnergy_.size() >= 30) {
        const double sum = std::accumulate(subBlockEnergy_.begin(), subBlockEnergy_.end(), 0.0);
        shortTerm_ = energyToLufs(sum / 30.0);

        // LRA sampling: one short-term reading per second (EBU Tech 3342).
        if (++shortTermStepFill_ >= 10) {
            shortTermStepFill_ = 0;
            if (shortTerm_ > -70.0) {
                const int bin = static_cast<int>((shortTerm_ - kHistogramFloor) / kBinWidth);
                if (bin >= 0 && bin < kHistogramBins)
                    ++shortTermHistogram_[static_cast<std::size_t>(bin)];
            }
        }
    }
}

void LoudnessMeter::process(const AudioBufferView& buffer) noexcept {
    if (buffer.empty() || subBlockFrames_ == 0) return;
    const auto channels = std::min(buffer.channels(), channels_);
    const auto frames   = buffer.frames();

    core::FrameCount offset = 0;
    while (offset < frames) {
        const auto chunk = static_cast<core::FrameCount>(
            std::min<std::size_t>(frames - offset, subBlockFrames_ - subBlockFill_));

        for (core::ChannelIndex c = 0; c < channels; ++c) {
            if (channelWeights_[c] <= 0.0) continue;
            const Sample* in = buffer.channel(c) + offset;
            double sum = 0.0;
            for (core::FrameCount i = 0; i < chunk; ++i) {
                const double x = static_cast<double>(in[i]);
                samplePeak_ = std::max(samplePeak_, core::gainToDb(std::fabs(x)));
                const double y = highpass_[c].processSample(shelf_[c].processSample(x));
                sum += y * y;
            }
            subBlockSum_[c] += sum;
        }

        subBlockFill_ += chunk;
        offset        += chunk;

        if (subBlockFill_ >= subBlockFrames_) {
            double weighted = 0.0;
            for (core::ChannelIndex c = 0; c < channels; ++c)
                weighted += channelWeights_[c] * (subBlockSum_[c] / static_cast<double>(subBlockFrames_));
            pushBlockEnergy(weighted);
            std::fill(subBlockSum_.begin(), subBlockSum_.end(), 0.0);
            subBlockFill_ = 0;
        }
    }
}

LoudnessSnapshot LoudnessMeter::snapshot() const noexcept {
    LoudnessSnapshot s;
    s.momentaryLufs  = momentary_;
    s.shortTermLufs  = shortTerm_;
    s.truePeakDbtp   = truePeak_;
    s.samplePeakDbfs = samplePeak_;

    // --- Integrated loudness: two-pass gating over the histogram -------------
    auto ungatedMean = [](const std::vector<std::uint32_t>& hist, double thresholdLufs) {
        double        energySum = 0.0;
        std::uint64_t count     = 0;
        for (int bin = 0; bin < kHistogramBins; ++bin) {
            if (hist[static_cast<std::size_t>(bin)] == 0) continue;
            const double lufs = kHistogramFloor + (bin + 0.5) * kBinWidth;
            if (lufs <= thresholdLufs) continue;
            const double energy = std::pow(10.0, (lufs + 0.691) / 10.0);
            energySum += energy * hist[static_cast<std::size_t>(bin)];
            count     += hist[static_cast<std::size_t>(bin)];
        }
        return count > 0 ? energySum / static_cast<double>(count) : 0.0;
    };

    if (gatingBlockCount_ > 0) {
        const double absoluteGated = ungatedMean(histogram_, -70.0);
        if (absoluteGated > 0.0) {
            const double relativeThreshold = energyToLufs(absoluteGated) - 10.0;
            const double gated             = ungatedMean(histogram_, relativeThreshold);
            if (gated > 0.0) {
                s.integratedLufs  = energyToLufs(gated);
                s.integratedValid = true;
            }
        }
    }

    // --- Loudness range: 10th..95th percentile of gated short-term blocks ----
    std::uint64_t stTotal = 0;
    for (auto v : shortTermHistogram_) stTotal += v;
    if (stTotal >= 10) {
        double        energySum = 0.0;
        std::uint64_t count     = 0;
        for (int bin = 0; bin < kHistogramBins; ++bin) {
            const auto n = shortTermHistogram_[static_cast<std::size_t>(bin)];
            if (n == 0) continue;
            const double lufs = kHistogramFloor + (bin + 0.5) * kBinWidth;
            if (lufs <= -70.0) continue;
            energySum += std::pow(10.0, (lufs + 0.691) / 10.0) * n;
            count     += n;
        }
        if (count > 0) {
            const double relative = energyToLufs(energySum / static_cast<double>(count)) - 20.0;
            std::uint64_t gatedCount = 0;
            for (int bin = 0; bin < kHistogramBins; ++bin) {
                const double lufs = kHistogramFloor + (bin + 0.5) * kBinWidth;
                if (lufs > relative) gatedCount += shortTermHistogram_[static_cast<std::size_t>(bin)];
            }
            if (gatedCount > 0) {
                const auto lowTarget  = static_cast<std::uint64_t>(std::llround(0.10 * static_cast<double>(gatedCount)));
                const auto highTarget = static_cast<std::uint64_t>(std::llround(0.95 * static_cast<double>(gatedCount)));
                std::uint64_t running = 0;
                double low = 0.0, high = 0.0;
                bool   haveLow = false;
                for (int bin = 0; bin < kHistogramBins; ++bin) {
                    const double lufs = kHistogramFloor + (bin + 0.5) * kBinWidth;
                    if (lufs <= relative) continue;
                    running += shortTermHistogram_[static_cast<std::size_t>(bin)];
                    if (!haveLow && running >= lowTarget) { low = lufs; haveLow = true; }
                    if (running >= highTarget) { high = lufs; break; }
                }
                s.loudnessRangeLu = std::max(0.0, high - low);
            }
        }
    }
    return s;
}

} // namespace cw::dsp
