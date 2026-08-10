#include "MainWindow.hpp"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDockWidget>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>
#include <QToolBar>
#include <QTimer>

namespace cw::studio {

MainWindow::MainWindow(EngineBridge& engine, QWidget* parent)
    : QMainWindow(parent), engine_(engine) {
    setWindowTitle(tr("CarrierWave Studio — %1").arg(engine.stationName()));
    setDockOptions(AnimatedDocks | AllowNestedDocks | AllowTabbedDocks | GroupedDragging);
    setDockNestingEnabled(true);

    // The transport bar is a fixed toolbar, not a dock: it carries the on-air
    // state and must never be closed, moved or tabbed behind something else.
    transport_ = new TransportPanel(engine_);
    auto* transportBar = addToolBar(tr("Transport"));
    transportBar->setObjectName("transportBar");
    transportBar->setMovable(false);
    transportBar->setFloatable(false);
    transportBar->addWidget(transport_);
    transport_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);

    // The decks occupy the centre. They are what the operator looks at most,
    // and a central widget expands to fill whatever the docks leave behind.
    decks_     = new DecksPanel(engine_);
    setCentralWidget(decks_);

    metering_  = new MeteringPanel(engine_);
    mixer_     = new MixerPanel(engine_);
    library_   = new LibraryPanel(engine_);
    log_       = new LogPanel(engine_);
    cartwall_  = new CartwallPanel(engine_);
    processor_ = new ProcessorPanel(engine_);
    health_    = new HealthPanel(engine_);
    routing_   = new RoutingPanel(engine_);
    plugins_   = new PluginPanel(engine_);

    addPanel(tr("Metering"),   metering_,  Qt::RightDockWidgetArea,  "dockMetering");
    addPanel(tr("Log"),        log_,       Qt::BottomDockWidgetArea, "dockLog");
    addPanel(tr("Library"),    library_,   Qt::BottomDockWidgetArea, "dockLibrary");
    addPanel(tr("Cartwall"),   cartwall_,  Qt::LeftDockWidgetArea,   "dockCartwall");
    addPanel(tr("Mixer"),      mixer_,     Qt::LeftDockWidgetArea,   "dockMixer");
    addPanel(tr("Processing"), processor_, Qt::RightDockWidgetArea,  "dockProcessor");
    addPanel(tr("Health"),     health_,    Qt::RightDockWidgetArea,  "dockHealth");
    addPanel(tr("Routing"),    routing_,   Qt::BottomDockWidgetArea, "dockRouting");
    addPanel(tr("Plugins"),    plugins_,   Qt::BottomDockWidgetArea, "dockPlugins");

    applyDefaultLayout();
    buildMenus();
    buildStatusBar();

    connect(&engine_, &EngineBridge::snapshotReady, this, &MainWindow::onSnapshot);
    connect(&engine_, &EngineBridge::itemStarted, this, &MainWindow::onItemStarted);
    connect(&engine_, &EngineBridge::healthAlert, this, &MainWindow::onHealthAlert);
    connect(&engine_, &EngineBridge::logMessage, this, &MainWindow::onLogMessage);

    connect(library_, &LibraryPanel::insertRequested, this, [this](qint64 mediaId) {
        engine_.insertMedia(static_cast<db::EntityId>(mediaId));
        statusMessage_->setText(tr("Inserted into playout"));
    });

    library_->refresh();
    log_->refresh();
    health_->refreshEvents();

    // The log view refreshes on a slow timer rather than on every snapshot:
    // it is a database read, and doing it at frame rate would be wasteful.
    auto* slowTimer = new QTimer(this);
    connect(slowTimer, &QTimer::timeout, this, [this] { log_->refresh(); });
    slowTimer->start(10000);

    resize(1600, 980);
    loadWorkspace("default");
}

QDockWidget* MainWindow::addPanel(const QString& title, QWidget* widget, Qt::DockWidgetArea area,
                                  const QString& objectName) {
    auto* dock = new QDockWidget(title, this);
    dock->setObjectName(objectName);   // required for saveState/restoreState
    dock->setWidget(widget);
    dock->setAllowedAreas(Qt::AllDockWidgetAreas);
    addDockWidget(area, dock);
    docks_.insert(objectName, dock);
    return dock;
}

void MainWindow::applyDefaultLayout() {
    // Decks across the top, metering and health on the right, log and library
    // tabbed at the bottom: the arrangement a self-op presenter actually uses.
    tabifyDockWidget(docks_["dockLog"], docks_["dockLibrary"]);
    tabifyDockWidget(docks_["dockLibrary"], docks_["dockRouting"]);
    tabifyDockWidget(docks_["dockRouting"], docks_["dockPlugins"]);
    docks_["dockLog"]->raise();

    tabifyDockWidget(docks_["dockMetering"], docks_["dockProcessor"]);
    tabifyDockWidget(docks_["dockProcessor"], docks_["dockHealth"]);
    docks_["dockMetering"]->raise();

    tabifyDockWidget(docks_["dockCartwall"], docks_["dockMixer"]);
    docks_["dockCartwall"]->raise();

    resizeDocks({ docks_["dockMetering"] }, { 400 }, Qt::Horizontal);
    resizeDocks({ docks_["dockCartwall"] }, { 300 }, Qt::Horizontal);
    resizeDocks({ docks_["dockLog"] }, { 260 }, Qt::Vertical);
}

