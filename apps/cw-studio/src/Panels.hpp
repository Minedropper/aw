// CarrierWave Studio - dockable panels
#pragma once

#include "EngineBridge.hpp"
#include "Widgets.hpp"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTreeWidget;
class QGridLayout;
class QPlainTextEdit;
class QCheckBox;
class QSlider;

namespace cw::studio {

/// The two playout decks with transport, cue information and time displays.
class DecksPanel : public QWidget {
    Q_OBJECT
public:
    explicit DecksPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void applySnapshot(const EngineSnapshot& snapshot);

private:
    struct DeckWidgets {
        QLabel*      title{nullptr};
        QLabel*      artist{nullptr};
        QLabel*      state{nullptr};
        TimeDisplay* time{nullptr};
        QPushButton* play{nullptr};
        QPushButton* stop{nullptr};
        QPushButton* fade{nullptr};
    };

    QWidget* buildDeck(int index);

    EngineBridge& engine_;
    DeckWidgets   decks_[2];
    QLabel*       nextLabel_{nullptr};
    QLabel*       queueLabel_{nullptr};
    QPushButton*  nextButton_{nullptr};
};

/// Automation mode, on-air state and the master transport.
class TransportPanel : public QWidget {
    Q_OBJECT
public:
    explicit TransportPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void applySnapshot(const EngineSnapshot& snapshot);

private:
    EngineBridge& engine_;
    QPushButton*  onAir_{nullptr};
    QComboBox*    mode_{nullptr};
    QLabel*       nowPlaying_{nullptr};
    QLabel*       clock_{nullptr};
    bool          updating_{false};
};

/// Programme metering: levels, loudness, correlation and spectrum.
class MeteringPanel : public QWidget {
    Q_OBJECT
public:
    explicit MeteringPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void applySnapshot(const EngineSnapshot& snapshot);

private:
    LevelMeter*       levels_{nullptr};
    LoudnessMeter*    loudness_{nullptr};
    CorrelationMeter* correlation_{nullptr};
    SpectrumView*     spectrum_{nullptr};
    QLabel*           limiter_{nullptr};
};

/// Mixer channel strips, built from the live mixer.
class MixerPanel : public QWidget {
    Q_OBJECT
public:
    explicit MixerPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void refresh();

private:
    QWidget* buildStrip(int channelId, const QString& name);

    EngineBridge& engine_;
    QWidget*      stripContainer_{nullptr};
    QPushButton*  refresh_{nullptr};
};

/// Music library browser with search and category filtering.
class LibraryPanel : public QWidget {
    Q_OBJECT
public:
    explicit LibraryPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void refresh();

signals:
    void insertRequested(qint64 mediaId);

private slots:
    void search();

private:
    EngineBridge& engine_;
    QLineEdit*    query_{nullptr};
    QComboBox*    category_{nullptr};
    QTableWidget* results_{nullptr};
};

/// The playout log: what is scheduled, what has played, what failed.
class LogPanel : public QWidget {
    Q_OBJECT
public:
    explicit LogPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void refresh();

private:
    EngineBridge& engine_;
    QTableWidget* table_{nullptr};
    QLabel*       summary_{nullptr};
};

/// Cartwall: instant playback of jingles, beds and effects.
class CartwallPanel : public QWidget {
    Q_OBJECT
public:
    explicit CartwallPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void refresh();

private:
    void assignCart(int slot);

    EngineBridge& engine_;
    QGridLayout*  grid_{nullptr};
    QVector<QPushButton*> buttons_;
    QVector<qint64>       assigned_;
};

/// On-air processing: preset selection and live gain reduction readout.
class ProcessorPanel : public QWidget {
    Q_OBJECT
public:
    explicit ProcessorPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void applySnapshot(const EngineSnapshot& snapshot);

private:
    EngineBridge& engine_;
    QComboBox*    preset_{nullptr};
    QCheckBox*    enabled_{nullptr};
    QLabel*       reduction_{nullptr};
    QLabel*       latency_{nullptr};
};

/// Station health: dead air, block timing, streams and recent events.
class HealthPanel : public QWidget {
    Q_OBJECT
public:
    explicit HealthPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void applySnapshot(const EngineSnapshot& snapshot);
    void refreshEvents();
    void appendAlert(int severity, const QString& source, const QString& message);

private:
    EngineBridge& engine_;
    QLabel*       deadAir_{nullptr};
    QLabel*       timing_{nullptr};
    QLabel*       queue_{nullptr};
    QTableWidget* streams_{nullptr};
    QTableWidget* events_{nullptr};
};

/// Drag-free crosspoint editor for the routing matrix.
class RoutingPanel : public QWidget {
    Q_OBJECT
public:
    explicit RoutingPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void refresh();

private:
    EngineBridge& engine_;
    QTableWidget* grid_{nullptr};
    bool          updating_{false};
};

/// Loaded plugins and their parameters.
class PluginPanel : public QWidget {
    Q_OBJECT
public:
    explicit PluginPanel(EngineBridge& engine, QWidget* parent = nullptr);
    void refresh();

private:
    EngineBridge& engine_;
    QTreeWidget*  tree_{nullptr};
};

} // namespace cw::studio
