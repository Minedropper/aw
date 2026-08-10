// CarrierWave Engine - sources, playout decks, mixer, routing and automation
#pragma once

#include "cw/core/EventBus.hpp"
#include "cw/core/Types.hpp"
#include "cw/dsp/AudioBuffer.hpp"
#include "cw/dsp/DspChain.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cw::engine {

using core::FrameCount;
using core::TransportState;
using dsp::AudioBuffer;
using dsp::AudioBufferView;

/// Anything that can supply audio to a deck: a decoded file, a live input, a
/// network receiver or a plugin-provided generator.
class ISampleSource {
public:
    virtual ~ISampleSource() = default;

    [[nodiscard]] virtual core::SampleRate   sampleRate() const = 0;
    [[nodiscard]] virtual core::ChannelIndex channels() const = 0;
    /// Total length in frames, or 0 for an endless source (live input).
    [[nodiscard]] virtual core::SampleIndex  lengthFrames() const = 0;

    /// Fills `buffer` and returns the number of frames actually produced.
    /// Returning fewer frames than requested signals end of stream.
    virtual FrameCount read(AudioBufferView& buffer) = 0;

    virtual bool seek(core::SampleIndex frame) = 0;
    [[nodiscard]] virtual core::SampleIndex position() const = 0;
    [[nodiscard]] virtual std::string describe() const = 0;
};

/// Uncompressed WAV/RF64 reader supporting PCM 16/24/32 bit and IEEE float.
///
/// Built in rather than delegated to FFmpeg because carts, jingles and beds are
/// almost always uncompressed, and playout must never depend on an optional
/// component for its most common file type.
class WavFileSource final : public ISampleSource {
public:
    explicit WavFileSource(const std::filesystem::path& path);
    ~WavFileSource() override;

    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] const std::string& error() const noexcept { return error_; }

    [[nodiscard]] core::SampleRate   sampleRate() const override { return sampleRate_; }
    [[nodiscard]] core::ChannelIndex channels() const override { return channels_; }
    [[nodiscard]] core::SampleIndex  lengthFrames() const override { return lengthFrames_; }

    FrameCount read(AudioBufferView& buffer) override;
    bool       seek(core::SampleIndex frame) override;
    [[nodiscard]] core::SampleIndex position() const override { return position_; }
    [[nodiscard]] std::string describe() const override { return path_.string(); }

    /// Writes a WAV file from planar float data. Used by the recorder and tests.
    static bool write(const std::filesystem::path& path, const AudioBuffer& audio,
                      core::SampleRate sampleRate, int bitsPerSample = 24);

private:
    std::filesystem::path path_;
    void*                 file_{nullptr};
    core::SampleRate      sampleRate_{48000.0};
    core::ChannelIndex    channels_{2};
    core::SampleIndex     lengthFrames_{0};
    core::SampleIndex     position_{0};
    std::uint64_t         dataOffset_{0};
    int                   bitsPerSample_{16};
    bool                  isFloat_{false};
    bool                  valid_{false};
    std::string           error_;
    std::vector<std::uint8_t> scratch_;
};

/// Endless silence. Used as the safe fallback so a deck always has a source.
class SilenceSource final : public ISampleSource {
public:
    SilenceSource(core::SampleRate sr, core::ChannelIndex channels) : sr_(sr), channels_(channels) {}
    [[nodiscard]] core::SampleRate   sampleRate() const override { return sr_; }
    [[nodiscard]] core::ChannelIndex channels() const override { return channels_; }
    [[nodiscard]] core::SampleIndex  lengthFrames() const override { return 0; }
    FrameCount read(AudioBufferView& buffer) override {
        buffer.clear();
        position_ += buffer.frames();
        return buffer.frames();
    }
    bool seek(core::SampleIndex frame) override { position_ = frame; return true; }
    [[nodiscard]] core::SampleIndex position() const override { return position_; }
    [[nodiscard]] std::string describe() const override { return "silence"; }
private:
    core::SampleRate   sr_;
    core::ChannelIndex channels_;
    core::SampleIndex  position_{0};
};