void MainWindow::buildMenus() {
    auto* stationMenu = menuBar()->addMenu(tr("&Station"));
    stationMenu->addAction(tr("Reload &log"), this, [this] { log_->refresh(); });
    stationMenu->addAction(tr("Refresh li&brary"), this, [this] { library_->refresh(); });
    stationMenu->addAction(tr("Re-read &queue"), this, [this] {
        engine_.rebuildQueue();
        log_->refresh();
        statusMessage_->setText(tr("Queue re-read from the schedule"));
    });
    stationMenu->addSeparator();
    stationMenu->addAction(tr("E&xit"), this, &QMainWindow::close);

    auto* playoutMenu = menuBar()->addMenu(tr("&Playout"));
    auto* nextAction = playoutMenu->addAction(tr("Start &next item"), this,
                                              [this] { engine_.triggerNext(); });
    nextAction->setShortcut(QKeySequence(Qt::Key_F9));

    playoutMenu->addAction(tr("Fade deck &1"), this, [this] { engine_.fadeDeck(0, 2000.0); });
    playoutMenu->addAction(tr("Fade deck &2"), this, [this] { engine_.fadeDeck(1, 2000.0); });
    playoutMenu->addSeparator();

    auto* automatic = playoutMenu->addAction(tr("&Automatic"), this,
        [this] { engine_.setAutomationMode(engine::AutomationMode::Automatic); });
    automatic->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_A));
    playoutMenu->addAction(tr("&Live assist"), this,
        [this] { engine_.setAutomationMode(engine::AutomationMode::LiveAssist); });
    playoutMenu->addAction(tr("&Off"), this,
        [this] { engine_.setAutomationMode(engine::AutomationMode::Off); });

    auto* viewMenu = menuBar()->addMenu(tr("&View"));
    for (auto it = docks_.begin(); it != docks_.end(); ++it)
        viewMenu->addAction(it.value()->toggleViewAction());

    viewMenu->addSeparator();
    auto* themeAction = viewMenu->addAction(tr("&Light theme"));
    themeAction->setCheckable(true);
    connect(themeAction, &QAction::toggled, this, [this](bool light) {
        themeMode_ = light ? ThemeMode::Light : ThemeMode::Dark;
        Theme::apply(*qobject_cast<QApplication*>(QApplication::instance()), themeMode_);
        update();
    });

    auto* workspaceMenu = menuBar()->addMenu(tr("&Workspace"));
    workspaceMenu->addAction(tr("&Save current layout…"), this, [this] {
        bool accepted = false;
        const auto name = QInputDialog::getText(this, tr("Save workspace"), tr("Name"),
                                                QLineEdit::Normal, "default", &accepted);
        if (accepted && !name.isEmpty()) {
            saveWorkspace(name);
            statusMessage_->setText(tr("Workspace '%1' saved").arg(name));
        }
    });
    workspaceMenu->addAction(tr("&Load layout…"), this, [this] {
        const auto names = workspaces();
        if (names.isEmpty()) {
            QMessageBox::information(this, tr("Workspaces"), tr("No saved layouts yet."));
            return;
        }
        bool accepted = false;
        const auto name = QInputDialog::getItem(this, tr("Load workspace"), tr("Layout"),
                                                names, 0, false, &accepted);
        if (accepted) loadWorkspace(name);
    });
    workspaceMenu->addAction(tr("&Reset to default"), this, [this] {
        applyDefaultLayout();
        statusMessage_->setText(tr("Layout reset"));
    });

    auto* helpMenu = menuBar()->addMenu(tr("&Help"));
    helpMenu->addAction(tr("&About CarrierWave"), this, [this] {
        QMessageBox::about(this, tr("CarrierWave Studio"),
            tr("<h3>CarrierWave Studio</h3>"
               "<p>Professional radio broadcast suite.</p>"
               "<p>Station: <b>%1</b><br>"
               "Loudness target: %2 LUFS, ceiling %3 dBTP</p>")
                .arg(engine_.stationName())
                .arg(engine_.targetLufs(), 0, 'f', 1)
                .arg(engine_.ceilingDbtp(), 0, 'f', 1));
    });
}

