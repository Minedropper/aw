// CarrierWave - DSP conformance tests
//
// The loudness cases follow the EBU Tech 3341 compliance material: a 1 kHz
// sine at -23 dBFS in both channels must read -23.0 LUFS +/- 0.1.

#include "cw_test.hpp"

#include "cw/dsp/Analyzer.hpp"
#include "cw/dsp/DspChain.hpp"
#include "cw/dsp/Dynamics.hpp"
#include "cw/dsp/Equalizer.hpp"
#include "cw/dsp/Limiter.hpp"
#include "cw/dsp/LoudnessMeter.hpp"
#include "cw/dsp/Multiband.hpp"
#include "cw/dsp/Stereo.hpp"
#include "cw/dsp/TruePeak.hpp"

#include <vector>

using namespace cw;
using namespace cw::dsp;

namespace {

constexpr double kSr = 48000.0;

AudioBuffer makeSine(double freq, double amplitudeDb, double seconds,
                     core::ChannelIndex channels = 2, double phase = 0.0) {
    const auto frames = static_cast<core::FrameCount>(kSr * seconds);
    AudioBuffer buffer(channels, frames);
    const double amp = core::dbToGain(amplitudeDb);
    for (core::ChannelIndex c = 0; c < channels; ++c)
        for (core::FrameCount i = 0; i < frames; ++i)
            buffer.channel(c)[i] = static_cast<float>(
                amp * std::sin(2.0 * core::kPi * freq * i / kSr + phase));
    return buffer;
}

void processInBlocks(AudioBuffer& buffer, core::FrameCount blockSize,
                     const std::function<void(AudioBufferView&)>& fn) {
    std::vector<Sample*> pointers(buffer.channels());
    for (core::FrameCount offset = 0; offset < buffer.frames(); offset += blockSize) {
        const auto n = std::min(blockSize, buffer.frames() - offset);
        for (core::ChannelIndex c = 0; c < buffer.channels(); ++c)
            pointers[c] = buffer.channel(c) + offset;
        AudioBufferView view(pointers.data(), buffer.channels(), n);
        fn(view);
    }
}

} // namespace

// --------------------------------------------------------------------- meters

CW_TEST(loudness_1khz_sine_reads_minus_23_lufs) {
    auto buffer = makeSine(1000.0, -23.0, 5.0);
    LoudnessMeter meter;
    meter.prepare(kSr, 2);
    processInBlocks(buffer, 512, [&](AudioBufferView& v) { meter.process(v); });

    const auto snapshot = meter.snapshot();
    CW_CHECK_MSG(snapshot.integratedValid, "integrated loudness never became valid");
    CW_CHECK_NEAR(snapshot.integratedLufs, -23.0, 0.1);
    CW_CHECK_NEAR(snapshot.momentaryLufs, -23.0, 0.1);
    CW_CHECK_NEAR(snapshot.shortTermLufs, -23.0, 0.1);
}

CW_TEST(loudness_absolute_gate_ignores_silence) {
    // 3 s of programme followed by 5 s of digital black: the integrated value
    // must stay at the programme level because silence is gated out.
    auto programme = makeSine(1000.0, -23.0, 3.0);
    AudioBuffer silence(2, static_cast<core::FrameCount>(kSr * 5.0));

    LoudnessMeter meter;
    meter.prepare(kSr, 2);
    processInBlocks(programme, 480, [&](AudioBufferView& v) { meter.process(v); });
    processInBlocks(silence,   480, [&](AudioBufferView& v) { meter.process(v); });

    const auto snapshot = meter.snapshot();
    CW_CHECK(snapshot.integratedValid);
    CW_CHECK_NEAR(snapshot.integratedLufs, -23.0, 0.2);
}