/// Reference tone generator for line-up and for the emergency fallback bed.
class ToneSource final : public ISampleSource {
public:
    ToneSource(core::SampleRate sr, core::ChannelIndex channels, double frequency, double levelDb)
        : sr_(sr), channels_(channels), frequency_(frequency), gain_(core::dbToGain(levelDb)) {}
    [[nodiscard]] core::SampleRate   sampleRate() const override { return sr_; }
    [[nodiscard]] core::ChannelIndex channels() const override { return channels_; }
    [[nodiscard]] core::SampleIndex  lengthFrames() const override { return 0; }
    FrameCount read(AudioBufferView& buffer) override;
    bool seek(core::SampleIndex frame) override { position_ = frame; return true; }
    [[nodiscard]] core::SampleIndex position() const override { return position_; }
    [[nodiscard]] std::string describe() const override { return "tone"; }
private:
    core::SampleRate   sr_;
    core::ChannelIndex channels_;
    double             frequency_;
    double             gain_;
    double             phase_{0.0};
    core::SampleIndex  position_{0};
};

/// Events published by the engine.
struct DeckStateChangedEvent { int deck{0}; TransportState state{TransportState::Stopped}; std::string item; };
struct DeckNearEndEvent      { int deck{0}; double remainingSeconds{0.0}; };
struct DeadAirEvent          { double seconds{0.0}; bool recovered{false}; };
struct ItemStartedEvent      { int deck{0}; core::EntityId mediaId{core::kNoEntity}; std::string title; std::string artist; };

/// Cue and fade information attached to a loaded item.
struct DeckCue {
    core::EntityId mediaId{core::kNoEntity};
    std::string    title;
    std::string    artist;
    std::int64_t   cueInMs{0};
    std::int64_t   cueOutMs{0};
    std::int64_t   fadeInMs{0};
    std::int64_t   fadeOutMs{0};
    std::int64_t   introMs{0};
    std::int64_t   outroMs{0};
    double         gainDb{0.0};
};

/// A single playout deck: transport, cue handling, fades and gain.
class PlayoutDeck {
public:
    PlayoutDeck(int index, core::EventBus& bus) : index_(index), bus_(bus) {}

    void prepare(core::SampleRate sampleRate, core::ChannelIndex channels, FrameCount maxFrames);

    /// Loads a source and its cue metadata. The deck seeks to the cue-in point.
    void load(std::shared_ptr<ISampleSource> source, const DeckCue& cue);
    void unload();

    void play();
    void pause();
    void stop();
    /// Starts a fade to silence over `ms`, then stops. Used by the fade button
    /// and by the transition engine.
    void fadeOut(double ms);

    void setGainDb(double db) noexcept { targetGain_.store(core::dbToGain(db), std::memory_order_relaxed); }
    [[nodiscard]] double gainDb() const noexcept { return core::gainToDb(targetGain_.load()); }

    /// Audio thread: renders into `buffer` (additive when `add` is true).
    void process(AudioBufferView& buffer, bool add);

    [[nodiscard]] TransportState state() const noexcept { return state_.load(std::memory_order_acquire); }
    [[nodiscard]] double positionSeconds() const;
    [[nodiscard]] double remainingSeconds() const;
    [[nodiscard]] double durationSeconds() const;
    [[nodiscard]] const DeckCue& cue() const noexcept { return cue_; }
    [[nodiscard]] int index() const noexcept { return index_; }
    [[nodiscard]] bool loaded() const;

    /// True once the deck has entered its outro, i.e. the next item may start.
    [[nodiscard]] bool inOutro() const;

private:
    void setState(TransportState state);

    int                             index_;
    core::EventBus&                 bus_;
    std::shared_ptr<ISampleSource>  source_;
    DeckCue                         cue_{};
    mutable std::mutex              mutex_;

    AudioBuffer                     scratch_;
    core::SampleRate                sampleRate_{48000.0};
    core::ChannelIndex              channels_{2};

    std::atomic<TransportState>     state_{TransportState::Stopped};
    std::atomic<double>             targetGain_{1.0};
    double                          currentGain_{1.0};
    double                          fadeGain_{1.0};
    double                          fadeStep_{0.0};
    bool                            fading_{false};
    std::atomic<std::uint64_t>      positionFrames_{0};
    core::SampleIndex               cueInFrames_{0};
    core::SampleIndex               cueOutFrames_{0};
    bool                            nearEndSignalled_{false};
};

