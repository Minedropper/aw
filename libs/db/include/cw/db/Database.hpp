// CarrierWave Database - RAII SQLite wrapper with prepared statements
#pragma once

#include "cw/core/Types.hpp"

#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace cw::db {

class DatabaseError : public std::runtime_error {
public:
    DatabaseError(std::string message, int code)
        : std::runtime_error(std::move(message)), code_(code) {}
    [[nodiscard]] int code() const noexcept { return code_; }
private:
    int code_;
};

class Database;

/// Prepared statement with fluent binding. Indices are 1-based, as in SQLite.
class Statement {
public:
    Statement(Database& db, std::string_view sql);
    ~Statement();

    Statement(const Statement&)            = delete;
    Statement& operator=(const Statement&) = delete;
    Statement(Statement&& other) noexcept;
    Statement& operator=(Statement&& other) noexcept;

    Statement& bind(int index, std::int64_t value);
    Statement& bind(int index, double value);
    Statement& bind(int index, std::string_view value);
    /// Without this overload a `const char*` binds through the standard
    /// pointer-to-bool conversion instead of the user-defined conversion to
    /// string_view, so `bind(1, "text")` would silently store the integer 1.
    Statement& bind(int index, const char* value) {
        return value != nullptr ? bind(index, std::string_view(value)) : bindNull(index);
    }
    Statement& bind(int index, const std::string& value) {
        return bind(index, std::string_view(value));
    }
    Statement& bind(int index, bool value) { return bind(index, static_cast<std::int64_t>(value ? 1 : 0)); }
    Statement& bindNull(int index);

    /// Steps the statement. Returns true while a row is available.
    bool step();
    void reset();

    [[nodiscard]] std::int64_t columnInt(int index) const;
    [[nodiscard]] double       columnDouble(int index) const;
    [[nodiscard]] std::string  columnText(int index) const;
    [[nodiscard]] bool         columnIsNull(int index) const;
    [[nodiscard]] int          columnCount() const;

    /// Convenience for INSERT/UPDATE/DELETE.
    void execute();

private:
    Database*     db_{nullptr};
    sqlite3_stmt* stmt_{nullptr};
};

/// Connection to a CarrierWave station database.
///
/// The connection is opened in WAL mode with a busy timeout, so the automation
/// engine, the studio UI and the logging service can share one station file
/// without blocking each other during a live show.
class Database {
public:
    explicit Database(const std::filesystem::path& path);
    ~Database();

    Database(const Database&)            = delete;
    Database& operator=(const Database&) = delete;

    [[nodiscard]] sqlite3* handle() const noexcept { return handle_; }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    void execute(std::string_view sql);
    [[nodiscard]] Statement prepare(std::string_view sql) { return Statement(*this, sql); }

    [[nodiscard]] core::EntityId lastInsertId() const;
    [[nodiscard]] int            changes() const;

    /// Runs `body` inside a transaction, rolling back if it throws.
    void transaction(const std::function<void()>& body);

    /// Applies every pending migration. Safe to call on every start-up.
    void migrate();
    [[nodiscard]] int schemaVersion();

    /// Integrity check used by the watchdog and the nightly maintenance task.
    [[nodiscard]] bool integrityCheck();
    void vacuum();
    void checkpoint();

private:
    std::filesystem::path path_;
    sqlite3*              handle_{nullptr};
    std::recursive_mutex  mutex_;
};

} // namespace cw::db
