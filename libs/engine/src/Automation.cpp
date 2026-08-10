#include "cw/engine/Automation.hpp"

#include "cw/core/Application.hpp"
#include "cw/core/Logger.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace cw::engine {

AutomationEngine::AutomationEngine(core::EventBus& bus, db::ScheduleRepository& schedule,
                                   db::MediaRepository& media, db::HistoryRepository& history)
    : bus_(bus), schedule_(schedule), media_(media), history_(history) {
    decks_[0] = std::make_unique<PlayoutDeck>(0, bus_);
    decks_[1] = std::make_unique<PlayoutDeck>(1, bus_);
}

void AutomationEngine::prepare(core::SampleRate sampleRate, core::ChannelIndex channels,
                               FrameCount maxFrames) {
    sampleRate_ = sampleRate;
    channels_   = channels;
    maxFrames_  = maxFrames;
    for (auto& deck : decks_) deck->prepare(sampleRate, channels, maxFrames);
}

void AutomationEngine::setMode(AutomationMode mode) {
    std::lock_guard lock(mutex_);
    if (mode_ == mode) return;
    mode_ = mode;
    CW_LOG_INFO("automation", "mode changed to {}", static_cast<int>(mode));
}

std::shared_ptr<ISampleSource> AutomationEngine::openSource(const db::MediaItem& item,
                                                            std::string& error) const {
    auto source = std::make_shared<WavFileSource>(item.path);
    if (!source->valid()) {
        error = source->error();
        return nullptr;
    }
    return source;
}

DeckCue AutomationEngine::cueFor(const db::MediaItem& item) const {
    DeckCue cue;
    cue.mediaId   = item.id;
    cue.title     = item.title;
    cue.artist    = item.artist;
    cue.cueInMs   = item.cueInMs;
    cue.cueOutMs  = item.cueOutMs > 0 ? item.cueOutMs : item.durationMs;
    cue.fadeInMs  = item.fadeInMs;
    cue.fadeOutMs = item.fadeOutMs;
    cue.introMs   = item.introMs;
    cue.outroMs   = item.outroMs;

    // Automatic loudness matching: every item is trimmed towards the station
    // target using its measured integrated loudness, so no operator has to
    // ride the fader between a 1970s master and a modern one.
    cue.gainDb = item.gainDb;
    return cue;
}

double AutomationEngine::crossfadeMsFor(const db::MediaItem& outgoing,
                                        const db::MediaItem& incoming) const {
    double ms = transitions_.crossfadeMs;

    if (transitions_.useIntroOutro && outgoing.outroMs > 0)
        ms = std::min<double>(ms, static_cast<double>(outgoing.outroMs));
    if (incoming.introMs > 0)
        ms = std::min<double>(ms, static_cast<double>(incoming.introMs) + transitions_.minCrossfadeMs);

    // Beat alignment: round the overlap to a whole number of beats of the
    // outgoing track so the transition lands musically rather than arbitrarily.
    if (transitions_.beatAlign && outgoing.bpm > 40.0 && incoming.bpm > 40.0) {
        const double beatMs  = 60000.0 / outgoing.bpm;
        const double beats   = std::round(ms / beatMs);
        if (beats >= 1.0) ms = beats * beatMs;
    }
    return std::clamp(ms, transitions_.minCrossfadeMs, 12000.0);
}

void AutomationEngine::refillQueue() {
    std::lock_guard lock(mutex_);
    if (stationId_ == db::kNoEntity) return;

    queue_ = schedule_.pending(stationId_, 64);
    if (queue_.empty()) {
        CW_LOG_WARN("automation", "schedule is empty - fallback rotation will be used");
    }
}

