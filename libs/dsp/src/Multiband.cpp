#include "cw/dsp/Multiband.hpp"

#include <algorithm>

namespace cw::dsp {
namespace {
constexpr std::array<double, 4> kDefaultCrossovers{ 180.0, 800.0, 3200.0, 9000.0 };
}

void MultibandCompressor::prepare(core::SampleRate sr, core::ChannelIndex channels,
                                  core::FrameCount maxFrames) {
    sr_       = sr > 0.0 ? sr : 48000.0;
    channels_ = std::max<core::ChannelIndex>(channels, 1);

    for (std::size_t i = 0; i < crossovers_.size(); ++i) {
        crossovers_[i].prepare(sr_, channels_);
        crossovers_[i].setFrequency(kDefaultCrossovers[i]);
        for (auto& row : compensators_) {
            row[i].prepare(sr_, channels_);
            row[i].setFrequency(kDefaultCrossovers[i]);
        }
    }
    for (auto& comp : compressors_) comp.prepare(sr_, channels_);
    for (auto& buf : bandBuffers_)  buf.resize(channels_, maxFrames);
    residual_.resize(channels_, maxFrames);
    scratch_.resize(channels_, maxFrames);

    // Sensible broadcast defaults: progressively faster bands towards the top.
    for (std::size_t b = 0; b < kMaxBands; ++b) {
        MultibandBandSettings s = bandSettings_[b];
        s.compressor.thresholdDb = -20.0;
        s.compressor.ratio       = 2.5;
        s.compressor.kneeDb      = 6.0;
        s.compressor.attackMs    = 20.0 / static_cast<double>(b + 1);
        s.compressor.releaseMs   = 240.0 / static_cast<double>(b + 1);
        s.compressor.detector    = DetectorMode::Rms;
        setBandSettings(b, s);
    }
}

void MultibandCompressor::reset() noexcept {
    for (auto& x : crossovers_)  x.reset();
    for (auto& row : compensators_) for (auto& x : row) x.reset();
    for (auto& c : compressors_) c.reset();
}

void MultibandCompressor::setBandCount(std::size_t count) {
    bandCount_ = std::clamp<std::size_t>(count, 2, kMaxBands);
}

void MultibandCompressor::setCrossoverFrequency(std::size_t index, double hz) {
    if (index >= crossovers_.size()) return;
    const double frequency = std::clamp(hz, 20.0, sr_ * 0.45);
    crossovers_[index].setFrequency(frequency);
    for (auto& row : compensators_) row[index].setFrequency(frequency);
}

double MultibandCompressor::crossoverFrequency(std::size_t index) const noexcept {
    return index < crossovers_.size() ? crossovers_[index].frequency() : 0.0;
}

void MultibandCompressor::setBandSettings(std::size_t index, const MultibandBandSettings& s) {
    if (index >= kMaxBands) return;
    bandSettings_[index] = s;
    compressors_[index].setSettings(s.compressor);
}

void MultibandCompressor::process(AudioBufferView& buffer) noexcept {
    if (buffer.empty()) return;
    const auto frames   = buffer.frames();
    const auto channels = std::min(buffer.channels(), channels_);

    bool anySolo = false;
    for (std::size_t b = 0; b < bandCount_; ++b) anySolo |= bandSettings_[b].solo;

    // Cascade: split off the lowest band, keep filtering the remainder upwards.
    auto residual = residual_.view(frames);
    residual.copyFrom(buffer);

    for (std::size_t b = 0; b + 1 < bandCount_; ++b) {
        auto low  = bandBuffers_[b].view(frames);
        auto high = scratch_.view(frames);
        crossovers_[b].split(residual, low, high);
        residual.copyFrom(high);
    }
    bandBuffers_[bandCount_ - 1].view(frames).copyFrom(residual);

    // Phase alignment: band b left the cascade at crossover b, so it has not
    // seen crossovers b+1..N-2. Running it through their all-pass equivalents
    // gives every band an identical phase response and keeps the sum flat.
    for (std::size_t b = 0; b + 2 < bandCount_; ++b) {
        auto band = bandBuffers_[b].view(frames);
        for (std::size_t k = b + 1; k + 1 < bandCount_; ++k)
            compensators_[b][k].processAllpass(band);
    }

    // Per-band dynamics and trim.
    for (std::size_t b = 0; b < bandCount_; ++b) {
        auto band = bandBuffers_[b].view(frames);
        if (bandSettings_[b].enabled) compressors_[b].process(band);
        const bool audible = anySolo ? bandSettings_[b].solo : !bandSettings_[b].mute;
        const double gain  = audible ? core::dbToGain(bandSettings_[b].outputGainDb) : 0.0;
        band.applyGain(static_cast<float>(gain));
    }

    // Recombine.
    for (core::ChannelIndex c = 0; c < channels; ++c) {
        Sample* out = buffer.channel(c);
        std::fill(out, out + frames, 0.0f);
        for (std::size_t b = 0; b < bandCount_; ++b) {
            const Sample* in = bandBuffers_[b].channel(c);
            for (core::FrameCount i = 0; i < frames; ++i) out[i] += in[i];
        }
    }
}

} // namespace cw::dsp