CW_TEST(loudness_relative_gate_matches_reference) {
    // -23 LUFS for 2 s then -43 LUFS for 2 s. The ungated mean lands near
    // -26 LUFS, putting the relative gate at about -36 LUFS, so the quiet
    // passage must be excluded and the result must stay at programme level.
    auto loud  = makeSine(1000.0, -23.0, 2.0);
    auto quiet = makeSine(1000.0, -43.0, 2.0);

    LoudnessMeter meter;
    meter.prepare(kSr, 2);
    processInBlocks(loud,  512, [&](AudioBufferView& v) { meter.process(v); });
    processInBlocks(quiet, 512, [&](AudioBufferView& v) { meter.process(v); });

    const auto snapshot = meter.snapshot();
    CW_CHECK(snapshot.integratedValid);
    CW_CHECK_NEAR(snapshot.integratedLufs, -23.0, 0.3);
}

CW_TEST(true_peak_exceeds_sample_peak_on_intersample_content) {
    // A full-scale sine at fs/4 offset by 45 degrees has sample peaks well below
    // its true peak; BS.1770-4 expects roughly +3 dBTP here.
    auto buffer = makeSine(kSr / 4.0, 0.0, 0.5, 2, core::kPi / 4.0);
    TruePeakMeter tp;
    tp.prepare(kSr, 2, 4);
    processInBlocks(buffer, 256, [&](AudioBufferView& v) { tp.process(v); });

    const double samplePeakDb = core::gainToDb(buffer.view().peak());
    CW_CHECK_MSG(tp.maxDbtp() > samplePeakDb + 1.5,
                 "true peak did not detect inter-sample overshoot");
    // The underlying sine really does reach full scale between samples.
    CW_CHECK_NEAR(tp.maxDbtp(), 0.0, 0.5);
}

CW_TEST(true_peak_unity_dc_reads_zero_dbtp) {
    AudioBuffer buffer(1, 4096);
    for (core::FrameCount i = 0; i < buffer.frames(); ++i) buffer.channel(0)[i] = 1.0f;
    TruePeakMeter tp;
    tp.prepare(kSr, 1, 4);
    auto view = buffer.view();
    tp.process(view);           // the silence-to-DC step legitimately overshoots
    tp.resetMax();
    tp.process(view);           // steady state must read exactly full scale
    CW_CHECK_NEAR(tp.maxDbtp(), 0.0, 0.05);
}

CW_TEST(loudness_normalizer_respects_peak_ceiling) {
    LoudnessNormalizer normalizer(-16.0);
    // Wants +7 dB to hit target, but only 1 dB of peak headroom is available.
    CW_CHECK_NEAR(normalizer.gainDbFor(-23.0, -2.0, -1.0), 1.0, 1e-9);
    // Plenty of headroom: full correction is applied.
    CW_CHECK_NEAR(normalizer.gainDbFor(-23.0, -20.0, -1.0), 7.0, 1e-9);
}

// ------------------------------------------------------------------- filters

CW_TEST(biquad_peaking_hits_designed_gain) {
    const auto coeffs = BiquadDesign::make(FilterType::Peaking, 1000.0, 2.0, 6.0, kSr);
    CW_CHECK_NEAR(core::gainToDb(coeffs.magnitudeAt(1000.0, kSr)), 6.0, 0.01);
    CW_CHECK_NEAR(core::gainToDb(coeffs.magnitudeAt(50.0, kSr)), 0.0, 0.3);
}

CW_TEST(biquad_lowpass_is_minus_three_db_at_cutoff) {
    const auto coeffs = BiquadDesign::make(FilterType::LowPass, 1000.0, 0.7071067811865476, 0.0, kSr);
    CW_CHECK_NEAR(core::gainToDb(coeffs.magnitudeAt(1000.0, kSr)), -3.01, 0.15);
}

