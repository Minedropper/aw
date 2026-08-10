// CarrierWave Broadcast Suite - Asynchronous structured logger
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cw::core {

enum class LogLevel : std::uint8_t { Trace = 0, Debug, Info, Warn, Error, Critical, Off };

[[nodiscard]] std::string_view toString(LogLevel level) noexcept;
[[nodiscard]] LogLevel         logLevelFromString(std::string_view text) noexcept;

struct LogRecord {
    std::chrono::system_clock::time_point timestamp{};
    LogLevel                              level{LogLevel::Info};
    std::string                           channel;
    std::string                           message;
    std::uint64_t                         threadId{};
};

class ILogSink {
public:
    virtual ~ILogSink() = default;
    virtual void write(const LogRecord& record) = 0;
    virtual void flush() {}
};

/// Console sink with ANSI colouring (auto-disabled when not a TTY).
class ConsoleSink final : public ILogSink {
public:
    explicit ConsoleSink(bool colour = true);
    void write(const LogRecord& record) override;
    void flush() override;
private:
    bool colour_;
};

/// Size-rotating file sink. Used for the operator audit trail and the service log.
class RotatingFileSink final : public ILogSink {
public:
    RotatingFileSink(std::filesystem::path path, std::uintmax_t maxBytes, int maxFiles);
    ~RotatingFileSink() override;
    void write(const LogRecord& record) override;
    void flush() override;
private:
    void rotateIfNeeded();
    std::filesystem::path path_;
    std::uintmax_t        maxBytes_;
    int                   maxFiles_;
    std::ofstream         stream_;
    std::uintmax_t        written_{0};
    std::mutex            mutex_;
};

/// Process-wide logger. Formatting happens on the caller thread; I/O happens on a
/// dedicated writer thread so that a stalled disk cannot stall automation.
class Logger {
public:
    static Logger& instance();

    void addSink(std::shared_ptr<ILogSink> sink);
    void setLevel(LogLevel level) noexcept { level_.store(level, std::memory_order_relaxed); }
    [[nodiscard]] LogLevel level() const noexcept { return level_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool enabled(LogLevel l) const noexcept { return l >= level(); }

    void log(LogLevel level, std::string channel, std::string message);
    void flush();
    void shutdown();

private:
    Logger();
    ~Logger();
    void writerLoop();

    std::atomic<LogLevel>                   level_{LogLevel::Info};
    std::vector<std::shared_ptr<ILogSink>>  sinks_;
    std::mutex                              sinkMutex_;

    std::vector<LogRecord>                  queue_;
    std::mutex                              queueMutex_;
    std::condition_variable                 queueCv_;
    std::atomic<bool>                       running_{true};
    std::atomic<std::uint64_t>              dropped_{0};
    std::thread                             writer_;
};

template <typename... Args>
void logf(LogLevel level, std::string_view channel, std::format_string<Args...> fmt, Args&&... args) {
    auto& logger = Logger::instance();
    if (!logger.enabled(level)) return;
    logger.log(level, std::string(channel), std::format(fmt, std::forward<Args>(args)...));
}

} // namespace cw::core

#define CW_LOG_TRACE(ch, ...) ::cw::core::logf(::cw::core::LogLevel::Trace,    ch, __VA_ARGS__)
#define CW_LOG_DEBUG(ch, ...) ::cw::core::logf(::cw::core::LogLevel::Debug,    ch, __VA_ARGS__)
#define CW_LOG_INFO(ch, ...)  ::cw::core::logf(::cw::core::LogLevel::Info,     ch, __VA_ARGS__)
#define CW_LOG_WARN(ch, ...)  ::cw::core::logf(::cw::core::LogLevel::Warn,     ch, __VA_ARGS__)
#define CW_LOG_ERROR(ch, ...) ::cw::core::logf(::cw::core::LogLevel::Error,    ch, __VA_ARGS__)
#define CW_LOG_CRIT(ch, ...)  ::cw::core::logf(::cw::core::LogLevel::Critical, ch, __VA_ARGS__)
