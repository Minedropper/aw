#include "Panels.hpp"

#include "Theme.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSplitter>
#include <QTableWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace cw::studio {
namespace {

QString transportStateName(int state) {
    switch (state) {
    case 0: return QObject::tr("Stopped");
    case 1: return QObject::tr("Cued");
    case 2: return QObject::tr("Playing");
    case 3: return QObject::tr("Paused");
    case 4: return QObject::tr("Ending");
    case 5: return QObject::tr("Faded");
    default: return QObject::tr("Unknown");
    }
}

QLabel* makeHeading(const QString& text) {
    auto* label = new QLabel(text);
    QFont font = label->font();
    font.setPointSizeF(font.pointSizeF() + 1.0);
    font.setBold(true);
    label->setFont(font);
    return label;
}

} // namespace

// ----------------------------------------------------------------- DecksPanel

DecksPanel::DecksPanel(EngineBridge& engine, QWidget* parent)
    : QWidget(parent), engine_(engine) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* deckRow = new QHBoxLayout;
    deckRow->addWidget(buildDeck(0), 1);
    deckRow->addWidget(buildDeck(1), 1);
    layout->addLayout(deckRow, 1);

    auto* footer = new QHBoxLayout;
    nextLabel_  = new QLabel(tr("Next: --"));
    queueLabel_ = new QLabel(tr("0 queued"));
    queueLabel_->setStyleSheet(QString("color: %1;").arg(Theme::colours().textDim.name()));

    nextButton_ = new QPushButton(tr("START NEXT"));
    nextButton_->setMinimumHeight(44);
    nextButton_->setToolTip(tr("Fire the next log item immediately"));
    connect(nextButton_, &QPushButton::clicked, this, [this] { engine_.triggerNext(); });

    footer->addWidget(nextLabel_, 1);
    footer->addWidget(queueLabel_);
    footer->addWidget(nextButton_);
    layout->addLayout(footer);
}

QWidget* DecksPanel::buildDeck(int index) {
    auto* group = new QGroupBox(tr("Deck %1").arg(index + 1));
    auto* layout = new QVBoxLayout(group);

    auto& widgets = decks_[index];
    widgets.title = makeHeading(tr("--"));
    widgets.title->setWordWrap(true);
    widgets.artist = new QLabel(tr("--"));
    widgets.artist->setStyleSheet(QString("color: %1;").arg(Theme::colours().textDim.name()));
    widgets.state = new QLabel(tr("Stopped"));

    widgets.time = new TimeDisplay;

    auto* transport = new QHBoxLayout;
    widgets.play = new QPushButton(tr("Play"));
    widgets.play->setObjectName("playButton");
    widgets.stop = new QPushButton(tr("Stop"));
    widgets.fade = new QPushButton(tr("Fade"));
    widgets.fade->setToolTip(tr("Fade this deck out over two seconds"));

    connect(widgets.play, &QPushButton::clicked, this, [this, index] { engine_.playDeck(index); });
    connect(widgets.stop, &QPushButton::clicked, this, [this, index] { engine_.stopDeck(index); });
    connect(widgets.fade, &QPushButton::clicked, this,
            [this, index] { engine_.fadeDeck(index, 2000.0); });

    transport->addWidget(widgets.play);
    transport->addWidget(widgets.stop);
    transport->addWidget(widgets.fade);

    layout->addWidget(widgets.title);
    layout->addWidget(widgets.artist);
    layout->addWidget(widgets.time, 1, Qt::AlignCenter);
    layout->addWidget(widgets.state, 0, Qt::AlignCenter);
    layout->addLayout(transport);
    return group;
}

void DecksPanel::applySnapshot(const EngineSnapshot& snapshot) {
    for (int i = 0; i < 2; ++i) {
        auto& widgets = decks_[i];
        const bool onAir = snapshot.deckState[i] == 2 || snapshot.deckState[i] == 4;

        widgets.title->setText(snapshot.deckTitle[i].isEmpty() ? tr("--") : snapshot.deckTitle[i]);
        widgets.artist->setText(snapshot.deckArtist[i].isEmpty() ? tr("--")
                                                                 : snapshot.deckArtist[i]);
        widgets.state->setText(transportStateName(snapshot.deckState[i]));
        widgets.state->setStyleSheet(QString("color: %1; font-weight: 600;")
            .arg(onAir ? Theme::colours().onAir.name() : Theme::colours().textDim.name()));

        widgets.time->setTimes(snapshot.deckPosition[i], snapshot.deckDuration[i],
                               snapshot.deckRemaining[i]);
        widgets.time->setIntroOutro(snapshot.deckIntro[i], snapshot.deckOutro[i]);
        widgets.time->setOnAir(onAir);
        widgets.play->setChecked(onAir);
    }

    nextLabel_->setText(snapshot.nextTitle.isEmpty() ? tr("Next: --")
                                                     : tr("Next: %1").arg(snapshot.nextTitle));
    queueLabel_->setText(tr("%1 queued").arg(snapshot.queuedItems));
}

