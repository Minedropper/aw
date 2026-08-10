// CarrierWave DSP - Real-time spectrum analyser and oscilloscope capture
#pragma once

#include "cw/core/RingBuffer.hpp"
#include "cw/dsp/AudioBuffer.hpp"
#include "cw/dsp/Fft.hpp"

#include <atomic>
#include <mutex>
#include <vector>

namespace cw::dsp {

struct SpectrumBand {
    double centreHz{0.0};
    double lowHz{0.0};
    double highHz{0.0};
    double levelDb{-120.0};
    double peakDb{-120.0};
};

struct AnalyzerSettings {
    std::size_t fftSize      = 4096;
    WindowType  window       = WindowType::BlackmanHarris;
    double      overlap      = 0.5;
    int         bandsPerOctave = 6;      ///< 1, 3, 6, 12, 24 supported
    double      decayDbPerSec = 20.0;
    double      peakHoldMs    = 1500.0;
    double      floorDb       = -100.0;
};

/// Log-spaced spectrum analyser.
///
/// Audio is pushed from the audio thread into a lock-free ring; the FFT itself
/// runs on the UI/metering thread when update() is called, so the real-time
/// thread never allocates or blocks.
class SpectrumAnalyzer {
public:
    void prepare(core::SampleRate sampleRate, core::ChannelIndex channels,
                 const AnalyzerSettings& settings = {});
    void setSettings(const AnalyzerSettings& settings);
    [[nodiscard]] const AnalyzerSettings& settings() const noexcept { return settings_; }

    /// Audio-thread safe: copies the mono sum into the analysis ring.
    void push(const AudioBufferView& buffer) noexcept;

    /// Metering-thread: consumes pending audio and refreshes the band levels.
    /// Returns true when at least one new FFT frame was produced.
    bool update(double elapsedSeconds);

    /// Thread-safe copy of the current bands.
    [[nodiscard]] std::vector<SpectrumBand> bands() const;

    /// Raw linear-frequency magnitudes in dB (size fftSize/2 + 1).
    [[nodiscard]] std::vector<double> rawSpectrumDb() const;

    [[nodiscard]] double binFrequency(std::size_t bin) const noexcept {
        return sampleRate_ * static_cast<double>(bin) / static_cast<double>(fft_.size());
    }

private:
    void rebuildBands();

    AnalyzerSettings   settings_{};
    core::SampleRate   sampleRate_{48000.0};
    Fft                fft_;
    std::vector<double> window_;
    double              windowGain_{1.0};
    std::vector<double> frame_;
    std::vector<double> magnitudes_;
    std::vector<double> spectrumDb_;
    std::vector<SpectrumBand> bands_;
    std::vector<double>       peakHoldTimer_;
    std::unique_ptr<core::RingBuffer<float>> ring_;
    std::vector<float>  pull_;
    std::size_t         hopSize_{2048};
    mutable std::mutex  mutex_;
};

/// Triggered oscilloscope capture. Holds a rolling window of the programme
/// waveform for the UI, with an optional rising-edge trigger for stable display.
class Oscilloscope {
public:
    void prepare(core::SampleRate sampleRate, core::ChannelIndex channels, double windowMs = 40.0);
    void push(const AudioBufferView& buffer) noexcept;

    /// Copies the most recent window into `out` (per channel, interleaved by channel index).
    void capture(std::vector<std::vector<float>>& out) const;

    void setTriggerLevel(float level) noexcept { triggerLevel_ = level; }
    void setTriggerEnabled(bool enabled) noexcept { triggerEnabled_ = enabled; }
    [[nodiscard]] std::size_t windowSamples() const noexcept { return windowSamples_; }

private:
    std::vector<std::vector<float>> buffers_;
    std::size_t                     windowSamples_{1920};
    std::size_t                     writePos_{0};
    float                           triggerLevel_{0.0f};
    bool                            triggerEnabled_{true};
    mutable std::mutex              mutex_;
};

} // namespace cw::dsp