CW_TEST(linkwitz_riley_crossover_sums_flat) {
    LinkwitzRileyCrossover crossover;
    crossover.prepare(kSr, 1);
    crossover.setFrequency(1000.0);

    // A Linkwitz-Riley pair sums to an all-pass, so the recombined magnitude of
    // a sine at the crossover must equal the input magnitude.
    auto input = makeSine(1000.0, -6.0, 1.0, 1);
    AudioBuffer low(1, input.frames()), high(1, input.frames());
    auto inView = input.view(); auto loView = low.view(); auto hiView = high.view();
    crossover.split(inView, loView, hiView);

    double peakSum = 0.0;
    for (core::FrameCount i = static_cast<core::FrameCount>(kSr * 0.5); i < input.frames(); ++i)
        peakSum = std::max(peakSum, std::fabs(static_cast<double>(low.channel(0)[i] + high.channel(0)[i])));

    CW_CHECK_NEAR(core::gainToDb(peakSum), -6.0, 0.3);
}

CW_TEST(parametric_eq_applies_only_enabled_bands) {
    ParametricEq eq;
    eq.prepare(kSr, 2);
    eq.setBand(0, EqBand{ FilterType::Peaking, 1000.0, 1.0, 12.0, false });
    CW_CHECK_NEAR(eq.magnitudeDbAt(1000.0), 0.0, 1e-9);

    eq.setBand(0, EqBand{ FilterType::Peaking, 1000.0, 1.0, 12.0, true });
    CW_CHECK_NEAR(eq.magnitudeDbAt(1000.0), 12.0, 0.05);
}

// ------------------------------------------------------------------ dynamics

CW_TEST(compressor_applies_expected_static_curve) {
    Compressor comp;
    comp.prepare(kSr, 2);
    CompressorSettings settings;
    settings.thresholdDb = -20.0;
    settings.ratio       = 4.0;
    settings.kneeDb      = 0.0;
    settings.attackMs    = 1.0;
    settings.releaseMs   = 50.0;
    settings.detector    = DetectorMode::Peak;
    settings.programRelease = false;
    comp.setSettings(settings);

    // -8 dBFS input, 4:1 above -20 dBFS => 12 dB over => 3 dB over => -17 dBFS.
    auto buffer = makeSine(200.0, -8.0, 2.0);
    processInBlocks(buffer, 256, [&](AudioBufferView& v) { comp.process(v); });

    double peak = 0.0;
    for (core::FrameCount i = static_cast<core::FrameCount>(kSr * 1.5); i < buffer.frames(); ++i)
        peak = std::max(peak, std::fabs(static_cast<double>(buffer.channel(0)[i])));

    CW_CHECK_NEAR(core::gainToDb(peak), -17.0, 0.7);
    CW_CHECK(comp.gainReductionDb() < -8.0);
}

CW_TEST(compressor_below_threshold_is_transparent) {
    Compressor comp;
    comp.prepare(kSr, 2);
    CompressorSettings settings;
    settings.thresholdDb = -10.0;
    settings.ratio       = 4.0;
    settings.kneeDb      = 0.0;
    comp.setSettings(settings);

    auto buffer = makeSine(500.0, -30.0, 1.0);
    processInBlocks(buffer, 256, [&](AudioBufferView& v) { comp.process(v); });

    double peak = 0.0;
    for (core::FrameCount i = static_cast<core::FrameCount>(kSr * 0.5); i < buffer.frames(); ++i)
        peak = std::max(peak, std::fabs(static_cast<double>(buffer.channel(0)[i])));
    CW_CHECK_NEAR(core::gainToDb(peak), -30.0, 0.2);
}