// ------------------------------------------------------------- TransportPanel

TransportPanel::TransportPanel(EngineBridge& engine, QWidget* parent)
    : QWidget(parent), engine_(engine) {
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 6, 10, 6);

    onAir_ = new QPushButton(tr("ON AIR"));
    onAir_->setObjectName("onAirButton");
    onAir_->setCheckable(true);
    onAir_->setMinimumWidth(120);
    onAir_->setMinimumHeight(40);
    connect(onAir_, &QPushButton::toggled, this, [this](bool checked) {
        if (updating_) return;
        engine_.setAutomationMode(checked ? engine::AutomationMode::Automatic
                                          : engine::AutomationMode::Off);
    });

    mode_ = new QComboBox;
    mode_->addItems({ tr("Off"), tr("Live assist"), tr("Automatic"), tr("Emergency") });
    mode_->setCurrentIndex(0);
    connect(mode_, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (updating_) return;
        engine_.setAutomationMode(static_cast<engine::AutomationMode>(index));
    });

    nowPlaying_ = makeHeading(tr("Off air"));
    clock_ = new QLabel;
    QFont clockFont = clock_->font();
    clockFont.setPointSizeF(clockFont.pointSizeF() + 6.0);
    clockFont.setBold(true);
    clock_->setFont(clockFont);

    // Studio clocks are wall-clock UTC: a log is scheduled in UTC and an
    // operator comparing the two must not have to do arithmetic.
    auto* timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, [this] {
        clock_->setText(QDateTime::currentDateTimeUtc().toString("HH:mm:ss") + " UTC");
    });
    timer->start(200);

    layout->addWidget(onAir_);
    layout->addWidget(new QLabel(tr("Mode")));
    layout->addWidget(mode_);
    layout->addSpacing(16);
    layout->addWidget(nowPlaying_, 1);
    layout->addWidget(clock_);
}

void TransportPanel::applySnapshot(const EngineSnapshot& snapshot) {
    updating_ = true;
    if (mode_->currentIndex() != snapshot.automationMode)
        mode_->setCurrentIndex(snapshot.automationMode);

    const bool live = snapshot.automationMode == 2 || snapshot.automationMode == 3;
    onAir_->setChecked(live);
    onAir_->setText(live ? tr("ON AIR") : tr("OFF AIR"));

    if (!snapshot.currentTitle.isEmpty()) {
        nowPlaying_->setText(snapshot.currentArtist.isEmpty()
            ? snapshot.currentTitle
            : QString("%1 — %2").arg(snapshot.currentArtist, snapshot.currentTitle));
    } else {
        nowPlaying_->setText(live ? tr("(no item)") : tr("Off air"));
    }
    updating_ = false;
}

// -------------------------------------------------------------- MeteringPanel

MeteringPanel::MeteringPanel(EngineBridge& engine, QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* top = new QHBoxLayout;
    levels_ = new LevelMeter(Qt::Vertical);
    levels_->setChannelCount(2);
    levels_->setFixedWidth(86);

    loudness_ = new LoudnessMeter;
    loudness_->setTarget(engine.targetLufs(), engine.ceilingDbtp());

    top->addWidget(levels_);
    top->addWidget(loudness_, 1);
    layout->addLayout(top);

    correlation_ = new CorrelationMeter;
    layout->addWidget(correlation_);

    spectrum_ = new SpectrumView;
    layout->addWidget(spectrum_, 1);

    limiter_ = new QLabel(tr("Limiter 0.0 dB"));
    limiter_->setStyleSheet(QString("color: %1;").arg(Theme::colours().textDim.name()));
    layout->addWidget(limiter_);
}

void MeteringPanel::applySnapshot(const EngineSnapshot& snapshot) {
    levels_->setLevels(snapshot.programmePeak);
    loudness_->setValues(snapshot.momentaryLufs, snapshot.shortTermLufs, snapshot.integratedLufs,
                         snapshot.truePeakDbtp, snapshot.loudnessRange);
    correlation_->setCorrelation(snapshot.correlation);
    spectrum_->setBands(snapshot.spectrum);

    limiter_->setText(tr("Limiter %1 dB").arg(snapshot.limiterReductionDb, 0, 'f', 1));
    // Heavy sustained limiting means the input is too hot, and that is worth
    // flagging rather than leaving as a number nobody looks at.
    limiter_->setStyleSheet(QString("color: %1;").arg(
        snapshot.limiterReductionDb > 6.0 ? Theme::colours().warning.name()
                                          : Theme::colours().textDim.name()));
}

