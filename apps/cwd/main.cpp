// CarrierWave Daemon - headless 24/7 playout and streaming service
//
// This is the process that actually keeps a station on air. It has no UI
// dependency at all, so it runs on a rack server, in a container, or as a
// Windows service, and the studio application attaches to it when a presenter
// sits down.

#include "cw/core/Application.hpp"
#include "cw/core/Logger.hpp"
#include "cw/core/Version.hpp"
#include "cw/db/CredentialStore.hpp"
#include "cw/db/Repositories.hpp"
#include "cw/engine/Automation.hpp"
#include "cw/stream/Streaming.hpp"

#include <atomic>
#include <csignal>
#include <chrono>
#include <iostream>
#include <thread>

using namespace cw;

namespace {

std::atomic<bool> g_running{true};

void handleSignal(int) { g_running.store(false); }

/// Fallback rotation: an endless emergency bed guarantees the station never
/// falls silent, even if the library, the log and the network all fail at once.
std::shared_ptr<engine::ISampleSource> makeEmergencySource(engine::DeckCue& cue,
                                                           core::SampleRate sampleRate,
                                                           const std::filesystem::path& bedPath) {
    cue = engine::DeckCue{};
    cue.title = "Emergency fallback";

    if (!bedPath.empty() && std::filesystem::exists(bedPath)) {
        auto source = std::make_shared<engine::WavFileSource>(bedPath);
        if (source->valid()) {
            cue.cueOutMs = static_cast<std::int64_t>(
                1000.0 * static_cast<double>(source->lengthFrames()) / source->sampleRate());
            return source;
        }
    }
    // Nothing usable on disk: a quiet reference tone is still better than dead
    // air, because downstream silence detectors stay quiet and the fault is
    // audible to anyone monitoring.
    return std::make_shared<engine::ToneSource>(sampleRate, 2, 440.0, -30.0);
}

} // namespace

