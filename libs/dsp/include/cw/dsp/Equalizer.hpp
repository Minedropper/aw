// CarrierWave DSP - Parametric and dynamic equalisation
#pragma once

#include "cw/dsp/AudioBuffer.hpp"
#include "cw/dsp/Biquad.hpp"
#include "cw/dsp/Dynamics.hpp"

#include <array>
#include <vector>

namespace cw::dsp {

struct EqBand {
    FilterType type    = FilterType::Peaking;
    double     freqHz  = 1000.0;
    double     q       = 1.0;
    double     gainDb  = 0.0;
    bool       enabled = false;
};

/// Multi-band parametric equaliser. Coefficients are recomputed only when a band
/// actually changes, so automation moves are cheap and the audio thread never
/// performs transcendental maths per sample.
class ParametricEq {
public:
    static constexpr std::size_t kMaxBands = 12;

    void prepare(core::SampleRate sr, core::ChannelIndex channels) {
        sr_       = sr > 0.0 ? sr : 48000.0;
        channels_ = std::max<core::ChannelIndex>(channels, 1);
        filters_.assign(kMaxBands, std::vector<Biquad>(channels_));
        rebuildAll();
    }

    void reset() noexcept {
        for (auto& band : filters_)
            for (auto& f : band) f.reset();
    }

    void setBand(std::size_t index, const EqBand& band) {
        if (index >= kMaxBands) return;
        bands_[index] = band;
        rebuild(index);
    }

    [[nodiscard]] const EqBand& band(std::size_t index) const noexcept { return bands_[index]; }
    [[nodiscard]] std::size_t   bandCount() const noexcept { return kMaxBands; }

    void setBypassed(bool bypass) noexcept { bypassed_ = bypass; }
    [[nodiscard]] bool bypassed() const noexcept { return bypassed_; }

    void process(AudioBufferView& buffer) noexcept {
        if (bypassed_ || buffer.empty()) return;
        const auto channels = std::min(buffer.channels(), channels_);
        for (std::size_t b = 0; b < kMaxBands; ++b) {
            if (!bands_[b].enabled) continue;
            for (core::ChannelIndex c = 0; c < channels; ++c)
                filters_[b][c].process(buffer.channel(c), buffer.frames());
        }
    }

    /// Combined magnitude response in dB - used by the UI curve renderer.
    [[nodiscard]] double magnitudeDbAt(double freqHz) const noexcept {
        double magnitude = 1.0;
        for (std::size_t b = 0; b < kMaxBands; ++b) {
            if (!bands_[b].enabled) continue;
            magnitude *= filters_[b][0].coeffs().magnitudeAt(freqHz, sr_);
        }
        return core::gainToDb(magnitude);
    }

private:
    void rebuild(std::size_t index) {
        const auto& b = bands_[index];
        const auto  c = BiquadDesign::make(b.type, b.freqHz, b.q, b.gainDb, sr_);
        for (auto& f : filters_[index]) f.setCoeffs(c);
    }

    void rebuildAll() {
        for (std::size_t i = 0; i < kMaxBands; ++i) rebuild(i);
    }

    std::array<EqBand, kMaxBands>   bands_{};
    std::vector<std::vector<Biquad>> filters_;
    core::SampleRate                sr_{48000.0};
    core::ChannelIndex              channels_{2};
    bool                            bypassed_{false};
};

struct DynamicEqBand {
    double freqHz      = 3000.0;
    double q           = 1.4;
    double thresholdDb = -24.0;
    double ratio       = 3.0;
    double rangeDb     = -9.0;   ///< negative cuts, positive boosts
    double attackMs    = 15.0;
    double releaseMs   = 180.0;
    bool   enabled     = false;
    bool   above       = true;   ///< act when the band exceeds threshold
};

/// Dynamic equaliser: each band measures its own energy through a band-pass
/// detector and drives a peaking filter whose gain follows the detector.
/// This is what tames resonant vocals or boomy phone-ins without static cuts.
class DynamicEq {
public:
    static constexpr std::size_t kMaxBands = 6;