// ----------------------------------------------------------------- MixerPanel

MixerPanel::MixerPanel(EngineBridge& engine, QWidget* parent)
    : QWidget(parent), engine_(engine) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);

    stripContainer_ = new QWidget;
    new QHBoxLayout(stripContainer_);
    scroll->setWidget(stripContainer_);

    layout->addWidget(scroll, 1);

    auto* refresh = new QPushButton(tr("Refresh channels"));
    connect(refresh, &QPushButton::clicked, this, &MixerPanel::refresh);
    layout->addWidget(refresh);

    refresh_ = refresh;
    QTimer::singleShot(0, this, &MixerPanel::refresh);
}

QWidget* MixerPanel::buildStrip(int channelId, const QString& name) {
    auto* strip = new QGroupBox(name);
    strip->setFixedWidth(96);
    auto* layout = new QVBoxLayout(strip);

    auto* meter = new LevelMeter(Qt::Vertical);
    meter->setChannelCount(1);
    meter->setScaleVisible(false);
    meter->setFixedWidth(16);

    auto* fader = new QSlider(Qt::Vertical);
    fader->setRange(-600, 120);          // -60.0 dB to +12.0 dB in tenths
    fader->setValue(0);
    fader->setToolTip(tr("Channel gain"));

    auto* value = new QLabel("0.0 dB");
    value->setAlignment(Qt::AlignCenter);

    auto* faderRow = new QHBoxLayout;
    faderRow->addWidget(meter);
    faderRow->addWidget(fader, 1);

    auto* pan = new QSlider(Qt::Horizontal);
    pan->setRange(-100, 100);
    pan->setValue(0);
    pan->setToolTip(tr("Pan"));

    auto* mute = new QPushButton(tr("M"));
    mute->setCheckable(true);
    mute->setFixedWidth(34);
    auto* solo = new QPushButton(tr("S"));
    solo->setCheckable(true);
    solo->setFixedWidth(34);

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(mute);
    buttons->addWidget(solo);

    auto apply = [this, channelId, fader, pan, mute, solo, value] {
        if (auto* station = engine_.station()) {
            auto settings = station->mixer().channelSettings(channelId);
            settings.gainDb = fader->value() / 10.0;
            settings.pan    = pan->value() / 100.0;
            settings.mute   = mute->isChecked();
            settings.solo   = solo->isChecked();
            station->mixer().setChannelSettings(channelId, settings);
        }
        value->setText(QString("%1 dB").arg(fader->value() / 10.0, 0, 'f', 1));
    };

    connect(fader, &QSlider::valueChanged, this, apply);
    connect(pan, &QSlider::valueChanged, this, apply);
    connect(mute, &QPushButton::toggled, this, apply);
    connect(solo, &QPushButton::toggled, this, apply);

    // The strip meter follows the channel's own peak, not the programme bus,
    // so an operator can see which source is actually contributing.
    auto* timer = new QTimer(strip);
    connect(timer, &QTimer::timeout, this, [this, channelId, meter] {
        if (auto* station = engine_.station())
            meter->setLevels({ station->mixer().channelPeak(channelId) });
    });
    timer->start(50);

    layout->addLayout(faderRow, 1);
    layout->addWidget(value);
    layout->addWidget(pan);
    layout->addLayout(buttons);
    return strip;
}

void MixerPanel::refresh() {
    auto* layout = qobject_cast<QHBoxLayout*>(stripContainer_->layout());
    if (layout == nullptr) return;

    QLayoutItem* item = nullptr;
    while ((item = layout->takeAt(0)) != nullptr) {
        delete item->widget();
        delete item;
    }

    auto* station = engine_.station();
    if (station == nullptr) return;

    const auto count = station->mixer().channelCount();
    for (std::size_t i = 0; i < count; ++i) {
        // Channel identifiers start at 1 and are handed out sequentially by the
        // mixer, so this reconstructs the current set without a new API.
        const int channelId = static_cast<int>(i) + 1;
        const auto settings = station->mixer().channelSettings(channelId);
        if (settings.name.empty() && settings.gainDb == 0.0 && !settings.toProgram) continue;
        layout->addWidget(buildStrip(channelId,
            settings.name.empty() ? tr("Ch %1").arg(channelId)
                                  : QString::fromStdString(settings.name)));
    }
    layout->addStretch(1);
}