void AutomationEngine::prefetchNext() {
    // Resolve and open the next item as soon as one is known, independently of
    // whether a deck is free to receive it. Opening the file is the slow,
    // failure-prone part - a network share hiccup or a cold disk - so it must
    // never happen at the moment the item is needed.
    if (pendingSource_) return;

    while (!queue_.empty()) {
        const auto entry = queue_.front();
        queue_.erase(queue_.begin());
        if (entry.mediaId == db::kNoEntity) continue;

        auto item = media_.byId(entry.mediaId);
        if (!item) {
            CW_LOG_ERROR("automation", "scheduled media {} no longer exists", entry.mediaId);
            schedule_.markState(entry.id, "error");
            continue;
        }

        std::string error;
        auto source = openSource(*item, error);
        if (!source) {
            // Automatic content recovery: skip the broken item, log it loudly
            // and keep moving. Silence is never an acceptable answer.
            CW_LOG_ERROR("automation", "cannot open {}: {}", item->path, error);
            schedule_.markState(entry.id, "error");
            bus_.post(core::HealthAlertEvent{ core::HealthAlertEvent::Severity::Warning,
                                              "automation",
                                              "skipped unplayable item: " + item->path });
            if (++consecutiveFailures_ >= 5) {
                CW_LOG_CRIT("automation", "five consecutive load failures - entering emergency mode");
                mode_ = AutomationMode::Emergency;
                return;
            }
            continue;
        }

        consecutiveFailures_ = 0;
        pendingSource_  = std::move(source);
        pendingItem_    = item;
        pendingEntryId_ = entry.id;
        nextItem_       = item;
        return;
    }
}

void AutomationEngine::attachPendingToIdleDeck() {
    const int idle = activeDeck_ ^ 1;
    auto& deck = *decks_[static_cast<std::size_t>(idle)];

    // Deck states carry the whole story, so they are the only thing consulted
    // here. Playing and Ending mean the deck is in use. Cueing means it already
    // holds the next item, ready to fire - overwriting that would mark the item
    // cued in the log and then silently skip it. Anything else is stale and may
    // be replaced.
    const auto state = deck.state();
    if (state == TransportState::Playing || state == TransportState::Ending ||
        state == TransportState::Cueing)
        return;

    if (pendingSource_ && pendingItem_) {
        deck.load(pendingSource_, cueFor(*pendingItem_));
        if (pendingEntryId_ != db::kNoEntity) schedule_.markState(pendingEntryId_, "cued");
        nextItem_ = pendingItem_;
        pendingSource_.reset();
        pendingItem_.reset();
        pendingEntryId_ = db::kNoEntity;
        return;
    }

    // Nothing left in the log: fall back rather than let the deck sit empty.
    if (fallbackProvider_ && !deck.loaded()) {
        DeckCue cue;
        if (auto source = fallbackProvider_(cue)) {
            deck.load(source, cue);
            CW_LOG_WARN("automation", "loaded fallback content into deck {}", idle);
        }
    }
}

void AutomationEngine::loadNextIntoIdleDeck() {
    prefetchNext();
    attachPendingToIdleDeck();
}

void AutomationEngine::start() {
    {
        std::lock_guard lock(mutex_);
        if (queue_.empty()) {
            // Refill without recursing into the mutex.
            if (stationId_ != db::kNoEntity) queue_ = schedule_.pending(stationId_, 64);
        }
        loadNextIntoIdleDeck();
        activeDeck_ ^= 1;
    }
    if (mode_ == AutomationMode::Automatic || mode_ == AutomationMode::Emergency) {
        std::lock_guard lock(mutex_);
        auto& deck = *decks_[static_cast<std::size_t>(activeDeck_)];
        deck.play();
        currentItem_ = nextItem_;
        nextItem_.reset();
        if (currentItem_) recordPlay(*currentItem_);
        loadNextIntoIdleDeck();
    }
}

void AutomationEngine::stop() {
    std::lock_guard lock(mutex_);
    for (auto& deck : decks_) deck->stop();
    currentHistoryId_ = db::kNoEntity;
}

void AutomationEngine::next() {
    std::lock_guard lock(mutex_);
    beginTransition();
}

