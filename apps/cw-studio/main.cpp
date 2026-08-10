// CarrierWave Studio - application entry point

#include "src/EngineBridge.hpp"
#include "src/MainWindow.hpp"
#include "src/Theme.hpp"

#include "cw/core/Application.hpp"
#include "cw/core/Logger.hpp"
#include "cw/core/Version.hpp"
#include "cw/db/Repositories.hpp"

#include <QApplication>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QInputDialog>
#include <QMessageBox>
#include <QTimer>

using namespace cw;

namespace {

/// Picks a station when none was given on the command line. A studio machine
/// usually serves one station, but a shared engineering workstation does not,
/// so the choice is offered rather than guessed.
QString chooseStation(const QString& databasePath, QString& error) {
    try {
        db::Database database(databasePath.toStdString());
        database.migrate();

        db::StationRepository stations(database);
        const auto all = stations.all(true);

        if (all.empty()) {
            error = QObject::tr(
                "No stations exist in %1.\n\n"
                "Create one first:\n    cw-cli init --station \"Your FM\"").arg(databasePath);
            return {};
        }
        if (all.size() == 1) return QString::fromStdString(all.front().name);

        QStringList names;
        for (const auto& station : all) names << QString::fromStdString(station.name);

        bool accepted = false;
        const auto chosen = QInputDialog::getItem(nullptr, QObject::tr("Select station"),
                                                  QObject::tr("Station"), names, 0, false,
                                                  &accepted);
        if (!accepted) return {};
        return chosen;

    } catch (const std::exception& exception) {
        error = QObject::tr("Cannot open %1: %2").arg(databasePath, exception.what());
        return {};
    }
}

} // namespace

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    QApplication::setApplicationName("CarrierWave Studio");
    QApplication::setOrganizationName("CarrierWave Systems");
    QApplication::setApplicationVersion(QString::fromUtf8(core::kVersionString.data(),
                                   static_cast<int>(core::kVersionString.size())));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QObject::tr("CarrierWave Studio — professional radio broadcast suite"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption stationOption({ "s", "station" },
        QObject::tr("Station to open."), "name");
    QCommandLineOption databaseOption({ "d", "database" },
        QObject::tr("Station database file."), "path");
    QCommandLineOption lightOption("light", QObject::tr("Start with the light theme."));
    // Renders the window to a PNG and exits. Used to generate documentation
    // images and to catch layout regressions in CI, where there is no display.
    QCommandLineOption captureOption("capture",
        QObject::tr("Render the window to a PNG file and exit."), "file");
    QCommandLineOption captureDelayOption("capture-delay",
        QObject::tr("Milliseconds to run before capturing."), "ms", "1500");
    QCommandLineOption onAirOption("on-air",
        QObject::tr("Start in automatic mode immediately."));
    parser.addOption(stationOption);
    parser.addOption(databaseOption);
    parser.addOption(lightOption);
    parser.addOption(captureOption);
    parser.addOption(captureDelayOption);
    parser.addOption(onAirOption);
    parser.process(application);

    core::Logger::instance().setLevel(core::LogLevel::Info);
    core::Logger::instance().addSink(std::make_shared<core::ConsoleSink>());

    studio::Theme::apply(application,
        parser.isSet(lightOption) ? studio::ThemeMode::Light : studio::ThemeMode::Dark);

    const auto paths = core::ApplicationPaths::defaults();
    paths.ensureExist();

    QString databasePath = parser.value(databaseOption);
    if (databasePath.isEmpty())
        databasePath = QString::fromStdString((paths.dataDir / "carrierwave.db").string());

    QString stationName = parser.value(stationOption);
    if (stationName.isEmpty()) {
        QString error;
        stationName = chooseStation(databasePath, error);
        if (stationName.isEmpty()) {
            QMessageBox::critical(nullptr, QObject::tr("CarrierWave Studio"),
                error.isEmpty() ? QObject::tr("No station was selected.") : error);
            return 1;
        }
    }

    studio::EngineBridge engine;
    if (const auto error = engine.open(databasePath, stationName); !error.isEmpty()) {
        QMessageBox::critical(nullptr, QObject::tr("CarrierWave Studio"), error);
        return 1;
    }

    studio::MainWindow window(engine);
    window.show();

    // The engine renders from the moment the studio opens, even before anything
    // is put to air: metering, dead-air detection and the processing chain all
    // need to be live so the operator can check the signal path first.
    engine.start();

    if (parser.isSet(onAirOption)) engine.setAutomationMode(engine::AutomationMode::Automatic);

    if (parser.isSet(captureOption)) {
        const auto file  = parser.value(captureOption);
        const int  delay = parser.value(captureDelayOption).toInt();
        // Let the engine produce a few frames first, so the meters and the
        // spectrum show real data rather than an empty startup state.
        QTimer::singleShot(delay, &application, [&] {
            const bool saved = window.grab().save(file);
            core::Logger::instance().log(saved ? core::LogLevel::Info : core::LogLevel::Error,
                                         "studio",
                                         saved ? "captured " + file.toStdString()
                                               : "capture failed: " + file.toStdString());
            application.quit();
        });
    }

    const int result = application.exec();
    engine.stop();
    return result;
}
