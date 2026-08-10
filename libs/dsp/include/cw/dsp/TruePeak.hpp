// CarrierWave DSP - Inter-sample (true) peak metering, BS.1770-4 Annex 2
#pragma once

#include "cw/dsp/AudioBuffer.hpp"

#include <vector>

namespace cw::dsp {

/// 4x polyphase oversampling true-peak detector.
///
/// The interpolation filter is a Kaiser-windowed sinc, designed at prepare()
/// time for the configured oversampling factor. Attenuation and transition
/// width follow the BS.1770-4 Annex 2 requirements (>= 4x for fs <= 96 kHz).
class TruePeakMeter {
public:
    void prepare(core::SampleRate sampleRate, core::ChannelIndex channels, int oversample = 4);
    void reset() noexcept;

    /// Returns the highest true peak in this block, in dBTP.
    double process(const AudioBufferView& buffer) noexcept;

    [[nodiscard]] double maxDbtp() const noexcept { return maxDbtp_; }
    void   resetMax() noexcept { maxDbtp_ = -200.0; }

    [[nodiscard]] int oversampleFactor() const noexcept { return oversample_; }

private:
    void designFilter(int tapsPerPhase);

    int                              oversample_{4};
    int                              tapsPerPhase_{12};
    std::vector<std::vector<double>> phases_;    // [phase][tap]
    std::vector<std::vector<double>> history_;   // [channel][tap] circular
    std::vector<std::size_t>         writeIndex_;
    core::ChannelIndex               channels_{2};
    double                           maxDbtp_{-200.0};
};

} // namespace cw::dsp