// --------------------------------------------------------------- LibraryPanel

LibraryPanel::LibraryPanel(EngineBridge& engine, QWidget* parent)
    : QWidget(parent), engine_(engine) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* controls = new QHBoxLayout;
    query_ = new QLineEdit;
    query_->setPlaceholderText(tr("Search title, artist or album"));
    query_->setClearButtonEnabled(true);
    connect(query_, &QLineEdit::returnPressed, this, &LibraryPanel::search);

    category_ = new QComboBox;
    category_->addItem(tr("All categories"), -1);

    auto* searchButton = new QPushButton(tr("Search"));
    connect(searchButton, &QPushButton::clicked, this, &LibraryPanel::search);

    controls->addWidget(query_, 1);
    controls->addWidget(category_);
    controls->addWidget(searchButton);
    layout->addLayout(controls);

    results_ = new QTableWidget(0, 6);
    results_->setHorizontalHeaderLabels(
        { tr("Artist"), tr("Title"), tr("Duration"), tr("BPM"), tr("Key"), tr("LUFS") });
    results_->horizontalHeader()->setStretchLastSection(false);
    results_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    results_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    results_->setSelectionBehavior(QAbstractItemView::SelectRows);
    results_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    results_->verticalHeader()->setVisible(false);

    // Double-click inserts: the fastest path from "find it" to "play it".
    connect(results_, &QTableWidget::itemDoubleClicked, this, [this](QTableWidgetItem* item) {
        const auto mediaId = results_->item(item->row(), 0)->data(Qt::UserRole).toLongLong();
        if (mediaId > 0) emit insertRequested(mediaId);
    });

    layout->addWidget(results_, 1);

    auto* insert = new QPushButton(tr("Insert selected into playout"));
    connect(insert, &QPushButton::clicked, this, [this] {
        const auto rows = results_->selectionModel()->selectedRows();
        if (rows.isEmpty()) return;
        const auto mediaId = results_->item(rows.first().row(), 0)->data(Qt::UserRole).toLongLong();
        if (mediaId > 0) emit insertRequested(mediaId);
    });
    layout->addWidget(insert);
}

void LibraryPanel::refresh() {
    auto* database = engine_.database();
    if (database == nullptr) return;

    const auto previous = category_->currentData();
    category_->clear();
    category_->addItem(tr("All categories"), -1);

    db::CategoryRepository categories(*database);
    for (const auto& category : categories.forStation(engine_.stationId()))
        category_->addItem(QString("%1 — %2").arg(QString::fromStdString(category.code),
                                                  QString::fromStdString(category.name)),
                           static_cast<qint64>(category.id));

    const int index = category_->findData(previous);
    if (index >= 0) category_->setCurrentIndex(index);

    search();
}

void LibraryPanel::search() {
    auto* database = engine_.database();
    if (database == nullptr) return;

    db::MediaRepository media(*database);
    std::vector<db::MediaItem> items;

    const auto categoryId = category_->currentData().toLongLong();
    const auto text = query_->text().trimmed();

    if (categoryId > 0 && text.isEmpty()) {
        items = media.inCategory(categoryId);
    } else if (!text.isEmpty()) {
        items = media.search(engine_.stationId(), text.toStdString(), 500);
        if (categoryId > 0)
            std::erase_if(items, [categoryId](const db::MediaItem& item) {
                return item.categoryId != categoryId;
            });
    } else {
        for (const auto& category : db::CategoryRepository(*database).forStation(engine_.stationId())) {
            const auto part = media.inCategory(category.id);
            items.insert(items.end(), part.begin(), part.end());
            if (items.size() > 500) break;
        }
    }

    results_->setRowCount(static_cast<int>(items.size()));
    for (int row = 0; row < static_cast<int>(items.size()); ++row) {
        const auto& item = items[static_cast<std::size_t>(row)];

        auto* artist = new QTableWidgetItem(QString::fromStdString(item.artist));
        artist->setData(Qt::UserRole, static_cast<qint64>(item.id));
        results_->setItem(row, 0, artist);
        results_->setItem(row, 1, new QTableWidgetItem(QString::fromStdString(item.title)));
        results_->setItem(row, 2, new QTableWidgetItem(
            formatDuration(static_cast<double>(item.effectiveDurationMs()) / 1000.0)));
        results_->setItem(row, 3, new QTableWidgetItem(
            item.bpm > 0.0 ? QString::number(item.bpm, 'f', 0) : QString("--")));
        results_->setItem(row, 4, new QTableWidgetItem(QString::fromStdString(item.musicKey)));

        auto* loudness = new QTableWidgetItem(item.loudnessLufs
            ? QString::number(*item.loudnessLufs, 'f', 1) : QString("--"));
        // Unmeasured material is flagged, because it will play at the wrong
        // level relative to everything else.
        if (!item.loudnessLufs) loudness->setForeground(Theme::colours().warning);
        results_->setItem(row, 5, loudness);
    }
}