CW_TEST(limiter_never_exceeds_ceiling) {
    Limiter limiter;
    limiter.prepare(kSr, 2);
    LimiterSettings settings;
    settings.ceilingDb   = -1.0;
    settings.lookaheadMs = 2.0;
    settings.releaseMs   = 50.0;
    limiter.setSettings(settings);

    // Loud sine with an abrupt full-scale transient burst in the middle.
    auto buffer = makeSine(440.0, -3.0, 2.0);
    for (core::FrameCount i = 40000; i < 40200; ++i)
        for (core::ChannelIndex c = 0; c < 2; ++c) buffer.channel(c)[i] = 0.999f;

    processInBlocks(buffer, 128, [&](AudioBufferView& v) { limiter.process(v); });

    const double ceiling = core::dbToGain(-1.0);
    double worst = 0.0;
    for (core::ChannelIndex c = 0; c < 2; ++c)
        for (core::FrameCount i = 0; i < buffer.frames(); ++i)
            worst = std::max(worst, std::fabs(static_cast<double>(buffer.channel(c)[i])));

    CW_CHECK_MSG(worst <= ceiling * 1.0001,
                 "limiter output exceeded the ceiling (" + std::to_string(core::gainToDb(worst)) + " dBFS)");
    CW_CHECK(limiter.gainReductionDb() < 0.0);
}

CW_TEST(limiter_leaves_quiet_material_untouched) {
    Limiter limiter;
    limiter.prepare(kSr, 2);
    LimiterSettings settings;
    settings.ceilingDb = -1.0;
    settings.kneeDb    = 1.0;
    limiter.setSettings(settings);

    auto input = makeSine(440.0, -12.0, 0.5);
    auto copy  = input;
    processInBlocks(input, 128, [&](AudioBufferView& v) { limiter.process(v); });

    const auto latency = limiter.latencyFrames();
    double maxError = 0.0;
    for (core::FrameCount i = latency; i < input.frames(); ++i)
        maxError = std::max(maxError,
                            std::fabs(static_cast<double>(input.channel(0)[i] - copy.channel(0)[i - latency])));
    CW_CHECK_MSG(maxError < 1e-4, "limiter altered material below the knee");
}

CW_TEST(noise_gate_closes_on_silence_and_opens_on_signal) {
    NoiseGate gate;
    gate.prepare(kSr, 2);
    GateSettings settings;
    settings.thresholdDb = -40.0;
    settings.rangeDb     = -60.0;
    settings.holdMs      = 10.0;
    settings.releaseMs   = 20.0;
    gate.setSettings(settings);

    auto loud = makeSine(300.0, -12.0, 0.5);
    processInBlocks(loud, 256, [&](AudioBufferView& v) { gate.process(v); });
    CW_CHECK_MSG(gate.open(), "gate stayed closed on loud programme");

    AudioBuffer quiet(2, static_cast<core::FrameCount>(kSr * 0.5));
    processInBlocks(quiet, 256, [&](AudioBufferView& v) { gate.process(v); });
    CW_CHECK_MSG(!gate.open(), "gate stayed open on silence");
}

CW_TEST(agc_pulls_quiet_source_towards_target) {
    Agc agc;
    agc.prepare(kSr, 2);
    AgcSettings settings;
    settings.targetDb  = -18.0;
    settings.maxGainDb = 20.0;
    settings.attackMs  = 100.0;
    settings.releaseMs = 300.0;
    agc.setSettings(settings);

    auto buffer = makeSine(400.0, -34.0, 6.0);
    processInBlocks(buffer, 512, [&](AudioBufferView& v) { agc.process(v); });

    double peak = 0.0;
    for (core::FrameCount i = static_cast<core::FrameCount>(kSr * 5.0); i < buffer.frames(); ++i)
        peak = std::max(peak, std::fabs(static_cast<double>(buffer.channel(0)[i])));
    CW_CHECK_MSG(core::gainToDb(peak) > -26.0, "AGC failed to raise a quiet source");
    CW_CHECK(agc.currentGainDb() > 4.0);
}

// -------------------------------------------------------------------- stereo