/// One mixer channel: a source, gain, pan, mute/solo and its own insert chain.
struct MixerChannelSettings {
    std::string name;
    double gainDb{0.0};
    double pan{0.0};       ///< -1 = hard left, +1 = hard right
    bool   mute{false};
    bool   solo{false};
    bool   toProgram{true};
    bool   toCue{false};
    bool   toRecord{true};
};

/// Broadcast mixer with program, cue and record buses.
class Mixer {
public:
    void prepare(core::SampleRate sampleRate, core::ChannelIndex channels, FrameCount maxFrames);

    int  addChannel(const MixerChannelSettings& settings, std::shared_ptr<ISampleSource> source);
    int  addDeckChannel(const MixerChannelSettings& settings, PlayoutDeck* deck);
    void removeChannel(int channelId);

    void setChannelSettings(int channelId, const MixerChannelSettings& settings);
    [[nodiscard]] MixerChannelSettings channelSettings(int channelId) const;
    [[nodiscard]] std::size_t channelCount() const;

    /// Renders the program bus. Cue and record buses are available afterwards.
    void process(AudioBufferView& program);

    [[nodiscard]] AudioBufferView cueBus(FrameCount frames);
    [[nodiscard]] AudioBufferView recordBus(FrameCount frames);
    [[nodiscard]] double channelPeak(int channelId) const;

private:
    struct Channel {
        int                            id{0};
        MixerChannelSettings           settings;
        std::shared_ptr<ISampleSource> source;
        PlayoutDeck*                   deck{nullptr};
        double                         appliedGain{1.0};
        std::atomic<double>            peak{0.0};
    };

    mutable std::mutex                     mutex_;
    std::vector<std::unique_ptr<Channel>>  channels_;
    int                                    nextId_{1};
    AudioBuffer                            scratch_, cue_, record_;
    core::SampleRate                       sampleRate_{48000.0};
    core::ChannelIndex                     channelWidth_{2};
};

/// N x M routing matrix with per-crosspoint gain, driving the visual signal flow
/// editor. Crosspoints are smoothed so patching on air is click-free.
class RoutingMatrix {
public:
    void resize(std::size_t sources, std::size_t destinations);
    void setGainDb(std::size_t source, std::size_t destination, double db);
    [[nodiscard]] double gainDb(std::size_t source, std::size_t destination) const;
    void setConnected(std::size_t source, std::size_t destination, bool connected);
    [[nodiscard]] bool connected(std::size_t source, std::size_t destination) const;

    /// Mixes `sources` into `destinations` applying the current crosspoints.
    void process(const std::vector<AudioBufferView>& sources,
                 std::vector<AudioBufferView>& destinations);

    [[nodiscard]] std::size_t sourceCount() const noexcept { return sources_; }
    [[nodiscard]] std::size_t destinationCount() const noexcept { return destinations_; }

private:
    struct Crosspoint { double target{0.0}; double current{0.0}; };
    std::size_t             sources_{0};
    std::size_t             destinations_{0};
    std::vector<Crosspoint> grid_;
    mutable std::mutex      mutex_;
};

/// Watches the program bus and raises an alarm when the station falls silent.
class DeadAirDetector {
public:
    void prepare(core::SampleRate sampleRate, double thresholdDb = -50.0,
                 double triggerSeconds = 4.0);

    /// Audio thread safe. Returns true on the block where dead air is declared.
    bool process(const AudioBufferView& buffer) noexcept;

    [[nodiscard]] bool     alarming() const noexcept { return alarming_.load(std::memory_order_acquire); }
    [[nodiscard]] double   silentSeconds() const noexcept;
    void reset() noexcept;

private:
    core::SampleRate  sampleRate_{48000.0};
    double            threshold_{0.003};
    std::uint64_t     triggerFrames_{192000};
    std::atomic<std::uint64_t> silentFrames_{0};
    std::atomic<bool> alarming_{false};
};

} // namespace cw::engine