// ------------------------------------------------------------------- LogPanel

LogPanel::LogPanel(EngineBridge& engine, QWidget* parent) : QWidget(parent), engine_(engine) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    table_ = new QTableWidget(0, 5);
    table_->setHorizontalHeaderLabels(
        { tr("Scheduled (UTC)"), tr("Type"), tr("Item"), tr("Duration"), tr("State") });
    table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    table_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->setVisible(false);
    layout->addWidget(table_, 1);

    summary_ = new QLabel;
    summary_->setStyleSheet(QString("color: %1;").arg(Theme::colours().textDim.name()));
    layout->addWidget(summary_);

    auto* buttons = new QHBoxLayout;
    auto* reload = new QPushButton(tr("Reload log"));
    connect(reload, &QPushButton::clicked, this, &LogPanel::refresh);
    auto* requeue = new QPushButton(tr("Re-read queue"));
    connect(requeue, &QPushButton::clicked, this, [this] {
        engine_.rebuildQueue();
        refresh();
    });
    buttons->addWidget(reload);
    buttons->addWidget(requeue);
    buttons->addStretch(1);
    layout->addLayout(buttons);
}

void LogPanel::refresh() {
    auto* database = engine_.database();
    if (database == nullptr) return;

    db::ScheduleRepository schedule(*database);
    db::MediaRepository media(*database);

    const auto from = QDateTime::currentDateTimeUtc().addSecs(-3600);
    const auto to   = QDateTime::currentDateTimeUtc().addSecs(6 * 3600);
    const auto entries = schedule.range(engine_.stationId(),
        from.toString("yyyy-MM-dd HH:mm:ss").toStdString(),
        to.toString("yyyy-MM-dd HH:mm:ss").toStdString());

    table_->setRowCount(static_cast<int>(entries.size()));
    int unresolved = 0, errors = 0;

    for (int row = 0; row < static_cast<int>(entries.size()); ++row) {
        const auto& entry = entries[static_cast<std::size_t>(row)];

        QString title = tr("(unresolved)");
        if (entry.mediaId != db::kNoEntity) {
            if (const auto item = media.byId(entry.mediaId)) {
                title = item->artist.empty()
                    ? QString::fromStdString(item->title)
                    : QString("%1 — %2").arg(QString::fromStdString(item->artist),
                                             QString::fromStdString(item->title));
            }
        }

        table_->setItem(row, 0, new QTableWidgetItem(QString::fromStdString(entry.scheduledUtc)));
        table_->setItem(row, 1, new QTableWidgetItem(
            QString::fromStdString(db::toString(entry.elementType))));
        table_->setItem(row, 2, new QTableWidgetItem(title));
        table_->setItem(row, 3, new QTableWidgetItem(
            formatDuration(static_cast<double>(entry.durationMs) / 1000.0)));

        auto* state = new QTableWidgetItem(QString::fromStdString(entry.state));
        if (entry.state == "error")            { state->setForeground(Theme::colours().critical); ++errors; }
        else if (entry.state == "unresolved")  { state->setForeground(Theme::colours().warning); ++unresolved; }
        else if (entry.state == "cued")        state->setForeground(Theme::colours().cued);
        table_->setItem(row, 4, state);
    }

    summary_->setText(tr("%1 entries · %2 unresolved · %3 errors")
        .arg(entries.size()).arg(unresolved).arg(errors));
}

// -------------------------------------------------------------- CartwallPanel

CartwallPanel::CartwallPanel(EngineBridge& engine, QWidget* parent)
    : QWidget(parent), engine_(engine) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* hint = new QLabel(tr("Click to fire · right-click to assign"));
    hint->setStyleSheet(QString("color: %1;").arg(Theme::colours().textDim.name()));
    layout->addWidget(hint);

    auto* gridWidget = new QWidget;
    grid_ = new QGridLayout(gridWidget);
    grid_->setSpacing(6);

    constexpr int kColumns = 4;
    constexpr int kRows    = 4;
    for (int slot = 0; slot < kColumns * kRows; ++slot) {
        auto* button = new QPushButton(tr("empty"));
        button->setMinimumHeight(58);
        button->setContextMenuPolicy(Qt::CustomContextMenu);

        connect(button, &QPushButton::clicked, this, [this, slot] {
            if (slot < assigned_.size() && assigned_[slot] > 0)
                engine_.fireCart(assigned_[slot], 0.0);
            else
                assignCart(slot);
        });
        connect(button, &QPushButton::customContextMenuRequested, this,
                [this, slot] { assignCart(slot); });

        buttons_.push_back(button);
        assigned_.push_back(0);
        grid_->addWidget(button, slot / kColumns, slot % kColumns);
    }

    // Buttons keep a fixed, thumb-sized height rather than stretching to fill
    // the dock: a cart button that changes size when the panel is resized is
    // a button an operator can miss under pressure.
    layout->addWidget(gridWidget);
    layout->addStretch(1);
}

