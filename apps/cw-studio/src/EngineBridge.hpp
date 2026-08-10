// CarrierWave Studio - engine bridge
//
// Owns the playout engine and pumps it on a dedicated thread. The UI never
// touches engine state directly: it reads snapshots delivered through Qt
// signals, and sends commands through queued invocations. That boundary is what
// keeps a slow repaint from ever causing a dropout on air.
#pragma once

#include "cw/db/Repositories.hpp"
#include "cw/engine/Automation.hpp"
#include "cw/engine/PluginHost.hpp"
#include "cw/stream/Streaming.hpp"

#include <QObject>
#include <QString>
#include <QVector>

#include <atomic>
#include <memory>
#include <thread>

namespace cw::studio {

/// Everything the UI needs for one refresh, gathered in one place so the UI
/// makes a single crossing of the thread boundary per frame.
struct EngineSnapshot {
    // Transport
    int         activeDeck{0};
    QString     currentTitle, currentArtist;
    QString     nextTitle;
    double      deckPosition[2]{ 0.0, 0.0 };
    double      deckDuration[2]{ 0.0, 0.0 };
    double      deckRemaining[2]{ 0.0, 0.0 };
    double      deckIntro[2]{ 0.0, 0.0 };
    double      deckOutro[2]{ 0.0, 0.0 };
    QString     deckTitle[2], deckArtist[2];
    int         deckState[2]{ 0, 0 };
    int         automationMode{0};
    std::size_t queuedItems{0};

    // Metering
    QVector<double> programmePeak;
    double momentaryLufs{-70.0};
    double shortTermLufs{-70.0};
    double integratedLufs{-70.0};
    double truePeakDbtp{-200.0};
    double loudnessRange{0.0};
    double correlation{1.0};
    double limiterReductionDb{0.0};

    // Health
    bool          deadAir{false};
    double        silentSeconds{0.0};
    double        averageBlockMicros{0.0};
    double        peakBlockMicros{0.0};
    std::uint64_t blocksProcessed{0};

    std::vector<dsp::SpectrumBand> spectrum;
};

/// Live status of one streaming target, for the health dashboard.
struct StreamStatusRow {
    QString name;
    QString state;
    QString detail;
    quint64 bytesSent{0};
    quint32 reconnects{0};
    double  bufferFill{0.0};
};

class EngineBridge : public QObject {
    Q_OBJECT
public:
    explicit EngineBridge(QObject* parent = nullptr);
    ~EngineBridge() override;

    /// Opens the station database and prepares the engine. Returns an error
    /// message on failure, or an empty string on success.
    QString open(const QString& databasePath, const QString& stationName);

    void start();
    void stop();

    [[nodiscard]] bool running() const noexcept { return running_.load(); }
    [[nodiscard]] const QString& stationName() const noexcept { return stationName_; }
    [[nodiscard]] double targetLufs() const noexcept { return targetLufs_; }
    [[nodiscard]] double ceilingDbtp() const noexcept { return ceilingDbtp_; }

    [[nodiscard]] db::Database*         database() noexcept { return database_.get(); }
    [[nodiscard]] db::EntityId          stationId() const noexcept { return stationId_; }
    [[nodiscard]] engine::PluginHost&   plugins() noexcept { return *plugins_; }
    [[nodiscard]] engine::StationEngine* station() noexcept { return station_.get(); }

    // Commands. All are safe to call from the UI thread.
    void setAutomationMode(engine::AutomationMode mode);
    void triggerNext();
    void stopDeck(int deck);
    void playDeck(int deck);
    void fadeDeck(int deck, double milliseconds);
    void applyProcessorPreset(const QString& presetName);
    void setProcessorEnabled(bool enabled);
    void rebuildQueue();
    void insertMedia(db::EntityId mediaId);
    void fireCart(db::EntityId mediaId, double gainDb);

    [[nodiscard]] QVector<StreamStatusRow> streamStatus() const;

signals:
    void snapshotReady(const EngineSnapshot& snapshot);
    void itemStarted(const QString& title, const QString& artist);
    void healthAlert(int severity, const QString& source, const QString& message);
    void logMessage(const QString& text);

private:
    void renderLoop();
    void publishSnapshot();

    std::unique_ptr<db::Database>              database_;
    std::unique_ptr<db::MediaRepository>       media_;
    std::unique_ptr<db::HistoryRepository>     history_;
    std::unique_ptr<db::ScheduleRepository>    schedule_;
    std::unique_ptr<db::StreamTargetRepository> targets_;
    std::unique_ptr<core::EventBus>            bus_;
    std::unique_ptr<engine::AutomationEngine>  automation_;
    std::unique_ptr<engine::StationEngine>     station_;
    std::unique_ptr<engine::PluginHost>        plugins_;
    std::unique_ptr<stream::StreamManager>     streams_;

    // Carts play through their own mixer channels so a jingle fired over a
    // song does not disturb the automation decks at all.
    std::vector<std::shared_ptr<engine::ISampleSource>> cartSources_;
    std::vector<int>                                    cartChannels_;
    mutable std::mutex                                  cartMutex_;

    std::thread        renderThread_;
    std::atomic<bool>  running_{false};
    core::AudioFormat  format_{ 48000.0, 2, 1024 };
    dsp::AudioBuffer   programme_;

    QString            stationName_;
    db::EntityId       stationId_{db::kNoEntity};
    double             targetLufs_{-16.0};
    double             ceilingDbtp_{-1.0};

    std::vector<core::Subscription> subscriptions_;
};

} // namespace cw::studio