CW_TEST(stereo_enhancer_reports_correlation) {
    StereoEnhancer enhancer;
    enhancer.prepare(kSr, 2);
    StereoEnhancerSettings settings;
    settings.widthPercent = 100.0;
    settings.bassMonoHz   = 0.0;
    enhancer.setSettings(settings);

    auto mono = makeSine(500.0, -12.0, 1.0);
    processInBlocks(mono, 256, [&](AudioBufferView& v) { enhancer.process(v); });
    CW_CHECK_NEAR(enhancer.correlation(), 1.0, 0.05);

    // Now invert one channel: correlation must swing negative.
    auto outOfPhase = makeSine(500.0, -12.0, 1.0);
    for (core::FrameCount i = 0; i < outOfPhase.frames(); ++i)
        outOfPhase.channel(1)[i] = -outOfPhase.channel(1)[i];
    StereoEnhancer other;
    other.prepare(kSr, 2);
    other.setSettings(settings);
    processInBlocks(outOfPhase, 256, [&](AudioBufferView& v) { other.process(v); });
    CW_CHECK(other.correlation() < -0.8);
}

CW_TEST(stereo_enhancer_mono_width_collapses_image) {
    StereoEnhancer enhancer;
    enhancer.prepare(kSr, 2);
    StereoEnhancerSettings settings;
    settings.widthPercent  = 0.0;
    settings.bassMonoHz    = 0.0;
    settings.monoCompatible = false;
    enhancer.setSettings(settings);

    AudioBuffer buffer(2, 96000);
    for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
        buffer.channel(0)[i] =  0.5f;
        buffer.channel(1)[i] = -0.5f;
    }
    processInBlocks(buffer, 480, [&](AudioBufferView& v) { enhancer.process(v); });

    // Fully mono: L and R converge on the mid signal, which is zero here.
    CW_CHECK_NEAR(buffer.channel(0)[95000], buffer.channel(1)[95000], 1e-3);
    CW_CHECK_NEAR(buffer.channel(0)[95000], 0.0f, 1e-3);
}

// ---------------------------------------------------------------- multiband

CW_TEST(multiband_recombination_is_unity_when_bypassed) {
    MultibandCompressor mb;
    mb.prepare(kSr, 2, 512);
    mb.setBandCount(4);
    for (std::size_t b = 0; b < MultibandCompressor::kMaxBands; ++b) {
        MultibandBandSettings s = mb.bandSettings(b);
        s.enabled = false;
        s.outputGainDb = 0.0;
        mb.setBandSettings(b, s);
    }

    auto input = makeSine(1000.0, -12.0, 1.0);
    processInBlocks(input, 512, [&](AudioBufferView& v) { mb.process(v); });

    double peak = 0.0;
    for (core::FrameCount i = static_cast<core::FrameCount>(kSr * 0.5); i < input.frames(); ++i)
        peak = std::max(peak, std::fabs(static_cast<double>(input.channel(0)[i])));
    CW_CHECK_NEAR(core::gainToDb(peak), -12.0, 0.5);
}

// ------------------------------------------------------------------ analyzer

CW_TEST(spectrum_analyzer_locates_tone) {
    SpectrumAnalyzer analyzer;
    AnalyzerSettings settings;
    settings.fftSize = 4096;
    settings.window  = WindowType::Hann;
    analyzer.prepare(kSr, 2, settings);

    auto buffer = makeSine(1000.0, -6.0, 1.0);
    processInBlocks(buffer, 512, [&](AudioBufferView& v) { analyzer.push(v); });
    analyzer.update(0.05);

    const auto bands = analyzer.bands();
    CW_CHECK(!bands.empty());

    std::size_t loudest = 0;
    for (std::size_t i = 1; i < bands.size(); ++i)
        if (bands[i].levelDb > bands[loudest].levelDb) loudest = i;

    CW_CHECK_MSG(bands[loudest].lowHz <= 1000.0 && bands[loudest].highHz >= 1000.0,
                 "loudest band did not contain the 1 kHz test tone");
}

CW_TEST(oscilloscope_captures_recent_window) {
    Oscilloscope scope;
    scope.prepare(kSr, 2, 20.0);
    auto buffer = makeSine(100.0, -6.0, 0.2);
    processInBlocks(buffer, 256, [&](AudioBufferView& v) { scope.push(v); });

    std::vector<std::vector<float>> captured;
    scope.capture(captured);
    CW_CHECK_EQ(captured.size(), static_cast<std::size_t>(2));
    CW_CHECK_EQ(captured[0].size(), scope.windowSamples());

    float peak = 0.0f;
    for (float v : captured[0]) peak = std::max(peak, std::fabs(v));
    CW_CHECK_NEAR(core::gainToDb(peak), -6.0, 0.5);
}