void CartwallPanel::assignCart(int slot) {
    auto* database = engine_.database();
    if (database == nullptr) return;

    db::MediaRepository media(*database);
    db::CategoryRepository categories(*database);

    // Offer jingles, sweepers and beds first: that is what a cartwall holds.
    std::vector<db::MediaItem> candidates;
    for (const auto& category : categories.forStation(engine_.stationId())) {
        if (category.kind == db::CategoryKind::Music) continue;
        const auto items = media.inCategory(category.id);
        candidates.insert(candidates.end(), items.begin(), items.end());
    }
    if (candidates.empty()) {
        for (const auto& category : categories.forStation(engine_.stationId())) {
            const auto items = media.inCategory(category.id);
            candidates.insert(candidates.end(), items.begin(), items.end());
        }
    }
    if (candidates.empty()) return;

    QStringList names;
    for (const auto& item : candidates) names << QString::fromStdString(item.title);

    bool accepted = false;
    const auto choice = QInputDialog::getItem(this, tr("Assign cart"),
                                              tr("Slot %1").arg(slot + 1), names, 0, false,
                                              &accepted);
    if (!accepted) return;

    const int index = names.indexOf(choice);
    if (index < 0) return;

    assigned_[slot] = static_cast<qint64>(candidates[static_cast<std::size_t>(index)].id);
    buttons_[slot]->setText(choice);
    buttons_[slot]->setToolTip(QString::fromStdString(
        candidates[static_cast<std::size_t>(index)].path));
}

void CartwallPanel::refresh() {}

// ------------------------------------------------------------- ProcessorPanel

ProcessorPanel::ProcessorPanel(EngineBridge& engine, QWidget* parent)
    : QWidget(parent), engine_(engine) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* form = new QFormLayout;
    preset_ = new QComboBox;
    preset_->addItems({ tr("Internet radio"), "FM", "DAB", tr("Podcast"), tr("Transparent") });
    connect(preset_, &QComboBox::currentTextChanged, this, [this](const QString& text) {
        QString name = "Streaming";
        if (text == "FM") name = "FM";
        else if (text == "DAB") name = "DAB";
        else if (text == tr("Podcast")) name = "Podcast";
        else if (text == tr("Transparent")) name = "Transparent";
        engine_.applyProcessorPreset(name);
    });

    enabled_ = new QCheckBox(tr("Processing enabled"));
    enabled_->setChecked(true);
    connect(enabled_, &QCheckBox::toggled, this,
            [this](bool checked) { engine_.setProcessorEnabled(checked); });

    reduction_ = new QLabel("0.0 dB");
    latency_   = new QLabel("0 samples");

    form->addRow(tr("Preset"), preset_);
    form->addRow(QString(), enabled_);
    form->addRow(tr("Limiter reduction"), reduction_);
    form->addRow(tr("Chain latency"), latency_);
    layout->addLayout(form);

    auto* note = new QLabel(tr(
        "The chain runs AGC, gate, EQ, dynamic EQ, de-esser, multiband, exciter, "
        "stereo tools, phase rotation and the maximiser, in that order. Presets set "
        "the loudness target and true-peak ceiling for the delivery path."));
    note->setWordWrap(true);
    note->setStyleSheet(QString("color: %1;").arg(Theme::colours().textDim.name()));
    layout->addWidget(note);
    layout->addStretch(1);
}

void ProcessorPanel::applySnapshot(const EngineSnapshot& snapshot) {
    reduction_->setText(QString("%1 dB").arg(snapshot.limiterReductionDb, 0, 'f', 1));
    if (auto* station = engine_.station())
        latency_->setText(tr("%1 samples").arg(station->processor().latencyFrames()));
}

// ---------------------------------------------------------------- HealthPanel

