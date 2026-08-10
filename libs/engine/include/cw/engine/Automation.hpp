// CarrierWave Engine - automation, transitions and station supervision
#pragma once

#include "cw/db/Repositories.hpp"
#include "cw/engine/AudioEngine.hpp"
#include "cw/sched/Scheduler.hpp"

#include <array>
#include <functional>
#include <memory>

namespace cw::engine {

enum class AutomationMode : std::uint8_t {
    Off,          ///< manual only, decks are driven by the operator
    LiveAssist,   ///< log is loaded and cued, the presenter fires each item
    Automatic,    ///< the log runs itself
    Emergency     ///< the fallback rotation is on air
};

struct TransitionSettings {
    double crossfadeMs      = 2500.0;
    double minCrossfadeMs   = 250.0;
    bool   useIntroOutro    = true;   ///< start the next item at the outro marker
    bool   beatAlign        = true;   ///< snap the overlap to the next beat when BPM is known
    double loudnessMatchLu  = 1.0;    ///< tolerated loudness step between items
    bool   duckOnOverlap    = true;   ///< dip the outgoing item under the incoming intro
};

struct AutomationStatus {
    AutomationMode mode{AutomationMode::Off};
    std::string    currentTitle;
    std::string    currentArtist;
    std::string    nextTitle;
    double         remainingSeconds{0.0};
    double         driftSeconds{0.0};
    int            activeDeck{0};
    std::size_t    queuedItems{0};
    bool           deadAir{false};
};

/// Drives the playout decks from the schedule log.
///
/// Two decks alternate. The engine looks ahead one item so the next file is
/// always open and cued before it is needed - the single most important
/// property of a playout system, because a disk stall at the transition is
/// what puts a station off air.
class AutomationEngine {
public:
    AutomationEngine(core::EventBus& bus, db::ScheduleRepository& schedule,
                     db::MediaRepository& media, db::HistoryRepository& history);

    void prepare(core::SampleRate sampleRate, core::ChannelIndex channels, FrameCount maxFrames);

    void setStation(db::EntityId stationId) noexcept { stationId_ = stationId; }
    void setMode(AutomationMode mode);
    [[nodiscard]] AutomationMode mode() const noexcept { return mode_; }

    void setTransitionSettings(const TransitionSettings& settings) { transitions_ = settings; }
    [[nodiscard]] const TransitionSettings& transitionSettings() const noexcept { return transitions_; }

    /// Supplies the fallback rotation used when the log runs dry or a file is
    /// missing. Returning nullptr forces the emergency bed.
    void setFallbackProvider(std::function<std::shared_ptr<ISampleSource>(DeckCue&)> provider) {
        fallbackProvider_ = std::move(provider);
    }

    /// Refills the internal queue from the schedule and cues the next item.
    void refillQueue();

    /// Starts the log. In live-assist mode this only cues the first item.
    void start();
    void stop();

    /// Fires the next item immediately (the presenter START button, or the
    /// automatic transition when the outgoing deck reaches its outro).
    void next();

    /// Audio thread: renders both decks into `buffer`.
    void process(AudioBufferView& buffer);

    /// Control thread: called regularly (10 Hz is plenty) to advance the log,
    /// handle transitions and recover from failures.
    void tick();

    [[nodiscard]] AutomationStatus status() const;
    [[nodiscard]] PlayoutDeck& deck(int index) { return *decks_[static_cast<std::size_t>(index & 1)]; }

    /// Injects an item ahead of the log - used by news, emergency messages and
    /// the operator INSERT action.
    void insertNow(const db::MediaItem& item);

private:
    [[nodiscard]] std::shared_ptr<ISampleSource> openSource(const db::MediaItem& item,
                                                            std::string& error) const;
    [[nodiscard]] DeckCue cueFor(const db::MediaItem& item) const;
    void loadNextIntoIdleDeck();
    /// Opens the next scheduled file ahead of time, independently of deck state.
    void prefetchNext();
    /// Hands the prefetched file to the idle deck once it is free.
    void attachPendingToIdleDeck();
    void beginTransition();
    void recordPlay(const db::MediaItem& item);
    [[nodiscard]] double crossfadeMsFor(const db::MediaItem& outgoing,
                                        const db::MediaItem& incoming) const;

    core::EventBus&          bus_;
    db::ScheduleRepository&  schedule_;
    db::MediaRepository&     media_;
    db::HistoryRepository&   history_;
    db::EntityId             stationId_{db::kNoEntity};

    std::array<std::unique_ptr<PlayoutDeck>, 2> decks_;
    int                      activeDeck_{0};
    AutomationMode           mode_{AutomationMode::Off};
    TransitionSettings       transitions_{};

    std::vector<db::ScheduleEntry> queue_;
    std::optional<db::MediaItem>   currentItem_;
    std::optional<db::MediaItem>   nextItem_;
    db::EntityId                   currentHistoryId_{db::kNoEntity};
    std::function<std::shared_ptr<ISampleSource>(DeckCue&)> fallbackProvider_;

    // Prefetched but not yet handed to a deck.
    std::shared_ptr<ISampleSource> pendingSource_;
    std::optional<db::MediaItem>   pendingItem_;
    db::EntityId                   pendingEntryId_{db::kNoEntity};

    core::SampleRate   sampleRate_{48000.0};
    core::ChannelIndex channels_{2};
    FrameCount         maxFrames_{1024};
    mutable std::mutex mutex_;
    bool               transitionArmed_{false};
    int                consecutiveFailures_{0};
};

/// Ties the whole air chain together: automation, mixer, on-air processing,
/// dead-air supervision and the record bus.
class StationEngine {
public:
    StationEngine(core::EventBus& bus, AutomationEngine& automation);

    void prepare(const core::AudioFormat& format);

    /// The single call the audio device driver makes. Everything downstream of
    /// this - processing, metering, streaming taps - happens here.
    void processBlock(AudioBufferView& output);

    [[nodiscard]] Mixer&              mixer() noexcept { return mixer_; }
    [[nodiscard]] RoutingMatrix&      routing() noexcept { return routing_; }
    [[nodiscard]] dsp::BroadcastProcessor& processor() noexcept { return processor_; }
    [[nodiscard]] DeadAirDetector&    deadAir() noexcept { return deadAir_; }

    /// Snapshot for the station health dashboard.
    struct Health {
        double   programPeakDb{-200.0};
        double   momentaryLufs{-70.0};
        double   integratedLufs{-70.0};
        double   truePeakDbtp{-200.0};
        double   correlation{1.0};
        double   limiterReductionDb{0.0};
        bool     deadAir{false};
        double   silentSeconds{0.0};
        std::uint64_t blocksProcessed{0};
        double   peakBlockMicros{0.0};
        double   averageBlockMicros{0.0};
    };
    [[nodiscard]] Health health() const;

private:
    core::EventBus&          bus_;
    AutomationEngine&        automation_;
    Mixer                    mixer_;
    RoutingMatrix            routing_;
    dsp::BroadcastProcessor  processor_;
    DeadAirDetector          deadAir_;
    core::AudioFormat        format_{};
    AudioBuffer              automationBuffer_;

    std::atomic<double>        programPeak_{0.0};
    std::atomic<std::uint64_t> blocks_{0};
    std::atomic<double>        peakMicros_{0.0};
    std::atomic<double>        totalMicros_{0.0};
};

} // namespace cw::engine
