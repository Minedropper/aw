// CarrierWave Studio - main window
#pragma once

#include "EngineBridge.hpp"
#include "Panels.hpp"
#include "Theme.hpp"

#include <QMainWindow>
#include <QMap>

class QDockWidget;
class QLabel;

namespace cw::studio {

/// The studio window.
///
/// Every panel is a dock widget, so an operator can arrange the room to suit the
/// show and the machine: a self-op music show wants decks and cartwall large, an
/// engineer commissioning a transmitter wants metering and health large. Layouts
/// are saved per user in the station database rather than in application
/// settings, so they follow the operator to any machine in the building.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    MainWindow(EngineBridge& engine, QWidget* parent = nullptr);

    void saveWorkspace(const QString& name);
    void loadWorkspace(const QString& name);
    [[nodiscard]] QStringList workspaces() const;

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onSnapshot(const EngineSnapshot& snapshot);
    void onItemStarted(const QString& title, const QString& artist);
    void onHealthAlert(int severity, const QString& source, const QString& message);
    void onLogMessage(const QString& text);

private:
    QDockWidget* addPanel(const QString& title, QWidget* widget, Qt::DockWidgetArea area,
                          const QString& objectName);
    void buildMenus();
    void buildStatusBar();
    void applyDefaultLayout();

    EngineBridge& engine_;

    TransportPanel* transport_{nullptr};
    DecksPanel*     decks_{nullptr};
    MeteringPanel*  metering_{nullptr};
    MixerPanel*     mixer_{nullptr};
    LibraryPanel*   library_{nullptr};
    LogPanel*       log_{nullptr};
    CartwallPanel*  cartwall_{nullptr};
    ProcessorPanel* processor_{nullptr};
    HealthPanel*    health_{nullptr};
    RoutingPanel*   routing_{nullptr};
    PluginPanel*    plugins_{nullptr};

    QMap<QString, QDockWidget*> docks_;
    QLabel* statusStation_{nullptr};
    QLabel* statusMode_{nullptr};
    QLabel* statusMessage_{nullptr};
    QLabel* statusAlarm_{nullptr};

    ThemeMode themeMode_{ThemeMode::Dark};
};

} // namespace cw::studio