HealthPanel::HealthPanel(EngineBridge& engine, QWidget* parent)
    : QWidget(parent), engine_(engine) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* status = new QGroupBox(tr("Station"));
    auto* statusForm = new QFormLayout(status);
    deadAir_ = new QLabel(tr("OK"));
    timing_  = new QLabel("--");
    queue_   = new QLabel("--");
    statusForm->addRow(tr("Programme"), deadAir_);
    statusForm->addRow(tr("Block timing"), timing_);
    statusForm->addRow(tr("Log depth"), queue_);
    layout->addWidget(status);

    streams_ = new QTableWidget(0, 4);
    streams_->setHorizontalHeaderLabels({ tr("Target"), tr("State"), tr("Buffer"), tr("Detail") });
    streams_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    streams_->verticalHeader()->setVisible(false);
    streams_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(new QLabel(tr("Streaming")));
    layout->addWidget(streams_);

    events_ = new QTableWidget(0, 4);
    events_->setHorizontalHeaderLabels({ tr("When (UTC)"), tr("Severity"), tr("Source"),
                                         tr("Message") });
    events_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    events_->verticalHeader()->setVisible(false);
    events_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(new QLabel(tr("Recent events")));
    layout->addWidget(events_, 1);

    auto* streamTimer = new QTimer(this);
    connect(streamTimer, &QTimer::timeout, this, [this] {
        const auto rows = engine_.streamStatus();
        streams_->setRowCount(rows.size());
        for (int row = 0; row < rows.size(); ++row) {
            const auto& target = rows[row];
            streams_->setItem(row, 0, new QTableWidgetItem(target.name));

            auto* state = new QTableWidgetItem(target.state);
            state->setForeground(target.state == "connected" ? Theme::colours().ok
                                                             : Theme::colours().warning);
            streams_->setItem(row, 1, state);
            streams_->setItem(row, 2, new QTableWidgetItem(
                QString("%1 %").arg(target.bufferFill, 0, 'f', 0)));
            streams_->setItem(row, 3, new QTableWidgetItem(target.detail));
        }
    });
    streamTimer->start(1000);
}

void HealthPanel::applySnapshot(const EngineSnapshot& snapshot) {
    if (snapshot.deadAir) {
        deadAir_->setText(tr("DEAD AIR for %1 s").arg(snapshot.silentSeconds, 0, 'f', 1));
        deadAir_->setStyleSheet(QString("color: %1; font-weight: 700;")
            .arg(Theme::colours().critical.name()));
    } else {
        deadAir_->setText(tr("On air, audio present"));
        deadAir_->setStyleSheet(QString("color: %1;").arg(Theme::colours().ok.name()));
    }

    // Block timing is the early warning for a machine that cannot keep up:
    // it degrades long before anything is audible.
    timing_->setText(tr("avg %1 µs · peak %2 µs · %3 blocks")
        .arg(snapshot.averageBlockMicros, 0, 'f', 1)
        .arg(snapshot.peakBlockMicros, 0, 'f', 1)
        .arg(snapshot.blocksProcessed));

    queue_->setText(tr("%1 items queued").arg(snapshot.queuedItems));
    queue_->setStyleSheet(QString("color: %1;").arg(
        snapshot.queuedItems < 3 ? Theme::colours().warning.name()
                                 : Theme::colours().text.name()));
}

void HealthPanel::appendAlert(int severity, const QString& source, const QString& message) {
    events_->insertRow(0);
    events_->setItem(0, 0, new QTableWidgetItem(
        QDateTime::currentDateTimeUtc().toString("HH:mm:ss")));

    auto* level = new QTableWidgetItem(severity >= 2 ? tr("critical") : tr("warning"));
    level->setForeground(severity >= 2 ? Theme::colours().critical : Theme::colours().warning);
    events_->setItem(0, 1, level);
    events_->setItem(0, 2, new QTableWidgetItem(source));
    events_->setItem(0, 3, new QTableWidgetItem(message));

    while (events_->rowCount() > 200) events_->removeRow(events_->rowCount() - 1);
}

void HealthPanel::refreshEvents() {
    auto* database = engine_.database();
    if (database == nullptr) return;

    auto stmt = database->prepare(
        "SELECT occurred_utc,severity,source,message FROM health_event "
        "WHERE station_id=? ORDER BY id DESC LIMIT 100");
    stmt.bind(1, engine_.stationId());

    events_->setRowCount(0);
    while (stmt.step()) {
        const int row = events_->rowCount();
        events_->insertRow(row);
        events_->setItem(row, 0, new QTableWidgetItem(QString::fromStdString(stmt.columnText(0))));

        const auto severity = QString::fromStdString(stmt.columnText(1));
        auto* level = new QTableWidgetItem(severity);
        level->setForeground(severity == "critical" ? Theme::colours().critical
                                                     : Theme::colours().warning);
        events_->setItem(row, 1, level);
        events_->setItem(row, 2, new QTableWidgetItem(QString::fromStdString(stmt.columnText(2))));
        events_->setItem(row, 3, new QTableWidgetItem(QString::fromStdString(stmt.columnText(3))));
    }
}

