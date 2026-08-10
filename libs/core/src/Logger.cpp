#include "cw/core/Logger.hpp"

#include <array>
#include <cstdio>
#include <iostream>
#include <sstream>

#if defined(_WIN32)
#  include <io.h>
#  define CW_ISATTY _isatty
#  define CW_FILENO _fileno
#else
#  include <unistd.h>
#  define CW_ISATTY isatty
#  define CW_FILENO fileno
#endif

namespace cw::core {
namespace {

constexpr std::array<std::string_view, 7> kLevelNames{
    "TRACE", "DEBUG", "INFO", "WARN", "ERROR", "CRIT", "OFF"};

constexpr std::array<std::string_view, 7> kLevelColours{
    "\033[90m", "\033[36m", "\033[32m", "\033[33m", "\033[31m", "\033[1;31m", ""};

std::uint64_t currentThreadId() {
    static thread_local std::uint64_t cached = [] {
        std::ostringstream oss;
        oss << std::this_thread::get_id();
        return static_cast<std::uint64_t>(std::hash<std::string>{}(oss.str()) & 0xffffffULL);
    }();
    return cached;
}

std::string formatRecord(const LogRecord& r) {
    const auto secs = std::chrono::floor<std::chrono::milliseconds>(r.timestamp);
    return std::format("{:%F %T} [{:<5}] [{:>6}] {}: {}\n", secs, toString(r.level),
                       r.threadId, r.channel, r.message);
}

} // namespace

std::string_view toString(LogLevel level) noexcept {
    return kLevelNames[static_cast<std::size_t>(level)];
}

LogLevel logLevelFromString(std::string_view text) noexcept {
    for (std::size_t i = 0; i < kLevelNames.size(); ++i)
        if (text == kLevelNames[i]) return static_cast<LogLevel>(i);
    return LogLevel::Info;
}

ConsoleSink::ConsoleSink(bool colour)
    : colour_(colour && CW_ISATTY(CW_FILENO(stderr)) != 0) {}

void ConsoleSink::write(const LogRecord& record) {
    const auto text = formatRecord(record);
    if (colour_) {
        std::fputs(std::string(kLevelColours[static_cast<std::size_t>(record.level)]).c_str(), stderr);
        std::fputs(text.c_str(), stderr);
        std::fputs("\033[0m", stderr);
    } else {
        std::fputs(text.c_str(), stderr);
    }
}

void ConsoleSink::flush() { std::fflush(stderr); }

RotatingFileSink::RotatingFileSink(std::filesystem::path path, std::uintmax_t maxBytes, int maxFiles)
    : path_(std::move(path)), maxBytes_(maxBytes), maxFiles_(maxFiles) {
    std::error_code ec;
    if (path_.has_parent_path()) std::filesystem::create_directories(path_.parent_path(), ec);
    stream_.open(path_, std::ios::app | std::ios::binary);
    written_ = std::filesystem::exists(path_, ec) ? std::filesystem::file_size(path_, ec) : 0;
}

RotatingFileSink::~RotatingFileSink() {
    if (stream_.is_open()) stream_.flush();
}

void RotatingFileSink::rotateIfNeeded() {
    if (written_ < maxBytes_) return;
    stream_.close();
    std::error_code ec;
    for (int i = maxFiles_ - 1; i >= 1; --i) {
        auto from = path_; from += std::format(".{}", i);
        auto to   = path_; to   += std::format(".{}", i + 1);
        if (std::filesystem::exists(from, ec)) std::filesystem::rename(from, to, ec);
    }
    auto first = path_; first += ".1";
    std::filesystem::rename(path_, first, ec);
    stream_.open(path_, std::ios::trunc | std::ios::binary);
    written_ = 0;
}

void RotatingFileSink::write(const LogRecord& record) {
    std::lock_guard lock(mutex_);
    if (!stream_.is_open()) return;
    const auto text = formatRecord(record);
    rotateIfNeeded();
    stream_.write(text.data(), static_cast<std::streamsize>(text.size()));
    written_ += text.size();
}

void RotatingFileSink::flush() {
    std::lock_guard lock(mutex_);
    if (stream_.is_open()) stream_.flush();
}

Logger& Logger::instance() {
    static Logger logger;
    return logger;
}

Logger::Logger() { writer_ = std::thread([this] { writerLoop(); }); }

Logger::~Logger() { shutdown(); }

void Logger::addSink(std::shared_ptr<ILogSink> sink) {
    std::lock_guard lock(sinkMutex_);
    sinks_.push_back(std::move(sink));
}

void Logger::log(LogLevel level, std::string channel, std::string message) {
    if (!enabled(level)) return;
    LogRecord record{ .timestamp = std::chrono::system_clock::now(),
                      .level     = level,
                      .channel   = std::move(channel),
                      .message   = std::move(message),
                      .threadId  = currentThreadId() };
    {
        std::lock_guard lock(queueMutex_);
        // Bounded queue: a wedged sink must never grow memory without limit on a
        // 24/7 station. We drop the oldest and account for it.
        if (queue_.size() >= 65536) {
            queue_.erase(queue_.begin());
            dropped_.fetch_add(1, std::memory_order_relaxed);
        }
        queue_.push_back(std::move(record));
    }
    queueCv_.notify_one();
}

void Logger::writerLoop() {
    std::vector<LogRecord> batch;
    while (running_.load(std::memory_order_acquire)) {
        {
            std::unique_lock lock(queueMutex_);
            queueCv_.wait_for(lock, std::chrono::milliseconds(200),
                              [this] { return !queue_.empty() || !running_.load(); });
            batch.swap(queue_);
        }
        if (!batch.empty()) {
            std::lock_guard lock(sinkMutex_);
            for (const auto& record : batch)
                for (auto& sink : sinks_) sink->write(record);
        }
        batch.clear();
    }
    std::vector<LogRecord> tail;
    { std::lock_guard lock(queueMutex_); tail.swap(queue_); }
    std::lock_guard lock(sinkMutex_);
    for (const auto& record : tail)
        for (auto& sink : sinks_) sink->write(record);
    for (auto& sink : sinks_) sink->flush();
}

void Logger::flush() {
    queueCv_.notify_one();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::lock_guard lock(sinkMutex_);
    for (auto& sink : sinks_) sink->flush();
}

void Logger::shutdown() {
    bool expected = true;
    if (!running_.compare_exchange_strong(expected, false)) return;
    queueCv_.notify_all();
    if (writer_.joinable()) writer_.join();
}

} // namespace cw::core
