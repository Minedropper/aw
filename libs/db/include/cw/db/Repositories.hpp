// CarrierWave Database - repositories
#pragma once

#include "cw/db/Database.hpp"
#include "cw/db/Models.hpp"

#include <chrono>
#include <optional>
#include <string>
#include <vector>

namespace cw::db {

/// Query describing what the rotation engine is allowed to pick.
struct RotationQuery {
    EntityId    stationId{kNoEntity};
    EntityId    categoryId{kNoEntity};
    int         minRestMinutes{90};
    int         minArtistRestMinutes{45};
    int         minTitleRestMinutes{240};
    std::string nowUtc;                 ///< "YYYY-MM-DD HH:MM:SS"
    std::size_t limit{25};
    /// Media ids already placed in the log being built but not yet in history.
    std::vector<EntityId> pendingIds;
    std::vector<std::string> pendingArtists;
};

class StationRepository {
public:
    explicit StationRepository(Database& db) : db_(db) {}

    EntityId upsert(const Station& station);
    [[nodiscard]] std::optional<Station> byId(EntityId id);
    [[nodiscard]] std::optional<Station> byName(const std::string& name);
    [[nodiscard]] std::vector<Station> all(bool activeOnly = false);
    void remove(EntityId id);

    void setSetting(EntityId stationId, const std::string& key, const std::string& value);
    [[nodiscard]] std::optional<std::string> setting(EntityId stationId, const std::string& key);

private:
    Database& db_;
};

class CategoryRepository {
public:
    explicit CategoryRepository(Database& db) : db_(db) {}

    EntityId upsert(const Category& category);
    [[nodiscard]] std::optional<Category> byId(EntityId id);
    [[nodiscard]] std::optional<Category> byCode(EntityId stationId, const std::string& code);
    [[nodiscard]] std::vector<Category> forStation(EntityId stationId);
    void remove(EntityId id);

private:
    Database& db_;
};

class MediaRepository {
public:
    explicit MediaRepository(Database& db) : db_(db) {}

    EntityId upsert(const MediaItem& item);
    [[nodiscard]] std::optional<MediaItem> byId(EntityId id);
    [[nodiscard]] std::optional<MediaItem> byPath(EntityId stationId, const std::string& path);
    [[nodiscard]] std::vector<MediaItem> inCategory(EntityId categoryId, bool enabledOnly = true);
    [[nodiscard]] std::vector<MediaItem> search(EntityId stationId, const std::string& text,
                                                std::size_t limit = 100);
    [[nodiscard]] std::size_t countForStation(EntityId stationId);
    void remove(EntityId id);

    void updateLoudness(EntityId id, double lufs, double truePeakDbtp, double gainDb);
    void updateCuePoints(EntityId id, std::int64_t cueInMs, std::int64_t cueOutMs,
                         std::int64_t introMs, std::int64_t outroMs);
    void markPlayed(EntityId id, const std::string& whenUtc);

    /// Rotation-legal candidates, ordered by how long they have been resting.
    [[nodiscard]] std::vector<MediaItem> rotationCandidates(const RotationQuery& query);

    /// Items whose loudness has never been measured - drives the analysis queue.
    [[nodiscard]] std::vector<MediaItem> pendingAnalysis(EntityId stationId, std::size_t limit = 50);

private:
    Database& db_;
};

class HistoryRepository {
public:
    explicit HistoryRepository(Database& db) : db_(db) {}

    EntityId record(const PlayHistoryEntry& entry);
    void     close(EntityId id, const std::string& endedUtc, std::int64_t durationMs);
    [[nodiscard]] std::vector<PlayHistoryEntry> recent(EntityId stationId, std::size_t limit = 50);
    [[nodiscard]] std::optional<std::string> lastPlayedUtc(EntityId mediaId);
    [[nodiscard]] std::size_t playsSince(EntityId mediaId, const std::string& sinceUtc);
    void purgeOlderThan(EntityId stationId, const std::string& cutoffUtc);

private:
    Database& db_;
};

class ScheduleRepository {
public:
    explicit ScheduleRepository(Database& db) : db_(db) {}

    EntityId append(const ScheduleEntry& entry);
    void     replaceRange(EntityId stationId, const std::string& fromUtc,
                          const std::string& toUtc, const std::vector<ScheduleEntry>& entries);
    [[nodiscard]] std::vector<ScheduleEntry> range(EntityId stationId, const std::string& fromUtc,
                                                   const std::string& toUtc);
    [[nodiscard]] std::vector<ScheduleEntry> pending(EntityId stationId, std::size_t limit = 100);
    void markState(EntityId id, const std::string& state, const std::string& playedUtc = {});

private:
    Database& db_;
};

class ClockwheelRepository {
public:
    explicit ClockwheelRepository(Database& db) : db_(db) {}

    EntityId upsert(const Clockwheel& wheel);
    [[nodiscard]] std::optional<Clockwheel> byId(EntityId id);
    [[nodiscard]] std::vector<Clockwheel> forStation(EntityId stationId);
    void assign(EntityId stationId, EntityId clockwheelId, int weekday, int hour);
    [[nodiscard]] std::optional<Clockwheel> forSlot(EntityId stationId, int weekday, int hour);
    void remove(EntityId id);

private:
    Database& db_;
};

/// User accounts, PBKDF2 password verification and the audit trail.
class SecurityRepository {
public:
    explicit SecurityRepository(Database& db) : db_(db) {}

    EntityId createUser(const std::string& username, const std::string& password,
                        const std::string& displayName, const std::string& role);
    [[nodiscard]] std::optional<User> authenticate(const std::string& username,
                                                   const std::string& password);
    [[nodiscard]] std::optional<User> userByName(const std::string& username);
    [[nodiscard]] std::vector<User> users();
    void setPassword(EntityId userId, const std::string& password);
    void setEnabled(EntityId userId, bool enabled);

    void grant(EntityId userId, EntityId stationId, const std::string& capability);
    void revoke(EntityId userId, EntityId stationId, const std::string& capability);
    [[nodiscard]] bool can(EntityId userId, EntityId stationId, const std::string& capability);

    void audit(EntityId userId, EntityId stationId, const std::string& category,
               const std::string& action, const std::string& detail = {});
    [[nodiscard]] std::vector<std::string> recentAudit(std::size_t limit = 100);

private:
    Database& db_;
};

class StreamTargetRepository {
public:
    explicit StreamTargetRepository(Database& db) : db_(db) {}

    EntityId upsert(const StreamTarget& target);
    [[nodiscard]] std::vector<StreamTarget> forStation(EntityId stationId, bool enabledOnly = false);
    [[nodiscard]] std::optional<StreamTarget> byId(EntityId id);
    void remove(EntityId id);
    void recordHealth(EntityId targetId, const std::string& state, int listeners,
                      std::int64_t bytesSent, int droppedFrames, int latencyMs,
                      const std::string& detail = {});

private:
    Database& db_;
};

/// UTC timestamp in the canonical "YYYY-MM-DD HH:MM:SS" form used throughout.
[[nodiscard]] std::string nowUtcString();
[[nodiscard]] std::string utcStringFrom(std::chrono::system_clock::time_point tp);
[[nodiscard]] std::chrono::system_clock::time_point parseUtcString(const std::string& text);

} // namespace cw::db