void AutomationEngine::beginTransition() {
    auto& outgoing = *decks_[static_cast<std::size_t>(activeDeck_)];
    auto& incoming = *decks_[static_cast<std::size_t>(activeDeck_ ^ 1)];

    // Last chance to fill the incoming deck. Switching onto an empty deck is
    // how a playout system produces dead air, so it is refused outright: the
    // outgoing item keeps running, or the fallback is loaded, and the next tick
    // tries again.
    if (!incoming.loaded()) {
        prefetchNext();
        attachPendingToIdleDeck();
        if (!incoming.loaded()) {
            CW_LOG_WARN("automation", "transition deferred: nothing is cued");
            return;
        }
    }

    double crossfade = transitions_.crossfadeMs;
    if (currentItem_ && nextItem_) crossfade = crossfadeMsFor(*currentItem_, *nextItem_);

    if (outgoing.state() == TransportState::Playing) outgoing.fadeOut(crossfade);
    incoming.play();

    activeDeck_ ^= 1;
    currentItem_ = nextItem_;
    nextItem_.reset();

    if (currentItem_) recordPlay(*currentItem_);

    // Prefetch immediately so `nextItem_` is known even while the outgoing deck
    // is still fading and cannot yet receive the file.
    prefetchNext();
    attachPendingToIdleDeck();
    transitionArmed_ = false;
}

void AutomationEngine::recordPlay(const db::MediaItem& item) {
    const auto now = db::nowUtcString();

    if (currentHistoryId_ != db::kNoEntity)
        history_.close(currentHistoryId_, now, 0);

    db::PlayHistoryEntry entry;
    entry.stationId  = stationId_;
    entry.mediaId    = item.id;
    entry.startedUtc = now;
    entry.durationMs = item.effectiveDurationMs();
    entry.title      = item.title;
    entry.artist     = item.artist;
    entry.source     = mode_ == AutomationMode::LiveAssist ? "live-assist" : "automation";
    entry.loudnessLufs = item.loudnessLufs;
    currentHistoryId_ = history_.record(entry);

    media_.markPlayed(item.id, now);
    bus_.post(ItemStartedEvent{ activeDeck_, item.id, item.title, item.artist });
}

void AutomationEngine::insertNow(const db::MediaItem& item) {
    std::lock_guard lock(mutex_);
    std::string error;
    auto source = openSource(item, error);
    if (!source) {
        CW_LOG_ERROR("automation", "cannot insert {}: {}", item.path, error);
        return;
    }
    auto& idle = *decks_[static_cast<std::size_t>(activeDeck_ ^ 1)];
    idle.load(source, cueFor(item));
    nextItem_ = item;
    beginTransition();
}

void AutomationEngine::process(AudioBufferView& buffer) {
    buffer.clear();
    decks_[0]->process(buffer, true);
    decks_[1]->process(buffer, true);
}

void AutomationEngine::tick() {
    std::lock_guard lock(mutex_);
    if (mode_ == AutomationMode::Off) return;

    auto& active = *decks_[static_cast<std::size_t>(activeDeck_)];

    if (queue_.size() < 4 && stationId_ != db::kNoEntity) {
        auto pending = schedule_.pending(stationId_, 64);
        if (pending.size() > queue_.size()) queue_ = std::move(pending);
    }

    // Load before deciding to switch. If the idle deck has just become free,
    // it must receive its item in this same tick, otherwise the transition
    // below would fire onto an empty deck and put the station into silence.
    prefetchNext();
    attachPendingToIdleDeck();

    const bool automatic = (mode_ == AutomationMode::Automatic || mode_ == AutomationMode::Emergency);
    const auto state = active.state();

    if (automatic) {
        if (state == TransportState::Stopped || state == TransportState::Faded) {
            beginTransition();
        } else if (!transitionArmed_ && active.inOutro()) {
            transitionArmed_ = true;
            beginTransition();
        }
    }

    // And again afterwards: a transition frees the outgoing deck, which should
    // be refilled immediately rather than one tick later.
    prefetchNext();
    attachPendingToIdleDeck();
}

