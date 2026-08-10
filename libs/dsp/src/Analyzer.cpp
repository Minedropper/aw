#include "cw/dsp/Analyzer.hpp"

#include <algorithm>
#include <cmath>

namespace cw::dsp {

void SpectrumAnalyzer::prepare(core::SampleRate sampleRate, core::ChannelIndex,
                               const AnalyzerSettings& settings) {
    sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
    ring_ = std::make_unique<core::RingBuffer<float>>(1 << 16);
    setSettings(settings);
}

void SpectrumAnalyzer::setSettings(const AnalyzerSettings& settings) {
    std::lock_guard lock(mutex_);
    settings_ = settings;
    fft_.resize(settings_.fftSize);
    windowGain_ = makeWindow(settings_.window, window_, fft_.size());
    frame_.assign(fft_.size(), 0.0);
    magnitudes_.assign(fft_.size() / 2 + 1, 0.0);
    spectrumDb_.assign(fft_.size() / 2 + 1, settings_.floorDb);
    hopSize_ = std::max<std::size_t>(64, static_cast<std::size_t>(
        fft_.size() * (1.0 - std::clamp(settings_.overlap, 0.0, 0.95))));
    pull_.assign(fft_.size(), 0.0f);
    rebuildBands();
}

void SpectrumAnalyzer::rebuildBands() {
    bands_.clear();
    const int    perOctave = std::clamp(settings_.bandsPerOctave, 1, 24);
    const double nyquist   = sampleRate_ * 0.5;
    const double ratio     = std::pow(2.0, 1.0 / perOctave);

    double centre = 20.0;
    while (centre < nyquist * 0.98) {
        SpectrumBand band;
        band.centreHz = centre;
        band.lowHz    = centre / std::sqrt(ratio);
        band.highHz   = centre * std::sqrt(ratio);
        band.levelDb  = settings_.floorDb;
        band.peakDb   = settings_.floorDb;
        bands_.push_back(band);
        centre *= ratio;
    }
    peakHoldTimer_.assign(bands_.size(), 0.0);
}

void SpectrumAnalyzer::push(const AudioBufferView& buffer) noexcept {
    if (!ring_ || buffer.empty()) return;
    // Mono sum, written in small chunks so we never touch the heap here.
    std::array<float, 256> chunk{};
    std::size_t fill = 0;
    const double norm = 1.0 / static_cast<double>(std::max<core::ChannelIndex>(buffer.channels(), 1));

    for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
        double sum = 0.0;
        for (core::ChannelIndex c = 0; c < buffer.channels(); ++c)
            sum += static_cast<double>(buffer.channel(c)[i]);
        chunk[fill++] = static_cast<float>(sum * norm);
        if (fill == chunk.size()) { ring_->write(chunk.data(), fill); fill = 0; }
    }
    if (fill > 0) ring_->write(chunk.data(), fill);
}