// ---------------------------------------------------------- broadcast chain

CW_TEST(broadcast_processor_holds_its_ceiling) {
    BroadcastProcessor processor;
    ProcessContext context{ kSr, 2, 512, 0 };
    processor.prepare(context);
    processor.applyPreset(BroadcastProcessorPreset::fmProcessing());

    auto buffer = makeSine(440.0, -6.0, 3.0);
    processInBlocks(buffer, 512, [&](AudioBufferView& v) { processor.process(v); });

    const double ceiling = core::dbToGain(processor.preset().maximizer.ceilingDb);
    double peak = 0.0;
    for (core::ChannelIndex c = 0; c < 2; ++c)
        for (core::FrameCount i = 0; i < buffer.frames(); ++i)
            peak = std::max(peak, std::fabs(static_cast<double>(buffer.channel(c)[i])));

    CW_CHECK_MSG(peak <= ceiling * 1.001, "FM chain exceeded its output ceiling");

    const auto loudness = processor.loudness();
    CW_CHECK(loudness.momentaryLufs > -40.0);
}

CW_TEST(broadcast_presets_are_distinct_and_valid) {
    const auto presets = { BroadcastProcessorPreset::fmProcessing(),
                           BroadcastProcessorPreset::dabProcessing(),
                           BroadcastProcessorPreset::streamingProcessing(),
                           BroadcastProcessorPreset::podcastProcessing(),
                           BroadcastProcessorPreset::transparent() };
    for (const auto& preset : presets) {
        CW_CHECK(!preset.name.empty());
        CW_CHECK(preset.bandCount >= 2 && preset.bandCount <= MultibandCompressor::kMaxBands);
        CW_CHECK(preset.ceilingDbtp <= 0.0);
        CW_CHECK(preset.targetLufs < 0.0);
    }
}

CW_TEST(dsp_chain_orders_and_reports_latency) {
    struct GainModule final : IDspModule {
        explicit GainModule(std::string id, float gain) : id_(std::move(id)), gain_(gain) {}
        [[nodiscard]] std::string identifier() const override { return id_; }
        [[nodiscard]] std::string displayName() const override { return id_; }
        void prepare(const ProcessContext&) override {}
        void reset() override {}
        void process(AudioBufferView& buffer) override { buffer.applyGain(gain_); }
        [[nodiscard]] core::FrameCount latencyFrames() const override { return 64; }
        std::string id_;
        float       gain_;
    };

    DspChain chain;
    chain.prepare(ProcessContext{ kSr, 2, 512, 0 });
    chain.add(std::make_shared<GainModule>("a", 0.5f));
    chain.add(std::make_shared<GainModule>("b", 0.5f));

    CW_CHECK_EQ(chain.size(), static_cast<std::size_t>(2));
    CW_CHECK_EQ(chain.latencyFrames(), static_cast<core::FrameCount>(128));

    AudioBuffer buffer(2, 64);
    for (core::FrameCount i = 0; i < buffer.frames(); ++i) buffer.channel(0)[i] = 1.0f;
    auto view = buffer.view();
    chain.process(view);
    CW_CHECK_NEAR(buffer.channel(0)[0], 0.25f, 1e-6);

    chain.at(1)->setBypassed(true);
    CW_CHECK_EQ(chain.latencyFrames(), static_cast<core::FrameCount>(64));
    CW_CHECK(chain.remove("a"));
    CW_CHECK_EQ(chain.size(), static_cast<std::size_t>(1));
}

int main(int argc, char** argv) {
    std::printf("CarrierWave DSP test suite\n");
    return cwtest::run(argc > 1 ? argv[1] : nullptr);
}