AutomationStatus AutomationEngine::status() const {
    std::lock_guard lock(mutex_);
    AutomationStatus status;
    status.mode        = mode_;
    status.activeDeck  = activeDeck_;
    status.queuedItems = queue_.size();

    // Ground truth is what the decks actually hold. Deriving the display from
    // the internal optionals meant any bookkeeping slip showed up as a wrong
    // now-playing readout, which is the one thing an operator must be able to
    // trust without question.
    const auto& active = *decks_[static_cast<std::size_t>(activeDeck_)];
    const auto& idle   = *decks_[static_cast<std::size_t>(activeDeck_ ^ 1)];

    if (active.loaded()) {
        status.currentTitle  = active.cue().title;
        status.currentArtist = active.cue().artist;
    } else if (currentItem_) {
        status.currentTitle  = currentItem_->title;
        status.currentArtist = currentItem_->artist;
    }

    // Only a deck in Cueing holds an item that is genuinely next. A stopped
    // deck still holds the source it finished playing, which is not "next" -
    // reporting it would tell the presenter the wrong thing about to happen.
    if (idle.state() == TransportState::Cueing) status.nextTitle = idle.cue().title;
    else if (pendingItem_)                      status.nextTitle = pendingItem_->title;

    status.remainingSeconds = active.remainingSeconds();
    return status;
}

// ---------------------------------------------------------------- StationEngine

StationEngine::StationEngine(core::EventBus& bus, AutomationEngine& automation)
    : bus_(bus), automation_(automation) {}

void StationEngine::prepare(const core::AudioFormat& format) {
    format_ = format;
    automation_.prepare(format.sampleRate, format.channels, format.blockFrames);
    mixer_.prepare(format.sampleRate, format.channels, format.blockFrames);
    routing_.resize(8, 8);
    processor_.prepare(dsp::ProcessContext{ format.sampleRate, format.channels,
                                            format.blockFrames, 0 });
    deadAir_.prepare(format.sampleRate);
    automationBuffer_.resize(format.channels, format.blockFrames);
}

void StationEngine::processBlock(AudioBufferView& output) {
    const auto started = core::Clock::now();

    auto automationView = automationBuffer_.view(output.frames());
    automation_.process(automationView);

    mixer_.process(output);
    output.addFrom(automationView);

    processor_.process(output);

    if (deadAir_.process(output)) {
        bus_.post(DeadAirEvent{ deadAir_.silentSeconds(), false });
        bus_.post(core::HealthAlertEvent{ core::HealthAlertEvent::Severity::Critical,
                                          "dead-air", "programme bus is silent" });
    }

    programPeak_.store(output.peak(), std::memory_order_relaxed);

    const auto micros = std::chrono::duration<double, std::micro>(core::Clock::now() - started).count();
    blocks_.fetch_add(1, std::memory_order_relaxed);
    totalMicros_.store(totalMicros_.load(std::memory_order_relaxed) + micros, std::memory_order_relaxed);
    if (micros > peakMicros_.load(std::memory_order_relaxed))
        peakMicros_.store(micros, std::memory_order_relaxed);
}

StationEngine::Health StationEngine::health() const {
    Health health;
    const auto loudness = const_cast<dsp::BroadcastProcessor&>(processor_).loudness();
    health.programPeakDb      = core::gainToDb(programPeak_.load(std::memory_order_relaxed));
    health.momentaryLufs      = loudness.momentaryLufs;
    health.integratedLufs     = loudness.integratedLufs;
    health.truePeakDbtp       = loudness.truePeakDbtp;
    health.correlation        = const_cast<dsp::BroadcastProcessor&>(processor_).correlation();
    health.limiterReductionDb = const_cast<dsp::BroadcastProcessor&>(processor_).limiterReductionDb();
    health.deadAir            = deadAir_.alarming();
    health.silentSeconds      = deadAir_.silentSeconds();
    health.blocksProcessed    = blocks_.load(std::memory_order_relaxed);
    health.peakBlockMicros    = peakMicros_.load(std::memory_order_relaxed);
    health.averageBlockMicros = health.blocksProcessed > 0
        ? totalMicros_.load(std::memory_order_relaxed) / static_cast<double>(health.blocksProcessed)
        : 0.0;
    return health;
}

} // namespace cw::engine
