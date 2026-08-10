// CarrierWave DSP - ITU-R BS.1770-4 / EBU R128 loudness metering
#pragma once

#include "cw/dsp/AudioBuffer.hpp"
#include "cw/dsp/Biquad.hpp"

#include <deque>
#include <vector>

namespace cw::dsp {

/// Loudness readings in LUFS (absolute) and LU (relative to target).
struct LoudnessSnapshot {
    double momentaryLufs   = -70.0;  ///< 400 ms window
    double shortTermLufs   = -70.0;  ///< 3 s window
    double integratedLufs  = -70.0;  ///< gated, programme-wide
    double loudnessRangeLu = 0.0;    ///< EBU Tech 3342
    double truePeakDbtp    = -200.0; ///< highest inter-sample peak seen
    double samplePeakDbfs  = -200.0;
    bool   integratedValid = false;
};

/// Full BS.1770-4 implementation: K-weighting, 400 ms blocks with 75 % overlap,
/// absolute (-70 LUFS) and relative (-10 LU) gating, plus EBU Tech 3342 LRA.
///
/// Designed for continuous 24/7 operation: the integrated histogram is bounded
/// (0.1 LU bins over a 200 LU span) so memory never grows with airtime.
class LoudnessMeter {
public:
    LoudnessMeter() = default;

    void prepare(core::SampleRate sampleRate, core::ChannelIndex channels);
    void reset();

    /// Feed a block of audio. Safe to call from the audio thread (no allocation
    /// after prepare(); the histogram is a fixed-size array).
    void process(const AudioBufferView& buffer) noexcept;

    [[nodiscard]] LoudnessSnapshot snapshot() const noexcept;

    /// Restart only the integrated/LRA accumulation (e.g. at a new programme).
    void resetIntegration() noexcept;

    [[nodiscard]] core::SampleRate sampleRate() const noexcept { return sampleRate_; }

private:
    void   pushBlockEnergy(double meanSquare) noexcept;
    static double energyToLufs(double energy) noexcept;

    static constexpr int    kHistogramBins  = 2000;   // 0.1 LU resolution
    static constexpr double kHistogramFloor = -120.0; // LUFS
    static constexpr double kBinWidth       = 0.1;

    core::SampleRate sampleRate_{48000.0};
    core::ChannelIndex channels_{2};

    std::vector<Biquad> shelf_, highpass_;
    std::vector<double> channelWeights_;

    // 100 ms sub-blocks; momentary = 4 sub-blocks, short-term = 30 sub-blocks.
    std::size_t         subBlockFrames_{4800};
    std::size_t         subBlockFill_{0};
    std::vector<double> subBlockSum_;              // per-channel weighted sum of squares
    std::deque<double>  subBlockEnergy_;           // last 30 sub-block energies

    std::vector<std::uint32_t> histogram_;         // 400 ms gating blocks
    std::vector<std::uint32_t> shortTermHistogram_;// 3 s blocks for LRA
    std::uint64_t              gatingBlockCount_{0};

    std::size_t shortTermStepFrames_{0};
    std::size_t shortTermStepFill_{0};

    double momentary_{-70.0};
    double shortTerm_{-70.0};
    double truePeak_{-200.0};
    double samplePeak_{-200.0};

    friend class LoudnessNormalizer;
};

/// Automatic loudness matching: measures a source and reports the static gain
/// needed to land on a target (EBU R128 -23 LUFS, streaming -16/-14 LUFS, etc.).
class LoudnessNormalizer {
public:
    explicit LoudnessNormalizer(double targetLufs = -16.0) : target_(targetLufs) {}

    void   setTarget(double lufs) noexcept { target_ = lufs; }
    [[nodiscard]] double target() const noexcept { return target_; }

    /// Gain in dB to apply so that `measuredLufs` becomes `target()`,
    /// clamped so that the resulting true peak stays under `ceilingDbtp`.
    [[nodiscard]] double gainDbFor(double measuredLufs, double measuredTruePeakDbtp,
                                   double ceilingDbtp = -1.0) const noexcept {
        if (measuredLufs <= -70.0) return 0.0;
        double gain = target_ - measuredLufs;
        if (measuredTruePeakDbtp > -200.0) {
            const double headroom = ceilingDbtp - measuredTruePeakDbtp;
            gain = std::min(gain, headroom);
        }
        return std::clamp(gain, -24.0, 24.0);
    }

private:
    double target_;
};

} // namespace cw::dsp
