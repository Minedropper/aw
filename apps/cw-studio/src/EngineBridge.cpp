#include "EngineBridge.hpp"

#include "cw/core/Application.hpp"
#include "cw/core/Logger.hpp"
#include "cw/db/CredentialStore.hpp"

#include <QDateTime>
#include <QMetaObject>

#include <chrono>

Q_DECLARE_METATYPE(cw::studio::EngineSnapshot)

namespace cw::studio {

EngineBridge::EngineBridge(QObject* parent) : QObject(parent) {
    qRegisterMetaType<EngineSnapshot>("EngineSnapshot");
}

EngineBridge::~EngineBridge() { stop(); }

QString EngineBridge::open(const QString& databasePath, const QString& stationName) {
    try {
        database_ = std::make_unique<db::Database>(databasePath.toStdString());
        database_->migrate();

        db::StationRepository stations(*database_);
        const auto station = stations.byName(stationName.toStdString());
        if (!station)
            return tr("Station '%1' does not exist in %2").arg(stationName, databasePath);

        stationId_   = station->id;
        stationName_ = stationName;
        targetLufs_  = station->targetLufs;
        ceilingDbtp_ = station->ceilingDbtp;

        media_    = std::make_unique<db::MediaRepository>(*database_);
        history_  = std::make_unique<db::HistoryRepository>(*database_);
        schedule_ = std::make_unique<db::ScheduleRepository>(*database_);
        targets_  = std::make_unique<db::StreamTargetRepository>(*database_);
        bus_      = std::make_unique<core::EventBus>();

        automation_ = std::make_unique<engine::AutomationEngine>(*bus_, *schedule_, *media_,
                                                                 *history_);
        automation_->setStation(stationId_);

        // Emergency fallback: a quiet tone rather than silence, so a downstream
        // silence detector stays quiet and the fault is audible in the studio.
        automation_->setFallbackProvider([this](engine::DeckCue& cue) {
            cue = engine::DeckCue{};
            cue.title = tr("Emergency fallback").toStdString();
            return std::make_shared<engine::ToneSource>(format_.sampleRate, 2, 440.0, -30.0);
        });

        station_ = std::make_unique<engine::StationEngine>(*bus_, *automation_);
        station_->prepare(format_);
        programme_.resize(format_.channels, format_.blockFrames);

        plugins_ = std::make_unique<engine::PluginHost>(*bus_);
        for (const auto& directory : engine::PluginHost::defaultSearchPaths())
            plugins_->scan(directory);

        streams_ = std::make_unique<stream::StreamManager>();
        streams_->prepare(format_);

        const auto configured = targets_->forStation(stationId_, true);
        if (!configured.empty()) {
            if (const auto passphrase = db::CredentialStore::passphraseFromEnvironment()) {
                db::CredentialStore credentials(*database_, *passphrase);
                if (credentials.verifyPassphrase()) {
                    for (const auto& target : configured) {
                        const auto key = target.credentialKey.empty()
                            ? "stream.password." + target.name : target.credentialKey;
                        try {
                            if (const auto password = credentials.retrieve(key))
                                streams_->addTarget(target, *password);
                        } catch (const db::DatabaseError& error) {
                            emit logMessage(tr("Stream target '%1': %2")
                                .arg(QString::fromStdString(target.name), error.what()));
                        }
                    }
                } else {
                    emit logMessage(tr("The master passphrase does not match this database; "
                                       "streaming is disabled."));
                }
            } else {
                emit logMessage(tr("%1 stream target(s) configured, but no master passphrase "
                                   "is set; streaming is disabled.").arg(configured.size()));
            }
        }

        subscriptions_.push_back(bus_->subscribe<engine::ItemStartedEvent>(
            [this](const engine::ItemStartedEvent& event) {
                const auto title  = QString::fromStdString(event.title);
                const auto artist = QString::fromStdString(event.artist);
                if (streams_) streams_->setMetadata(event.title, event.artist);
                QMetaObject::invokeMethod(this, [this, title, artist] {
                    emit itemStarted(title, artist);
                }, Qt::QueuedConnection);
            }));

        subscriptions_.push_back(bus_->subscribe<core::HealthAlertEvent>(
            [this](const core::HealthAlertEvent& event) {
                const int severity = static_cast<int>(event.severity);
                const auto source  = QString::fromStdString(event.source);
                const auto message = QString::fromStdString(event.message);

                if (database_ != nullptr) {
                    try {
                        auto stmt = database_->prepare(
                            "INSERT INTO health_event (station_id,severity,source,message) "
                            "VALUES (?,?,?,?)");
                        stmt.bind(1, stationId_)
                            .bind(2, severity >= 2 ? "critical" : "warning")
                            .bind(3, event.source).bind(4, event.message);
                        stmt.execute();
                    } catch (const std::exception&) { /* never let logging break playout */ }
                }

                QMetaObject::invokeMethod(this, [this, severity, source, message] {
                    emit healthAlert(severity, source, message);
                }, Qt::QueuedConnection);
            }));

        automation_->refillQueue();
        return {};

    } catch (const std::exception& error) {
        return tr("Cannot open the station: %1").arg(error.what());
    }
}

void EngineBridge::start() {
    if (running_.exchange(true)) return;
    if (streams_) streams_->startAll();
    renderThread_ = std::thread([this] { renderLoop(); });
}

void EngineBridge::stop() {
    if (!running_.exchange(false)) return;
    if (renderThread_.joinable()) renderThread_.join();
    if (streams_) streams_->stopAll();
    if (automation_) automation_->stop();
}

void EngineBridge::renderLoop() {
    // Paced against the wall clock. On a production install this loop is
    // replaced by the audio device callback; the engine itself is identical
    // either way, which is what makes this testable without hardware.
    const auto blockDuration = std::chrono::duration<double>(
        static_cast<double>(format_.blockFrames) / format_.sampleRate);
    auto deadline   = std::chrono::steady_clock::now();
    auto lastTick   = std::chrono::steady_clock::now();
    auto lastUpdate = std::chrono::steady_clock::now();

    while (running_.load(std::memory_order_acquire)) {
        auto view = programme_.view();
        station_->processBlock(view);
        if (streams_) streams_->submit(view);

        const auto now = std::chrono::steady_clock::now();

        if (now - lastTick > std::chrono::milliseconds(100)) {
            lastTick = now;
            automation_->tick();
            bus_->pump();
        }

        // The spectrum FFT runs here rather than on the UI thread, so a busy
        // repaint cannot delay it and a slow FFT cannot delay the UI.
        if (now - lastUpdate > std::chrono::milliseconds(40)) {
            const double elapsed = std::chrono::duration<double>(now - lastUpdate).count();
            lastUpdate = now;
            station_->processor().analyzer().update(elapsed);
            publishSnapshot();
        }

        deadline += std::chrono::duration_cast<std::chrono::steady_clock::duration>(blockDuration);
        std::this_thread::sleep_until(deadline);
    }
}

void EngineBridge::publishSnapshot() {
    EngineSnapshot snapshot;

    const auto status = automation_->status();
    snapshot.activeDeck     = status.activeDeck;
    snapshot.currentTitle   = QString::fromStdString(status.currentTitle);
    snapshot.currentArtist  = QString::fromStdString(status.currentArtist);
    snapshot.nextTitle      = QString::fromStdString(status.nextTitle);
    snapshot.automationMode = static_cast<int>(status.mode);
    snapshot.queuedItems    = status.queuedItems;

    for (int i = 0; i < 2; ++i) {
        auto& deck = automation_->deck(i);
        snapshot.deckPosition[i]  = deck.positionSeconds();
        snapshot.deckDuration[i]  = deck.durationSeconds();
        snapshot.deckRemaining[i] = deck.remainingSeconds();
        snapshot.deckIntro[i]     = static_cast<double>(deck.cue().introMs) / 1000.0;
        snapshot.deckOutro[i]     = static_cast<double>(deck.cue().outroMs) / 1000.0;
        snapshot.deckTitle[i]     = QString::fromStdString(deck.cue().title);
        snapshot.deckArtist[i]    = QString::fromStdString(deck.cue().artist);
        snapshot.deckState[i]     = static_cast<int>(deck.state());
    }

    const auto health = station_->health();
    snapshot.momentaryLufs      = health.momentaryLufs;
    snapshot.integratedLufs     = health.integratedLufs;
    snapshot.truePeakDbtp       = health.truePeakDbtp;
    snapshot.correlation        = health.correlation;
    snapshot.limiterReductionDb = health.limiterReductionDb;
    snapshot.deadAir            = health.deadAir;
    snapshot.silentSeconds      = health.silentSeconds;
    snapshot.averageBlockMicros = health.averageBlockMicros;
    snapshot.peakBlockMicros    = health.peakBlockMicros;
    snapshot.blocksProcessed    = health.blocksProcessed;

    const auto loudness = station_->processor().loudness();
    snapshot.shortTermLufs = loudness.shortTermLufs;
    snapshot.loudnessRange = loudness.loudnessRangeLu;

    auto view = programme_.view();
    snapshot.programmePeak.resize(static_cast<int>(view.channels()));
    for (core::ChannelIndex c = 0; c < view.channels(); ++c) {
        double peak = 0.0;
        for (core::FrameCount i = 0; i < view.frames(); ++i)
            peak = std::max(peak, std::fabs(static_cast<double>(view.channel(c)[i])));
        snapshot.programmePeak[static_cast<int>(c)] = peak;
    }

    snapshot.spectrum = station_->processor().analyzer().bands();

    QMetaObject::invokeMethod(this, [this, snapshot] {
        emit snapshotReady(snapshot);
    }, Qt::QueuedConnection);
}

void EngineBridge::setAutomationMode(engine::AutomationMode mode) {
    if (!automation_) return;
    automation_->setMode(mode);
    if (mode == engine::AutomationMode::Automatic && !running_.load()) start();
    if (mode != engine::AutomationMode::Off) automation_->start();
}

void EngineBridge::triggerNext()             { if (automation_) automation_->next(); }
void EngineBridge::playDeck(int deck)        { if (automation_) automation_->deck(deck).play(); }
void EngineBridge::stopDeck(int deck)        { if (automation_) automation_->deck(deck).stop(); }

void EngineBridge::fadeDeck(int deck, double milliseconds) {
    if (automation_) automation_->deck(deck).fadeOut(milliseconds);
}

void EngineBridge::rebuildQueue() { if (automation_) automation_->refillQueue(); }

void EngineBridge::insertMedia(db::EntityId mediaId) {
    if (!automation_ || !media_) return;
    if (const auto item = media_->byId(mediaId)) automation_->insertNow(*item);
}

void EngineBridge::fireCart(db::EntityId mediaId, double gainDb) {
    if (!media_ || !station_) return;
    const auto item = media_->byId(mediaId);
    if (!item) return;

    auto source = std::make_shared<engine::WavFileSource>(item->path);
    if (!source->valid()) {
        emit logMessage(tr("Cannot play cart: %1").arg(QString::fromStdString(source->error())));
        return;
    }

    engine::MixerChannelSettings settings;
    settings.name      = item->title;
    settings.gainDb    = gainDb;
    settings.toProgram = true;
    settings.toRecord  = true;

    std::lock_guard lock(cartMutex_);
    cartChannels_.push_back(station_->mixer().addChannel(settings, source));
    cartSources_.push_back(std::move(source));

    // Retire finished carts so the mixer does not accumulate channels over a
    // long shift. Sixteen simultaneous carts is already generous.
    while (cartChannels_.size() > 16) {
        station_->mixer().removeChannel(cartChannels_.front());
        cartChannels_.erase(cartChannels_.begin());
        cartSources_.erase(cartSources_.begin());
    }
}

void EngineBridge::applyProcessorPreset(const QString& presetName) {
    if (!station_) return;

    dsp::BroadcastProcessorPreset preset;
    if (presetName == "FM")            preset = dsp::BroadcastProcessorPreset::fmProcessing();
    else if (presetName == "DAB")      preset = dsp::BroadcastProcessorPreset::dabProcessing();
    else if (presetName == "Podcast")  preset = dsp::BroadcastProcessorPreset::podcastProcessing();
    else if (presetName == "Transparent") preset = dsp::BroadcastProcessorPreset::transparent();
    else                               preset = dsp::BroadcastProcessorPreset::streamingProcessing();

    station_->processor().applyPreset(preset);
    emit logMessage(tr("Processing preset: %1").arg(QString::fromStdString(preset.name)));
}

void EngineBridge::setProcessorEnabled(bool enabled) {
    if (station_) station_->processor().setEnabled(enabled);
}

QVector<StreamStatusRow> EngineBridge::streamStatus() const {
    QVector<StreamStatusRow> rows;
    if (!streams_ || !targets_) return rows;

    // Names come from the database; statistics come from the live clients.
    std::map<db::EntityId, std::string> names;
    for (const auto& target :
         const_cast<db::StreamTargetRepository&>(*targets_).forStation(stationId_))
        names[target.id] = target.name;

    for (const auto& [id, statistics] : streams_->statistics()) {
        StreamStatusRow row;
        row.name       = QString::fromStdString(names.count(id) ? names[id] : "target");
        row.state      = QString::fromUtf8(stream::toString(statistics.state).data(),
                                           static_cast<int>(stream::toString(statistics.state).size()));
        row.detail     = QString::fromStdString(statistics.detail);
        row.bytesSent  = statistics.bytesSent;
        row.reconnects = statistics.reconnects;
        row.bufferFill = statistics.bufferFillPercent;
        rows.push_back(row);
    }
    return rows;
}

} // namespace cw::studio
