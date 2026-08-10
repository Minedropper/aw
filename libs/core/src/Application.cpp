#include "cw/core/Application.hpp"
#include "cw/core/Version.hpp"

#include <csignal>
#include <cstdlib>
#include <exception>
#include <fstream>

#if defined(_WIN32)
#  include <windows.h>
#  include <shlobj.h>
#endif

namespace cw::core {
namespace {

std::filesystem::path homeDirectory() {
#if defined(_WIN32)
    if (const char* profile = std::getenv("USERPROFILE")) return std::filesystem::path(profile);
    return std::filesystem::current_path();
#else
    if (const char* home = std::getenv("HOME")) return std::filesystem::path(home);
    return std::filesystem::current_path();
#endif
}

std::filesystem::path envPath(const char* name, const std::filesystem::path& fallback) {
    if (const char* value = std::getenv(name); value != nullptr && *value != '\0')
        return std::filesystem::path(value);
    return fallback;
}

Application* g_application = nullptr;

void handleFatalSignal(int signal) {
    CW_LOG_CRIT("app", "fatal signal {} - flushing logs and leaving crash marker", signal);
    Logger::instance().flush();
    std::_Exit(128 + signal);
}

void handleTerminate() {
    CW_LOG_CRIT("app", "std::terminate called");
    Logger::instance().flush();
    std::_Exit(3);
}

} // namespace

ApplicationPaths ApplicationPaths::defaults() {
    ApplicationPaths p;
    const auto home = homeDirectory();

#if defined(_WIN32)
    const auto appData = envPath("APPDATA", home / "AppData" / "Roaming");
    const auto local   = envPath("LOCALAPPDATA", home / "AppData" / "Local");
    p.dataDir       = appData / "CarrierWave";
    p.configDir     = appData / "CarrierWave" / "config";
    p.logDir        = local   / "CarrierWave" / "logs";
    p.cacheDir      = local   / "CarrierWave" / "cache";
    p.audioDir      = home / "Music" / "CarrierWave";
    p.recordingsDir = home / "Music" / "CarrierWave" / "Recordings";
    p.pluginDir     = appData / "CarrierWave" / "plugins";
#elif defined(__APPLE__)
    p.dataDir       = home / "Library" / "Application Support" / "CarrierWave";
    p.configDir     = p.dataDir / "config";
    p.logDir        = home / "Library" / "Logs" / "CarrierWave";
    p.cacheDir      = home / "Library" / "Caches" / "CarrierWave";
    p.audioDir      = home / "Music" / "CarrierWave";
    p.recordingsDir = p.audioDir / "Recordings";
    p.pluginDir     = p.dataDir / "plugins";
#else
    const auto xdgData   = envPath("XDG_DATA_HOME",   home / ".local" / "share");
    const auto xdgConfig = envPath("XDG_CONFIG_HOME", home / ".config");
    const auto xdgCache  = envPath("XDG_CACHE_HOME",  home / ".cache");
    p.dataDir       = xdgData   / "carrierwave";
    p.configDir     = xdgConfig / "carrierwave";
    p.logDir        = xdgData   / "carrierwave" / "logs";
    p.cacheDir      = xdgCache  / "carrierwave";
    p.audioDir      = home / "Music" / "CarrierWave";
    p.recordingsDir = p.audioDir / "Recordings";
    p.pluginDir     = xdgData / "carrierwave" / "plugins";
#endif
    return p;
}

void ApplicationPaths::ensureExist() const {
    std::error_code ec;
    for (const auto* dir : { &dataDir, &configDir, &logDir, &cacheDir, &recordingsDir, &pluginDir })
        std::filesystem::create_directories(*dir, ec);
}

Application::Application(ApplicationPaths paths) : paths_(std::move(paths)) {
    paths_.ensureExist();

    Logger::instance().addSink(std::make_shared<ConsoleSink>());
    Logger::instance().addSink(std::make_shared<RotatingFileSink>(
        paths_.logDir / "carrierwave.log", 32ull * 1024 * 1024, 8));

    const auto marker = paths_.dataDir / ".session-active";
    std::error_code ec;
    recoveredFromCrash_ = std::filesystem::exists(marker, ec);

    g_application = this;
}

Application::~Application() {
    if (running_) shutdown();
    g_application = nullptr;
    Logger::instance().shutdown();
}

void Application::writeCrashMarker() {
    std::ofstream out(paths_.dataDir / ".session-active", std::ios::trunc);
    out << kVersionString << '\n';
}

void Application::clearCrashMarker() {
    std::error_code ec;
    std::filesystem::remove(paths_.dataDir / ".session-active", ec);
}

void Application::installCrashHandlers() {
    std::set_terminate(&handleTerminate);
    std::signal(SIGSEGV, &handleFatalSignal);
    std::signal(SIGABRT, &handleFatalSignal);
    std::signal(SIGFPE,  &handleFatalSignal);
    std::signal(SIGILL,  &handleFatalSignal);
}

void Application::start() {
    if (running_) return;
    running_ = true;
    writeCrashMarker();

    CW_LOG_INFO("app", "{} {} starting", kProductName, kVersionString);
    if (recoveredFromCrash_)
        CW_LOG_WARN("app", "previous session ended unexpectedly - session restore will run");

    bus_.publish(ApplicationStartedEvent{ std::string(kVersionString) });
}

void Application::shutdown() {
    if (!running_) return;
    bus_.publish(ApplicationStoppingEvent{ recoveredFromCrash_ });
    bus_.pump();
    running_ = false;
    clearCrashMarker();
    CW_LOG_INFO("app", "shutdown complete");
    Logger::instance().flush();
}

} // namespace cw::core