void MainWindow::buildStatusBar() {
    statusStation_ = new QLabel(engine_.stationName());
    statusMode_    = new QLabel(tr("Off"));
    statusMessage_ = new QLabel;
    statusAlarm_   = new QLabel;

    statusBar()->addWidget(statusStation_);
    statusBar()->addWidget(statusMode_);
    statusBar()->addWidget(statusMessage_, 1);
    statusBar()->addPermanentWidget(statusAlarm_);
}

void MainWindow::onSnapshot(const EngineSnapshot& snapshot) {
    transport_->applySnapshot(snapshot);
    decks_->applySnapshot(snapshot);
    metering_->applySnapshot(snapshot);
    processor_->applySnapshot(snapshot);
    health_->applySnapshot(snapshot);

    static const char* modeNames[] = { "Off", "Live assist", "Automatic", "Emergency" };
    statusMode_->setText(tr(modeNames[std::clamp(snapshot.automationMode, 0, 3)]));

    // The status bar carries the one thing that must be visible from anywhere
    // in the interface: whether the station is silent.
    if (snapshot.deadAir) {
        statusAlarm_->setText(tr("DEAD AIR %1 s").arg(snapshot.silentSeconds, 0, 'f', 0));
        statusAlarm_->setStyleSheet(QString("color: white; background: %1; padding: 2px 8px;")
            .arg(Theme::colours().critical.name()));
    } else {
        statusAlarm_->setText(QString());
        statusAlarm_->setStyleSheet(QString());
    }
}

void MainWindow::onItemStarted(const QString& title, const QString& artist) {
    statusMessage_->setText(artist.isEmpty() ? tr("Now playing: %1").arg(title)
                                             : tr("Now playing: %1 — %2").arg(artist, title));
    log_->refresh();
}

void MainWindow::onHealthAlert(int severity, const QString& source, const QString& message) {
    health_->appendAlert(severity, source, message);
    statusMessage_->setText(QString("%1: %2").arg(source, message));
}

void MainWindow::onLogMessage(const QString& text) { statusMessage_->setText(text); }

void MainWindow::saveWorkspace(const QString& name) {
    auto* database = engine_.database();
    if (database == nullptr) return;

    // Geometry and dock state are stored together so a restore reproduces the
    // window exactly, including which monitor it was on.
    const QByteArray payload = saveGeometry().toBase64() + "|" + saveState().toBase64();

    try {
        auto stmt = database->prepare(
            "INSERT INTO workspace_layout (user_id,station_id,name,payload,is_default) "
            "VALUES (NULL,?,?,?,0)");
        auto clear = database->prepare(
            "DELETE FROM workspace_layout WHERE station_id=? AND name=? AND user_id IS NULL");
        clear.bind(1, engine_.stationId()).bind(2, name.toStdString());
        clear.execute();

        stmt.bind(1, engine_.stationId()).bind(2, name.toStdString())
            .bind(3, std::string(payload.constData(), static_cast<std::size_t>(payload.size())));
        stmt.execute();
    } catch (const std::exception& error) {
        statusMessage_->setText(tr("Could not save the layout: %1").arg(error.what()));
    }
}

void MainWindow::loadWorkspace(const QString& name) {
    auto* database = engine_.database();
    if (database == nullptr) return;

    try {
        auto stmt = database->prepare(
            "SELECT payload FROM workspace_layout WHERE station_id=? AND name=? "
            "ORDER BY id DESC LIMIT 1");
        stmt.bind(1, engine_.stationId()).bind(2, name.toStdString());
        if (!stmt.step()) return;

        const QByteArray payload = QByteArray::fromStdString(stmt.columnText(0));
        const auto separator = payload.indexOf('|');
        if (separator < 0) return;

        restoreGeometry(QByteArray::fromBase64(payload.left(separator)));
        restoreState(QByteArray::fromBase64(payload.mid(separator + 1)));
        statusMessage_->setText(tr("Workspace '%1' loaded").arg(name));
    } catch (const std::exception&) {
        // A corrupt or older layout must never prevent the studio from opening.
        applyDefaultLayout();
    }
}

QStringList MainWindow::workspaces() const {
    QStringList names;
    auto* database = engine_.database();
    if (database == nullptr) return names;

    try {
        auto stmt = database->prepare(
            "SELECT DISTINCT name FROM workspace_layout WHERE station_id=? ORDER BY name");
        stmt.bind(1, engine_.stationId());
        while (stmt.step()) names << QString::fromStdString(stmt.columnText(0));
    } catch (const std::exception&) { /* an empty list is a fine answer */ }
    return names;
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // Closing the studio must not take the station off air: the engine keeps
    // running in the daemon. Confirm anyway, because the confusion is costly.
    if (engine_.running()) {
        const auto answer = QMessageBox::question(this, tr("Close CarrierWave Studio"),
            tr("Playout is running. Closing the studio window stops this instance "
               "of the engine.\n\nClose anyway?"),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            event->ignore();
            return;
        }
    }
    saveWorkspace("default");
    engine_.stop();
    event->accept();
}

} // namespace cw::studio