bool SpectrumAnalyzer::update(double elapsedSeconds) {
    if (!ring_) return false;
    std::lock_guard lock(mutex_);

    bool produced = false;
    const std::size_t fftSize = fft_.size();

    while (ring_->sizeApprox() >= hopSize_) {
        // Slide the analysis frame by one hop and refill the tail.
        std::rotate(frame_.begin(), frame_.begin() + static_cast<std::ptrdiff_t>(hopSize_), frame_.end());
        pull_.resize(hopSize_);
        const auto got = ring_->read(pull_.data(), hopSize_);
        for (std::size_t i = 0; i < got; ++i)
            frame_[fftSize - hopSize_ + i] = static_cast<double>(pull_[i]);

        std::vector<double> windowed(fftSize);
        for (std::size_t i = 0; i < fftSize; ++i) windowed[i] = frame_[i] * window_[i];
        fft_.magnitudeSpectrum(windowed, magnitudes_);
        produced = true;
    }

    if (!produced && elapsedSeconds <= 0.0) return false;

    const double decay = settings_.decayDbPerSec * std::max(elapsedSeconds, 0.0);

    if (produced) {
        for (std::size_t k = 0; k < magnitudes_.size(); ++k) {
            const double db = core::gainToDb(magnitudes_[k] / std::max(windowGain_, 1e-9));
            spectrumDb_[k] = std::max(settings_.floorDb, db);
        }
    }

    for (std::size_t b = 0; b < bands_.size(); ++b) {
        auto& band = bands_[b];
        double energy = 0.0;
        std::size_t count = 0;
        const auto lowBin  = static_cast<std::size_t>(band.lowHz  * fftSize / sampleRate_);
        const auto highBin = static_cast<std::size_t>(band.highHz * fftSize / sampleRate_);
        for (std::size_t k = std::max<std::size_t>(lowBin, 1);
             k <= std::min(highBin, magnitudes_.size() - 1); ++k) {
            energy += magnitudes_[k] * magnitudes_[k];
            ++count;
        }
        double db = settings_.floorDb;
        if (count > 0) {
            const double rms = std::sqrt(energy) / std::max(windowGain_, 1e-9);
            db = std::max(settings_.floorDb, core::gainToDb(rms));
        }
        band.levelDb = db > band.levelDb ? db : std::max(settings_.floorDb, band.levelDb - decay);

        if (band.levelDb >= band.peakDb) {
            band.peakDb = band.levelDb;
            peakHoldTimer_[b] = settings_.peakHoldMs / 1000.0;
        } else {
            peakHoldTimer_[b] -= std::max(elapsedSeconds, 0.0);
            if (peakHoldTimer_[b] <= 0.0)
                band.peakDb = std::max(settings_.floorDb, band.peakDb - decay);
        }
    }
    return produced;
}

std::vector<SpectrumBand> SpectrumAnalyzer::bands() const {
    std::lock_guard lock(mutex_);
    return bands_;
}

std::vector<double> SpectrumAnalyzer::rawSpectrumDb() const {
    std::lock_guard lock(mutex_);
    return spectrumDb_;
}

// ---------------------------------------------------------------- Oscilloscope

void Oscilloscope::prepare(core::SampleRate sampleRate, core::ChannelIndex channels, double windowMs) {
    std::lock_guard lock(mutex_);
    windowSamples_ = static_cast<std::size_t>(std::max(1.0, sampleRate * windowMs / 1000.0));
    buffers_.assign(std::max<core::ChannelIndex>(channels, 1),
                    std::vector<float>(windowSamples_, 0.0f));
    writePos_ = 0;
}

void Oscilloscope::push(const AudioBufferView& buffer) noexcept {
    std::lock_guard lock(mutex_);
    if (buffers_.empty() || windowSamples_ == 0) return;
    const auto channels = std::min<std::size_t>(buffer.channels(), buffers_.size());
    std::size_t pos = writePos_;
    for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
        for (std::size_t c = 0; c < channels; ++c)
            buffers_[c][pos] = buffer.channel(static_cast<core::ChannelIndex>(c))[i];
        pos = (pos + 1) % windowSamples_;
    }
    writePos_ = pos;
}

void Oscilloscope::capture(std::vector<std::vector<float>>& out) const {
    std::lock_guard lock(mutex_);
    out.assign(buffers_.size(), std::vector<float>(windowSamples_, 0.0f));
    if (windowSamples_ == 0) return;

    std::size_t start = writePos_;
    if (triggerEnabled_ && !buffers_.empty()) {
        // Search backwards for the most recent rising edge through the trigger
        // level so the displayed waveform stays anchored.
        const auto& ref = buffers_.front();
        for (std::size_t back = 1; back < windowSamples_ / 2; ++back) {
            const std::size_t idx  = (writePos_ + windowSamples_ - back) % windowSamples_;
            const std::size_t prev = (idx + windowSamples_ - 1) % windowSamples_;
            if (ref[prev] <= triggerLevel_ && ref[idx] > triggerLevel_) { start = idx; break; }
        }
    }

    for (std::size_t c = 0; c < buffers_.size(); ++c)
        for (std::size_t i = 0; i < windowSamples_; ++i)
            out[c][i] = buffers_[c][(start + i) % windowSamples_];
}

} // namespace cw::dsp
