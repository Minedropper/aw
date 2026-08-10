// CarrierWave DSP - Linkwitz-Riley crossover network and multiband compressor
#pragma once

#include "cw/dsp/AudioBuffer.hpp"
#include "cw/dsp/Biquad.hpp"
#include "cw/dsp/Dynamics.hpp"

#include <array>
#include <vector>

namespace cw::dsp {

/// 4th-order Linkwitz-Riley crossover section (two cascaded Butterworth biquads).
/// Magnitude-complementary: the summed outputs are flat, with an all-pass phase
/// response that the higher bands compensate for.
class LinkwitzRileyCrossover {
public:
    void prepare(core::SampleRate sr, core::ChannelIndex channels) {
        sr_ = sr > 0.0 ? sr : 48000.0;
        lowA_.assign(channels, Biquad{});
        lowB_.assign(channels, Biquad{});
        highA_.assign(channels, Biquad{});
        highB_.assign(channels, Biquad{});
        setFrequency(freq_);
    }

    void setFrequency(double hz) {
        freq_ = hz;
        const auto lp = BiquadDesign::make(FilterType::LowPass,  freq_, 0.7071067811865476, 0.0, sr_);
        const auto hp = BiquadDesign::make(FilterType::HighPass, freq_, 0.7071067811865476, 0.0, sr_);
        for (auto& f : lowA_)  f.setCoeffs(lp);
        for (auto& f : lowB_)  f.setCoeffs(lp);
        for (auto& f : highA_) f.setCoeffs(hp);
        for (auto& f : highB_) f.setCoeffs(hp);
    }

    [[nodiscard]] double frequency() const noexcept { return freq_; }

    /// Filters in place with the magnitude-flat all-pass equivalent of this
    /// crossover (LP + HP of a 4th-order Linkwitz-Riley pair sums to all-pass).
    /// Bands that were split off earlier are run through the remaining
    /// crossovers with this call so that every band shares the same phase
    /// trajectory and the recombined output stays flat.
    void processAllpass(AudioBufferView& buffer) noexcept {
        const auto channels = std::min<std::size_t>(buffer.channels(), lowA_.size());
        for (std::size_t c = 0; c < channels; ++c) {
            Sample* p = buffer.channel(static_cast<core::ChannelIndex>(c));
            for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
                const double x  = static_cast<double>(p[i]);
                const double lo = lowB_[c].processSample(lowA_[c].processSample(x));
                const double hi = highB_[c].processSample(highA_[c].processSample(x));
                p[i] = static_cast<float>(lo + hi);
            }
        }
    }

    void reset() noexcept {
        for (auto& f : lowA_)  f.reset();
        for (auto& f : lowB_)  f.reset();
        for (auto& f : highA_) f.reset();
        for (auto& f : highB_) f.reset();
    }

    /// Splits `input` into `low` and `high`. All views must share geometry.
    void split(const AudioBufferView& input, AudioBufferView& low, AudioBufferView& high) noexcept {
        const auto channels = std::min({input.channels(), low.channels(), high.channels()});
        const auto frames   = std::min({input.frames(), low.frames(), high.frames()});
        for (core::ChannelIndex c = 0; c < channels; ++c) {
            const Sample* in = input.channel(c);
            Sample* lo = low.channel(c);
            Sample* hi = high.channel(c);
            for (core::FrameCount i = 0; i < frames; ++i) {
                const double x = static_cast<double>(in[i]);
                lo[i] = static_cast<float>(lowB_[c].processSample(lowA_[c].processSample(x)));
                hi[i] = static_cast<float>(highB_[c].processSample(highA_[c].processSample(x)));
            }
        }
    }

private:
    core::SampleRate    sr_{48000.0};
    double              freq_{1000.0};
    std::vector<Biquad> lowA_, lowB_, highA_, highB_;
};

struct MultibandBandSettings {
    CompressorSettings compressor{};
    double             outputGainDb = 0.0;
    bool               enabled      = true;
    bool               solo         = false;
    bool               mute         = false;
};

/// Broadcast multiband compressor.
///
/// Up to five bands split by cascaded Linkwitz-Riley crossovers. Each band has an
/// independent compressor and output trim; band phase is realigned by running the
/// already-split lower bands through the remaining crossovers as all-pass pairs,
/// which is what keeps the recombined signal flat.
class MultibandCompressor {
public:
    static constexpr std::size_t kMaxBands = 5;

    void prepare(core::SampleRate sr, core::ChannelIndex channels, core::FrameCount maxFrames);
    void reset() noexcept;

    void setBandCount(std::size_t count);
    [[nodiscard]] std::size_t bandCount() const noexcept { return bandCount_; }

    void setCrossoverFrequency(std::size_t index, double hz);
    [[nodiscard]] double crossoverFrequency(std::size_t index) const noexcept;

    void setBandSettings(std::size_t index, const MultibandBandSettings& s);
    [[nodiscard]] const MultibandBandSettings& bandSettings(std::size_t index) const noexcept {
        return bandSettings_[index];
    }

    void process(AudioBufferView& buffer) noexcept;

    [[nodiscard]] double bandGainReductionDb(std::size_t index) const noexcept {
        return index < kMaxBands ? compressors_[index].gainReductionDb() : 0.0;
    }

private:
    core::SampleRate   sr_{48000.0};
    core::ChannelIndex channels_{2};
    std::size_t        bandCount_{4};

    std::array<LinkwitzRileyCrossover, kMaxBands - 1> crossovers_{};
    // compensators_[band][crossover]: dedicated filter state so that an already
    // extracted band can be run through the later crossovers as an all-pass.
    std::array<std::array<LinkwitzRileyCrossover, kMaxBands - 1>, kMaxBands - 1> compensators_{};
    std::array<Compressor, kMaxBands>                 compressors_{};
    std::array<MultibandBandSettings, kMaxBands>      bandSettings_{};

    std::array<AudioBuffer, kMaxBands> bandBuffers_{};
    AudioBuffer                        residual_;
    AudioBuffer                        scratch_;
};

} // namespace cw::dsp
