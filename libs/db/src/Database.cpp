#include "cw/db/Database.hpp"
#include "cw/db/Schema.hpp"
#include "cw/core/Logger.hpp"

#include <sqlite3.h>

#include <utility>

namespace cw::db {
namespace {

[[noreturn]] void throwError(sqlite3* handle, const std::string& context) {
    const int code = sqlite3_errcode(handle);
    throw DatabaseError(context + ": " + sqlite3_errmsg(handle), code);
}

} // namespace

// ------------------------------------------------------------------ Statement

Statement::Statement(Database& db, std::string_view sql) : db_(&db) {
    const int rc = sqlite3_prepare_v2(db.handle(), sql.data(), static_cast<int>(sql.size()),
                                      &stmt_, nullptr);
    if (rc != SQLITE_OK)
        throw DatabaseError("prepare failed for [" + std::string(sql) + "]: " +
                            sqlite3_errmsg(db.handle()), rc);
}

Statement::~Statement() {
    if (stmt_ != nullptr) sqlite3_finalize(stmt_);
}

Statement::Statement(Statement&& other) noexcept
    : db_(other.db_), stmt_(std::exchange(other.stmt_, nullptr)) {}

Statement& Statement::operator=(Statement&& other) noexcept {
    if (this != &other) {
        if (stmt_ != nullptr) sqlite3_finalize(stmt_);
        db_   = other.db_;
        stmt_ = std::exchange(other.stmt_, nullptr);
    }
    return *this;
}

Statement& Statement::bind(int index, std::int64_t value) {
    if (sqlite3_bind_int64(stmt_, index, value) != SQLITE_OK) throwError(db_->handle(), "bind int");
    return *this;
}

Statement& Statement::bind(int index, double value) {
    if (sqlite3_bind_double(stmt_, index, value) != SQLITE_OK) throwError(db_->handle(), "bind double");
    return *this;
}

Statement& Statement::bind(int index, std::string_view value) {
    if (sqlite3_bind_text(stmt_, index, value.data(), static_cast<int>(value.size()),
                          SQLITE_TRANSIENT) != SQLITE_OK)
        throwError(db_->handle(), "bind text");
    return *this;
}

Statement& Statement::bindNull(int index) {
    if (sqlite3_bind_null(stmt_, index) != SQLITE_OK) throwError(db_->handle(), "bind null");
    return *this;
}

bool Statement::step() {
    const int rc = sqlite3_step(stmt_);
    if (rc == SQLITE_ROW)  return true;
    if (rc == SQLITE_DONE) return false;
    throwError(db_->handle(), "step");
}

void Statement::reset() {
    sqlite3_reset(stmt_);
    sqlite3_clear_bindings(stmt_);
}

std::int64_t Statement::columnInt(int index) const { return sqlite3_column_int64(stmt_, index); }
double       Statement::columnDouble(int index) const { return sqlite3_column_double(stmt_, index); }
int          Statement::columnCount() const { return sqlite3_column_count(stmt_); }

std::string Statement::columnText(int index) const {
    const auto* text = sqlite3_column_text(stmt_, index);
    if (text == nullptr) return {};
    return std::string(reinterpret_cast<const char*>(text),
                       static_cast<std::size_t>(sqlite3_column_bytes(stmt_, index)));
}

bool Statement::columnIsNull(int index) const {
    return sqlite3_column_type(stmt_, index) == SQLITE_NULL;
}

void Statement::execute() {
    while (step()) { /* drain any rows a RETURNING clause produced */ }
}

// ------------------------------------------------------------------- Database

Database::Database(const std::filesystem::path& path) : path_(path) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);

    const int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(path.string().c_str(), &handle_, flags, nullptr) != SQLITE_OK) {
        const std::string message = handle_ != nullptr ? sqlite3_errmsg(handle_) : "out of memory";
        if (handle_ != nullptr) sqlite3_close(handle_);
        throw DatabaseError("cannot open " + path.string() + ": " + message, SQLITE_CANTOPEN);
    }

    sqlite3_busy_timeout(handle_, 5000);
    execute("PRAGMA journal_mode=WAL");
    execute("PRAGMA synchronous=NORMAL");
    execute("PRAGMA foreign_keys=ON");
    execute("PRAGMA temp_store=MEMORY");
    execute("PRAGMA cache_size=-32768");   // 32 MiB page cache
}

Database::~Database() {
    if (handle_ != nullptr) {
        sqlite3_wal_checkpoint_v2(handle_, nullptr, SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr);
        sqlite3_close_v2(handle_);
    }
}

void Database::execute(std::string_view sql) {
    std::lock_guard lock(mutex_);
    char* error = nullptr;
    const int rc = sqlite3_exec(handle_, std::string(sql).c_str(), nullptr, nullptr, &error);
    if (rc != SQLITE_OK) {
        const std::string message = error != nullptr ? error : "unknown error";
        sqlite3_free(error);
        throw DatabaseError("exec failed: " + message, rc);
    }
}

core::EntityId Database::lastInsertId() const { return sqlite3_last_insert_rowid(handle_); }
int            Database::changes() const { return sqlite3_changes(handle_); }

void Database::transaction(const std::function<void()>& body) {
    std::lock_guard lock(mutex_);
    execute("BEGIN IMMEDIATE");
    try {
        body();
        execute("COMMIT");
    } catch (...) {
        try { execute("ROLLBACK"); } catch (...) { /* keep the original exception */ }
        throw;
    }
}

int Database::schemaVersion() {
    auto stmt = prepare("PRAGMA user_version");
    return stmt.step() ? static_cast<int>(stmt.columnInt(0)) : 0;
}

void Database::migrate() {
    std::lock_guard lock(mutex_);
    const int current = schemaVersion();
    const auto& migrations = schema::migrations();

    if (current > static_cast<int>(migrations.size())) {
        throw DatabaseError("station database was written by a newer CarrierWave release "
                            "(schema " + std::to_string(current) + ")", SQLITE_ERROR);
    }
    if (current == static_cast<int>(migrations.size())) return;

    CW_LOG_INFO("db", "migrating station database from schema {} to {}", current, migrations.size());
    for (std::size_t i = static_cast<std::size_t>(current); i < migrations.size(); ++i) {
        transaction([&] {
            execute(migrations[i]);
            execute("PRAGMA user_version=" + std::to_string(i + 1));
        });
        CW_LOG_DEBUG("db", "applied migration {}", i + 1);
    }
}

bool Database::integrityCheck() {
    auto stmt = prepare("PRAGMA integrity_check");
    return stmt.step() && stmt.columnText(0) == "ok";
}

void Database::vacuum()     { execute("VACUUM"); }
void Database::checkpoint() { execute("PRAGMA wal_checkpoint(TRUNCATE)"); }

} // namespace cw::db
