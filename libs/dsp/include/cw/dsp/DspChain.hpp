// CarrierWave DSP - Modular processing chain and the broadcast processor preset
#pragma once

#include "cw/dsp/Analyzer.hpp"
#include "cw/dsp/AudioBuffer.hpp"
#include "cw/dsp/Dynamics.hpp"
#include "cw/dsp/Equalizer.hpp"
#include "cw/dsp/Limiter.hpp"
#include "cw/dsp/LoudnessMeter.hpp"
#include "cw/dsp/Multiband.hpp"
#include "cw/dsp/Stereo.hpp"
#include "cw/dsp/TruePeak.hpp"

#include <memory>
#include <string>
#include <vector>

namespace cw::dsp {

struct ProcessContext {
    core::SampleRate   sampleRate{48000.0};
    core::ChannelIndex channels{2};
    core::FrameCount   maxBlockFrames{1024};
    core::SampleIndex  streamPosition{0};
};

/// Every processing element - built in or supplied by a plugin - implements this.
class IDspModule {
public:
    virtual ~IDspModule() = default;

    [[nodiscard]] virtual std::string identifier() const = 0;
    [[nodiscard]] virtual std::string displayName() const = 0;

    virtual void prepare(const ProcessContext& context) = 0;
    virtual void reset() = 0;
    virtual void process(AudioBufferView& buffer) = 0;

    /// Additional latency introduced by this module, in frames.
    [[nodiscard]] virtual core::FrameCount latencyFrames() const { return 0; }

    void setBypassed(bool bypassed) noexcept { bypassed_ = bypassed; }
    [[nodiscard]] bool bypassed() const noexcept { return bypassed_; }

private:
    bool bypassed_{false};
};

/// Ordered chain of modules with automatic latency reporting.
class DspChain {
public:
    void prepare(const ProcessContext& context);
    void reset();
    void process(AudioBufferView& buffer);

    void add(std::shared_ptr<IDspModule> module);
    bool remove(const std::string& identifier);
    void move(std::size_t from, std::size_t to);
    void clear();

    [[nodiscard]] std::size_t size() const noexcept { return modules_.size(); }
    [[nodiscard]] std::shared_ptr<IDspModule> at(std::size_t index) const;
    [[nodiscard]] std::shared_ptr<IDspModule> find(const std::string& identifier) const;
    [[nodiscard]] core::FrameCount latencyFrames() const;

private:
    std::vector<std::shared_ptr<IDspModule>> modules_;
    ProcessContext                           context_{};
};

/// Preset for the full on-air processor.
struct BroadcastProcessorPreset {
    std::string   name{"Default FM"};
    AgcSettings   agc{};
    GateSettings  gate{};
    DeEsserSettings deEsser{};
    StereoEnhancerSettings stereo{};
    ExciterSettings exciter{};
    MaximizerSettings maximizer{};
    std::array<EqBand, ParametricEq::kMaxBands> eqBands{};
    std::array<MultibandBandSettings, MultibandCompressor::kMaxBands> multiband{};
    std::array<double, MultibandCompressor::kMaxBands - 1> crossovers{ 180.0, 800.0, 3200.0, 9000.0 };
    std::size_t   bandCount{4};
    double        targetLufs{-16.0};
    double        ceilingDbtp{-1.0};
    bool          agcEnabled{true};
    bool          gateEnabled{false};
    bool          deEsserEnabled{true};
    bool          exciterEnabled{true};
    bool          phaseRotatorEnabled{true};

    /// Factory presets tuned for the common delivery targets.
    [[nodiscard]] static BroadcastProcessorPreset fmProcessing();
    [[nodiscard]] static BroadcastProcessorPreset dabProcessing();
    [[nodiscard]] static BroadcastProcessorPreset streamingProcessing();
    [[nodiscard]] static BroadcastProcessorPreset podcastProcessing();
    [[nodiscard]] static BroadcastProcessorPreset transparent();
};

/// The complete on-air processing chain, in broadcast-correct order.
class BroadcastProcessor {
public:
    void prepare(const ProcessContext& context);
    void reset();

    void applyPreset(const BroadcastProcessorPreset& preset);
    [[nodiscard]] const BroadcastProcessorPreset& preset() const noexcept { return preset_; }

    void process(AudioBufferView& buffer);

    [[nodiscard]] LoudnessSnapshot loudness() const noexcept;
    [[nodiscard]] double limiterReductionDb() const noexcept { return maximizer_.gainReductionDb(); }
    [[nodiscard]] double multibandReductionDb(std::size_t band) const noexcept {
        return multiband_.bandGainReductionDb(band);
    }
    [[nodiscard]] double correlation() const noexcept { return stereo_.correlation(); }
    [[nodiscard]] core::FrameCount latencyFrames() const noexcept { return maximizer_.latencyFrames(); }

    [[nodiscard]] SpectrumAnalyzer& analyzer() noexcept { return analyzer_; }
    [[nodiscard]] Oscilloscope&     scope() noexcept { return scope_; }
    [[nodiscard]] LoudnessMeter&    meter() noexcept { return meter_; }

    void setEnabled(bool enabled) noexcept { enabled_ = enabled; }
    [[nodiscard]] bool enabled() const noexcept { return enabled_; }

private:
    BroadcastProcessorPreset preset_{};
    ProcessContext           context_{};

    Agc                 agc_;
    NoiseGate           gate_;
    ParametricEq        eq_;
    DynamicEq           dynamicEq_;
    DeEsser             deEsser_;
    MultibandCompressor multiband_;
    Exciter             exciter_;
    StereoEnhancer      stereo_;
    PhaseRotator        phaseRotator_;
    Maximizer           maximizer_;

    LoudnessMeter    meter_;
    TruePeakMeter    truePeak_;
    SpectrumAnalyzer analyzer_;
    Oscilloscope     scope_;

    bool enabled_{true};
};

} // namespace cw::dsp