    void prepare(core::SampleRate sr, core::ChannelIndex channels) {
        sr_       = sr > 0.0 ? sr : 48000.0;
        channels_ = std::max<core::ChannelIndex>(channels, 1);
        detectors_.assign(kMaxBands, std::vector<Biquad>(channels_));
        shapers_.assign(kMaxBands, std::vector<Biquad>(channels_));
        followers_.assign(kMaxBands, EnvelopeFollower{});
        currentGainDb_.assign(kMaxBands, 0.0);
        for (auto& f : followers_) f.prepare(sr_);
        for (std::size_t i = 0; i < kMaxBands; ++i) rebuild(i);
    }

    void reset() noexcept {
        for (auto& band : detectors_) for (auto& f : band) f.reset();
        for (auto& band : shapers_)   for (auto& f : band) f.reset();
        for (auto& f : followers_) f.reset();
        std::fill(currentGainDb_.begin(), currentGainDb_.end(), 0.0);
    }

    void setBand(std::size_t index, const DynamicEqBand& band) {
        if (index >= kMaxBands) return;
        bands_[index] = band;
        rebuild(index);
    }

    [[nodiscard]] const DynamicEqBand& band(std::size_t i) const noexcept { return bands_[i]; }
    [[nodiscard]] double bandGainDb(std::size_t i) const noexcept { return currentGainDb_[i]; }

    void process(AudioBufferView& buffer) noexcept {
        if (buffer.empty()) return;
        const auto channels = std::min(buffer.channels(), channels_);

        for (std::size_t b = 0; b < kMaxBands; ++b) {
            const auto& cfg = bands_[b];
            if (!cfg.enabled) continue;

            for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
                double detect = 0.0;
                for (core::ChannelIndex c = 0; c < channels; ++c)
                    detect = std::max(detect,
                                      std::fabs(detectors_[b][c].processSample(
                                          static_cast<double>(buffer.channel(c)[i]))));

                const double levelDb = core::gainToDb(followers_[b].process(detect));
                const double over    = cfg.above ? levelDb - cfg.thresholdDb
                                                 : cfg.thresholdDb - levelDb;
                double target = 0.0;
                if (over > 0.0) {
                    const double amount = over * (1.0 - 1.0 / std::max(1.0, cfg.ratio));
                    target = cfg.rangeDb < 0.0 ? std::max(cfg.rangeDb, -amount)
                                               : std::min(cfg.rangeDb,  amount);
                }

                // Smooth in the log domain, then update the shaping filter once
                // per block boundary (per-sample redesign would be wasteful).
                currentGainDb_[b] += (target - currentGainDb_[b]) * 0.002;
            }

            const auto coeffs = BiquadDesign::make(FilterType::Peaking, cfg.freqHz, cfg.q,
                                                   currentGainDb_[b], sr_);
            for (core::ChannelIndex c = 0; c < channels; ++c) {
                shapers_[b][c].setCoeffs(coeffs);
                shapers_[b][c].process(buffer.channel(c), buffer.frames());
            }
        }
    }

private:
    void rebuild(std::size_t index) {
        const auto& b = bands_[index];
        const auto  d = BiquadDesign::make(FilterType::BandPass, b.freqHz, b.q, 0.0, sr_);
        for (auto& f : detectors_[index]) f.setCoeffs(d);
        followers_[index].setTimes(b.attackMs, b.releaseMs);
        followers_[index].setMode(DetectorMode::Rms);
    }

    std::array<DynamicEqBand, kMaxBands> bands_{};
    std::vector<std::vector<Biquad>>     detectors_;
    std::vector<std::vector<Biquad>>     shapers_;
    std::vector<EnvelopeFollower>        followers_;
    std::vector<double>                  currentGainDb_;
    core::SampleRate                     sr_{48000.0};
    core::ChannelIndex                   channels_{2};
};

} // namespace cw::dsp