int main(int argc, char** argv) {
    std::string stationName;
    std::filesystem::path databasePath;
    std::filesystem::path emergencyBed;
    bool automatic = true;

    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--station" && i + 1 < argc)       stationName  = argv[++i];
        else if (argument == "--database" && i + 1 < argc) databasePath = argv[++i];
        else if (argument == "--bed" && i + 1 < argc)      emergencyBed = argv[++i];
        else if (argument == "--live-assist")             automatic    = false;
        else if (argument == "--version") {
            std::cout << core::kProductName << " daemon " << core::kVersionString << "\n";
            return 0;
        } else if (argument == "--help") {
            std::cout << "Usage: cwd --station NAME [--database PATH] [--bed FILE.wav] "
                         "[--live-assist]\n";
            return 0;
        }
    }

    if (stationName.empty()) {
        std::cerr << "error: --station is required\n";
        return 2;
    }

    core::Application application;
    application.installCrashHandlers();
    application.start();

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    try {
        if (databasePath.empty()) databasePath = application.paths().dataDir / "carrierwave.db";
        db::Database database(databasePath);
        database.migrate();

        db::StationRepository stations(database);
        const auto station = stations.byName(stationName);
        if (!station) {
            CW_LOG_CRIT("cwd", "station '{}' not found in {}", stationName, databasePath.string());
            return 1;
        }

        db::MediaRepository      media(database);
        db::HistoryRepository    history(database);
        db::ScheduleRepository   schedule(database);
        db::StreamTargetRepository targets(database);

        const core::AudioFormat format{ 48000.0, 2, 1024 };

        engine::AutomationEngine automation(application.bus(), schedule, media, history);
        automation.setStation(station->id);
        automation.setFallbackProvider([&](engine::DeckCue& cue) {
            return makeEmergencySource(cue, format.sampleRate, emergencyBed);
        });

        engine::StationEngine engineHost(application.bus(), automation);
        engineHost.prepare(format);

        stream::StreamManager streams;
        streams.prepare(format);

        // Stream credentials are AES-256-GCM encrypted at rest. The master
        // passphrase comes from the environment or a permission-restricted
        // file, because a daemon that must come back on air unattended after a
        // power cut cannot ask anyone to type it.
        const auto configuredTargets = targets.forStation(station->id, true);
        if (!configuredTargets.empty()) {
            const auto passphrase = db::CredentialStore::passphraseFromEnvironment();
            if (!passphrase) {
                CW_LOG_ERROR("cwd", "{} stream target(s) configured but neither "
                                    "CW_MASTER_PASSPHRASE nor CW_MASTER_PASSPHRASE_FILE is set - "
                                    "streaming is disabled, playout continues",
                             configuredTargets.size());
            } else {
                db::CredentialStore credentials(database, *passphrase);
                if (!credentials.verifyPassphrase()) {
                    CW_LOG_CRIT("cwd", "the master passphrase is wrong - streaming is disabled");
                } else {
                    for (const auto& target : configuredTargets) {
                        const auto key = target.credentialKey.empty()
                            ? "stream.password." + target.name
                            : target.credentialKey;
                        try {
                            if (const auto password = credentials.retrieve(key)) {
                                streams.addTarget(target, *password);
                            } else {
                                CW_LOG_ERROR("cwd", "no stored credential for target '{}' "
                                                    "(key '{}')", target.name, key);
                            }
                        } catch (const db::DatabaseError& error) {
                            CW_LOG_CRIT("cwd", "target '{}': {}", target.name, error.what());
                        }
                    }
                }
            }
        }

        // Session restore after an unclean shutdown.
        if (application.recoveredFromCrash())
            CW_LOG_WARN("cwd", "restoring session after an unclean shutdown");

        automation.refillQueue();
        automation.setMode(automatic ? engine::AutomationMode::Automatic
                                     : engine::AutomationMode::LiveAssist);
        automation.start();
        streams.startAll();

        auto healthSubscription = application.bus().subscribe<core::HealthAlertEvent>(
            [&](const core::HealthAlertEvent& event) {
                CW_LOG_WARN("health", "[{}] {}", event.source, event.message);
                auto stmt = database.prepare(
                    "INSERT INTO health_event (station_id,severity,source,message) VALUES (?,?,?,?)");
                stmt.bind(1, station->id)
                    .bind(2, event.severity == core::HealthAlertEvent::Severity::Critical
                                 ? "critical" : "warning")
                    .bind(3, event.source).bind(4, event.message);
                stmt.execute();
            });

        auto itemSubscription = application.bus().subscribe<engine::ItemStartedEvent>(
            [&](const engine::ItemStartedEvent& event) {
                streams.setMetadata(event.title, event.artist);
                CW_LOG_INFO("cwd", "now playing: {} - {}", event.artist, event.title);
            });

        CW_LOG_INFO("cwd", "{} on air for '{}' ({} stream targets)",
                    core::kProductName, station->name, streams.targetCount());

        // Real-time render loop. On a production install this is driven by the
        // audio device callback; without a device we pace against the wall clock
        // so the daemon still runs correctly headless, in CI and in containers.
        dsp::AudioBuffer programme(format.channels, format.blockFrames);
        const auto blockDuration = std::chrono::duration<double>(
            static_cast<double>(format.blockFrames) / format.sampleRate);
        auto nextDeadline = std::chrono::steady_clock::now();
        auto lastTick     = std::chrono::steady_clock::now();

        while (g_running.load(std::memory_order_acquire)) {
            auto view = programme.view();
            engineHost.processBlock(view);
            streams.submit(view);

            const auto now = std::chrono::steady_clock::now();
            if (now - lastTick > std::chrono::milliseconds(100)) {
                lastTick = now;
                automation.tick();
                application.bus().pump();

                const auto health = engineHost.health();
                if (health.deadAir)
                    CW_LOG_ERROR("cwd", "dead air for {:.1f} s", health.silentSeconds);
            }

            nextDeadline += std::chrono::duration_cast<std::chrono::steady_clock::duration>(blockDuration);
            std::this_thread::sleep_until(nextDeadline);
        }

        CW_LOG_INFO("cwd", "shutting down");
        streams.stopAll();
        automation.stop();
        application.shutdown();
        return 0;

    } catch (const std::exception& error) {
        CW_LOG_CRIT("cwd", "fatal: {}", error.what());
        return 1;
    }
}
