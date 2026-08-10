#include "cw/dsp/DspChain.hpp"

#include <algorithm>

namespace cw::dsp {

// -------------------------------------------------------------------- DspChain

void DspChain::prepare(const ProcessContext& context) {
    context_ = context;
    for (auto& module : modules_) module->prepare(context_);
}

void DspChain::reset() {
    for (auto& module : modules_) module->reset();
}

void DspChain::process(AudioBufferView& buffer) {
    for (auto& module : modules_) {
        if (!module->bypassed()) module->process(buffer);
    }
}

void DspChain::add(std::shared_ptr<IDspModule> module) {
    if (!module) return;
    module->prepare(context_);
    modules_.push_back(std::move(module));
}

bool DspChain::remove(const std::string& identifier) {
    const auto it = std::find_if(modules_.begin(), modules_.end(),
                                 [&](const auto& m) { return m->identifier() == identifier; });
    if (it == modules_.end()) return false;
    modules_.erase(it);
    return true;
}

void DspChain::move(std::size_t from, std::size_t to) {
    if (from >= modules_.size() || to >= modules_.size() || from == to) return;
    auto module = modules_[from];
    modules_.erase(modules_.begin() + static_cast<std::ptrdiff_t>(from));
    modules_.insert(modules_.begin() + static_cast<std::ptrdiff_t>(to), std::move(module));
}

void DspChain::clear() { modules_.clear(); }

std::shared_ptr<IDspModule> DspChain::at(std::size_t index) const {
    return index < modules_.size() ? modules_[index] : nullptr;
}

std::shared_ptr<IDspModule> DspChain::find(const std::string& identifier) const {
    const auto it = std::find_if(modules_.begin(), modules_.end(),
                                 [&](const auto& m) { return m->identifier() == identifier; });
    return it != modules_.end() ? *it : nullptr;
}

core::FrameCount DspChain::latencyFrames() const {
    core::FrameCount total = 0;
    for (const auto& module : modules_)
        if (!module->bypassed()) total += module->latencyFrames();
    return total;
}

// ------------------------------------------------------- Factory presets

BroadcastProcessorPreset BroadcastProcessorPreset::transparent() {
    BroadcastProcessorPreset p;
    p.name = "Transparent";
    p.agcEnabled = false;
    p.gateEnabled = false;
    p.deEsserEnabled = false;
    p.exciterEnabled = false;
    p.phaseRotatorEnabled = false;
    p.targetLufs = -23.0;
    p.ceilingDbtp = -1.0;
    p.maximizer.driveDb = 0.0;
    p.maximizer.characterMix = 0.0;
    p.maximizer.ceilingDb = -1.0;
    for (auto& band : p.multiband) { band.enabled = false; band.compressor.ratio = 1.0; }
    return p;
}

BroadcastProcessorPreset BroadcastProcessorPreset::fmProcessing() {
    BroadcastProcessorPreset p;
    p.name = "FM Broadcast";
    p.bandCount = 5;
    p.crossovers = { 150.0, 550.0, 2200.0, 7000.0 };
    p.targetLufs = -13.0;
    p.ceilingDbtp = -0.5;

    p.agc.targetDb = -20.0;
    p.agc.maxGainDb = 10.0;
    p.agc.attackMs = 400.0;
    p.agc.releaseMs = 3000.0;

    // Aggressive lows, controlled presence, gentle top - the classic FM curve.
    const double thresholds[5] = { -22.0, -20.0, -19.0, -18.0, -20.0 };
    const double ratios[5]     = {   3.5,   3.0,   2.6,   2.4,   2.8 };
    const double gains[5]      = {   2.0,   0.5,   1.0,   1.5,   2.5 };
    for (std::size_t b = 0; b < 5; ++b) {
        p.multiband[b].compressor.thresholdDb = thresholds[b];
        p.multiband[b].compressor.ratio       = ratios[b];
        p.multiband[b].compressor.attackMs    = 15.0 / static_cast<double>(b + 1);
        p.multiband[b].compressor.releaseMs   = 300.0 / static_cast<double>(b + 1);
        p.multiband[b].compressor.kneeDb      = 8.0;
        p.multiband[b].outputGainDb           = gains[b];
        p.multiband[b].enabled                = true;
    }

    p.stereo.widthPercent = 118.0;
    p.stereo.bassMonoHz   = 150.0;   // protects the FM stereo subcarrier
    p.exciter.amount      = 0.20;
    p.exciter.crossoverHz = 4000.0;
    p.maximizer.driveDb   = 3.0;
    p.maximizer.characterMix = 0.45;
    p.maximizer.ceilingDb = -0.5;
    p.phaseRotatorEnabled = true;
    return p;
}

BroadcastProcessorPreset BroadcastProcessorPreset::dabProcessing() {
    BroadcastProcessorPreset p = fmProcessing();
    p.name = "DAB+ / Digital Radio";
    // Codecs dislike hard peaks and excessive HF energy: back off drive and
    // excitation, and keep more headroom under the ceiling.
    p.targetLufs = -16.0;
    p.ceilingDbtp = -1.5;
    p.maximizer.driveDb = 1.5;
    p.maximizer.characterMix = 0.25;
    p.maximizer.ceilingDb = -1.5;
    p.exciter.amount = 0.12;
    p.stereo.bassMonoHz = 100.0;
    return p;
}

BroadcastProcessorPreset BroadcastProcessorPreset::streamingProcessing() {
    BroadcastProcessorPreset p;
    p.name = "Internet Radio";
    p.bandCount = 4;
    p.crossovers = { 180.0, 800.0, 3200.0, 9000.0 };
    p.targetLufs = -16.0;
    p.ceilingDbtp = -1.0;
    p.agc.targetDb = -20.0;
    for (std::size_t b = 0; b < 4; ++b) {
        p.multiband[b].compressor.thresholdDb = -20.0;
        p.multiband[b].compressor.ratio       = 2.2;
        p.multiband[b].compressor.attackMs    = 20.0 / static_cast<double>(b + 1);
        p.multiband[b].compressor.releaseMs   = 250.0 / static_cast<double>(b + 1);
        p.multiband[b].enabled                = true;
    }
    p.stereo.widthPercent = 110.0;
    p.exciter.amount = 0.15;
    p.maximizer.driveDb = 2.0;
    p.maximizer.characterMix = 0.3;
    p.maximizer.ceilingDb = -1.0;
    return p;
}

BroadcastProcessorPreset BroadcastProcessorPreset::podcastProcessing() {
    BroadcastProcessorPreset p;
    p.name = "Podcast / Spoken Word";
    p.bandCount = 3;
    p.crossovers = { 250.0, 2500.0, 8000.0 };
    p.targetLufs = -16.0;
    p.ceilingDbtp = -1.0;
    p.gateEnabled = true;
    p.gate.thresholdDb = -42.0;
    p.gate.rangeDb = -18.0;
    p.deEsserEnabled = true;
    p.deEsser.thresholdDb = -30.0;
    p.deEsser.ratio = 5.0;
    p.agc.targetDb = -19.0;
    p.agc.maxGainDb = 14.0;

    for (std::size_t b = 0; b < 3; ++b) {
        p.multiband[b].compressor.thresholdDb = -22.0;
        p.multiband[b].compressor.ratio       = 2.8;
        p.multiband[b].compressor.attackMs    = 12.0;
        p.multiband[b].compressor.releaseMs   = 200.0;
        p.multiband[b].enabled                = true;
    }
    // High-pass the rumble, lift presence.
    p.eqBands[0] = EqBand{ FilterType::HighPass, 75.0, 0.707, 0.0, true };
    p.eqBands[1] = EqBand{ FilterType::Peaking, 300.0, 1.2, -2.0, true };
    p.eqBands[2] = EqBand{ FilterType::Peaking, 3800.0, 1.0, 2.5, true };
    p.stereo.widthPercent = 100.0;
    p.exciterEnabled = false;
    p.phaseRotatorEnabled = false;
    p.maximizer.driveDb = 1.0;
    p.maximizer.characterMix = 0.2;
    return p;
}

// ---------------------------------------------------------- BroadcastProcessor

void BroadcastProcessor::prepare(const ProcessContext& context) {
    context_ = context;
    const auto sr       = context.sampleRate;
    const auto channels = context.channels;

    agc_.prepare(sr, channels);
    gate_.prepare(sr, channels);
    eq_.prepare(sr, channels);
    dynamicEq_.prepare(sr, channels);
    deEsser_.prepare(sr, channels);
    multiband_.prepare(sr, channels, context.maxBlockFrames);
    exciter_.prepare(sr, channels);
    stereo_.prepare(sr, channels);
    phaseRotator_.prepare(sr, channels);
    maximizer_.prepare(sr, channels);

    meter_.prepare(sr, channels);
    truePeak_.prepare(sr, channels);
    analyzer_.prepare(sr, channels);
    scope_.prepare(sr, channels);

    applyPreset(preset_);
}

void BroadcastProcessor::reset() {
    agc_.reset();
    gate_.reset();
    eq_.reset();
    dynamicEq_.reset();
    deEsser_.reset();
    multiband_.reset();
    exciter_.reset();
    stereo_.reset();
    phaseRotator_.reset();
    maximizer_.reset();
    meter_.reset();
    truePeak_.reset();
}

void BroadcastProcessor::applyPreset(const BroadcastProcessorPreset& preset) {
    preset_ = preset;

    agc_.setSettings(preset_.agc);
    gate_.setSettings(preset_.gate);
    deEsser_.setSettings(preset_.deEsser);
    stereo_.setSettings(preset_.stereo);
    exciter_.setSettings(preset_.exciter);

    MaximizerSettings max = preset_.maximizer;
    max.ceilingDb = preset_.ceilingDbtp;
    maximizer_.setSettings(max);

    for (std::size_t i = 0; i < ParametricEq::kMaxBands; ++i)
        eq_.setBand(i, preset_.eqBands[i]);

    multiband_.setBandCount(preset_.bandCount);
    for (std::size_t i = 0; i + 1 < preset_.bandCount && i < preset_.crossovers.size(); ++i)
        multiband_.setCrossoverFrequency(i, preset_.crossovers[i]);
    for (std::size_t i = 0; i < MultibandCompressor::kMaxBands; ++i)
        multiband_.setBandSettings(i, preset_.multiband[i]);

    phaseRotator_.setEnabled(preset_.phaseRotatorEnabled);
}

void BroadcastProcessor::process(AudioBufferView& buffer) {
    if (buffer.empty()) return;
    if (!enabled_) {
        meter_.process(buffer);
        truePeak_.process(buffer);
        analyzer_.push(buffer);
        scope_.push(buffer);
        return;
    }

    // Broadcast-correct order: level control first, spectral shaping next,
    // density in the middle, imaging and peak control last.
    if (preset_.agcEnabled)     agc_.process(buffer);
    if (preset_.gateEnabled)    gate_.process(buffer);
    eq_.process(buffer);
    dynamicEq_.process(buffer);
    if (preset_.deEsserEnabled) deEsser_.process(buffer);
    multiband_.process(buffer);
    if (preset_.exciterEnabled) exciter_.process(buffer);
    stereo_.process(buffer);
    phaseRotator_.process(buffer);
    maximizer_.process(buffer);

    meter_.process(buffer);
    truePeak_.process(buffer);
    analyzer_.push(buffer);
    scope_.push(buffer);
}

LoudnessSnapshot BroadcastProcessor::loudness() const noexcept {
    auto snapshot = meter_.snapshot();
    snapshot.truePeakDbtp = truePeak_.maxDbtp();
    return snapshot;
}

} // namespace cw::dsp
