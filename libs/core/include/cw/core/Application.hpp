// CarrierWave Broadcast Suite - process-wide application context
#pragma once

#include "cw/core/EventBus.hpp"
#include "cw/core/Logger.hpp"
#include "cw/core/ServiceContainer.hpp"
#include "cw/core/Types.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace cw::core {

/// Standard on-disk locations, resolved per platform.
struct ApplicationPaths {
    std::filesystem::path dataDir;      ///< databases, station profiles
    std::filesystem::path configDir;    ///< settings, layouts, presets
    std::filesystem::path logDir;
    std::filesystem::path cacheDir;     ///< waveform peaks, fingerprints
    std::filesystem::path audioDir;     ///< default media library root
    std::filesystem::path recordingsDir;
    std::filesystem::path pluginDir;

    [[nodiscard]] static ApplicationPaths defaults();
    void ensureExist() const;
};

/// Events published on the application bus by the core services.
struct ApplicationStartedEvent { std::string version; };
struct ApplicationStoppingEvent { bool crashRecovery{false}; };
struct HealthAlertEvent {
    enum class Severity { Info, Warning, Critical } severity{Severity::Info};
    std::string source;
    std::string message;
};

/// Owns the DI container, the event bus and the process lifetime.
///
/// A crash marker file is written at start-up and removed on a clean shutdown;
/// finding one on launch means the previous session died, which triggers session
/// restore and an entry in the audit log.
class Application {
public:
    explicit Application(ApplicationPaths paths = ApplicationPaths::defaults());
    ~Application();

    Application(const Application&)            = delete;
    Application& operator=(const Application&) = delete;

    [[nodiscard]] ServiceContainer& services() noexcept { return services_; }
    [[nodiscard]] EventBus&         bus() noexcept { return bus_; }
    [[nodiscard]] const ApplicationPaths& paths() const noexcept { return paths_; }

    /// True when the previous run did not shut down cleanly.
    [[nodiscard]] bool recoveredFromCrash() const noexcept { return recoveredFromCrash_; }

    void start();
    void shutdown();
    [[nodiscard]] bool running() const noexcept { return running_; }

    /// Installs terminate/signal handlers that flush logs and mark the session.
    void installCrashHandlers();

private:
    void writeCrashMarker();
    void clearCrashMarker();

    ApplicationPaths paths_;
    ServiceContainer services_;
    EventBus         bus_;
    bool             running_{false};
    bool             recoveredFromCrash_{false};
};

} // namespace cw::core