// --------------------------------------------------------------- RoutingPanel

RoutingPanel::RoutingPanel(EngineBridge& engine, QWidget* parent)
    : QWidget(parent), engine_(engine) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    auto* hint = new QLabel(tr("Tick a crosspoint to patch a source to a destination. "
                               "Changes crossfade over a few milliseconds, so patching "
                               "on air is silent."));
    hint->setWordWrap(true);
    hint->setStyleSheet(QString("color: %1;").arg(Theme::colours().textDim.name()));
    layout->addWidget(hint);

    grid_ = new QTableWidget(0, 0);
    grid_->verticalHeader()->setVisible(true);
    layout->addWidget(grid_, 1);

    connect(grid_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (updating_) return;
        if (auto* station = engine_.station())
            station->routing().setConnected(static_cast<std::size_t>(item->row()),
                                            static_cast<std::size_t>(item->column()),
                                            item->checkState() == Qt::Checked);
    });

    QTimer::singleShot(0, this, &RoutingPanel::refresh);
}

void RoutingPanel::refresh() {
    auto* station = engine_.station();
    if (station == nullptr) return;

    const auto sources      = station->routing().sourceCount();
    const auto destinations = station->routing().destinationCount();

    updating_ = true;
    grid_->setRowCount(static_cast<int>(sources));
    grid_->setColumnCount(static_cast<int>(destinations));

    QStringList sourceNames, destinationNames;
    for (std::size_t i = 0; i < sources; ++i) sourceNames << tr("Src %1").arg(i + 1);
    for (std::size_t i = 0; i < destinations; ++i) destinationNames << tr("Dst %1").arg(i + 1);
    grid_->setVerticalHeaderLabels(sourceNames);
    grid_->setHorizontalHeaderLabels(destinationNames);

    for (std::size_t s = 0; s < sources; ++s) {
        for (std::size_t d = 0; d < destinations; ++d) {
            auto* item = new QTableWidgetItem;
            item->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled);
            item->setCheckState(station->routing().connected(s, d) ? Qt::Checked : Qt::Unchecked);
            grid_->setItem(static_cast<int>(s), static_cast<int>(d), item);
        }
    }
    grid_->resizeColumnsToContents();
    updating_ = false;
}

// ---------------------------------------------------------------- PluginPanel

PluginPanel::PluginPanel(EngineBridge& engine, QWidget* parent)
    : QWidget(parent), engine_(engine) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);

    tree_ = new QTreeWidget;
    tree_->setHeaderLabels({ tr("Plugin"), tr("Version"), tr("Vendor"), tr("Detail") });
    tree_->setColumnWidth(0, 240);
    layout->addWidget(tree_, 1);

    auto* rescan = new QPushButton(tr("Rescan plugin folders"));
    connect(rescan, &QPushButton::clicked, this, [this] {
        for (const auto& directory : engine::PluginHost::defaultSearchPaths())
            engine_.plugins().scan(directory);
        refresh();
    });
    layout->addWidget(rescan);

    QTimer::singleShot(0, this, &PluginPanel::refresh);
}

void PluginPanel::refresh() {
    tree_->clear();
    for (const auto& plugin : engine_.plugins().available()) {
        auto* item = new QTreeWidgetItem(tree_);
        if (plugin.loaded) {
            item->setText(0, QString::fromStdString(plugin.displayName));
            item->setText(1, QString::fromStdString(plugin.version));
            item->setText(2, QString::fromStdString(plugin.vendor));
            item->setText(3, QString::fromStdString(plugin.description));

            if (auto module = engine_.plugins().instantiate(plugin.identifier)) {
                for (const auto& parameter : module->parameters()) {
                    auto* child = new QTreeWidgetItem(item);
                    child->setText(0, QString::fromUtf8(parameter.displayName));
                    child->setText(3, tr("%1 .. %2 %3, default %4")
                        .arg(parameter.minimum).arg(parameter.maximum)
                        .arg(QString::fromUtf8(parameter.unit)).arg(parameter.defaultValue));
                }
            }
        } else {
            // Rejected plugins are shown, not hidden: an operator needs to know
            // why a processor they installed is not in the list.
            item->setText(0, QString::fromStdString(plugin.path.filename().string()));
            item->setText(1, tr("rejected"));
            item->setText(3, QString::fromStdString(plugin.error));
            item->setForeground(1, Theme::colours().critical);
        }
    }
    tree_->expandAll();
}

} // namespace cw::studio
