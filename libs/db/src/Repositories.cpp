#include "cw/db/Repositories.hpp"

#include "cw/core/Crypto.hpp"
#include "cw/core/Logger.hpp"

#include <chrono>
#include <ctime>
#include <format>
#include <sstream>

namespace cw::db {
namespace {

MediaItem readMedia(Statement& stmt) {
    MediaItem item;
    item.id          = stmt.columnInt(0);
    item.stationId   = stmt.columnInt(1);
    item.categoryId  = stmt.columnIsNull(2) ? kNoEntity : stmt.columnInt(2);
    item.path        = stmt.columnText(3);
    item.title       = stmt.columnText(4);
    item.artist      = stmt.columnText(5);
    item.album       = stmt.columnText(6);
    item.year        = static_cast<int>(stmt.columnInt(7));
    item.isrc        = stmt.columnText(8);
    item.durationMs  = stmt.columnInt(9);
    item.introMs     = stmt.columnInt(10);
    item.outroMs     = stmt.columnInt(11);
    item.hookStartMs = stmt.columnInt(12);
    item.cueInMs     = stmt.columnInt(13);
    item.cueOutMs    = stmt.columnInt(14);
    item.fadeInMs    = stmt.columnInt(15);
    item.fadeOutMs   = stmt.columnInt(16);
    item.bpm         = stmt.columnDouble(17);
    item.musicKey    = stmt.columnText(18);
    item.energy      = stmt.columnDouble(19);
    item.mood        = stmt.columnText(20);
    item.gainDb      = stmt.columnDouble(21);
    if (!stmt.columnIsNull(22)) item.loudnessLufs  = stmt.columnDouble(22);
    if (!stmt.columnIsNull(23)) item.truePeakDbtp = stmt.columnDouble(23);
    item.fingerprint   = stmt.columnText(24);
    item.sampleRate    = static_cast<int>(stmt.columnInt(25));
    item.channels      = static_cast<int>(stmt.columnInt(26));
    item.enabled       = stmt.columnInt(27) != 0;
    item.playCount     = stmt.columnInt(28);
    item.lastPlayedUtc = stmt.columnText(29);
    item.startDate     = stmt.columnText(30);
    item.endDate       = stmt.columnText(31);
    return item;
}

constexpr const char* kMediaColumns =
    "id, station_id, category_id, path, title, artist, album, year, isrc, duration_ms, "
    "intro_ms, outro_ms, hook_start_ms, cue_in_ms, cue_out_ms, fade_in_ms, fade_out_ms, "
    "bpm, music_key, energy, mood, gain_db, loudness_lufs, true_peak_dbtp, fingerprint, "
    "sample_rate, channels, enabled, play_count, last_played_utc, start_date, end_date";

std::string quoteList(const std::vector<EntityId>& ids) {
    if (ids.empty()) return "-1";
    std::ostringstream oss;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i > 0) oss << ',';
        oss << ids[i];
    }
    return oss.str();
}

} // namespace

std::string toString(CategoryKind kind) {
    switch (kind) {
    case CategoryKind::Music:      return "music";
    case CategoryKind::Jingle:     return "jingle";
    case CategoryKind::Commercial: return "commercial";
    case CategoryKind::News:       return "news";
    case CategoryKind::Bed:        return "bed";
    case CategoryKind::Sweeper:    return "sweeper";
    case CategoryKind::Promo:      return "promo";
    case CategoryKind::Other:      break;
    }
    return "other";
}

CategoryKind categoryKindFromString(const std::string& text) {
    if (text == "music")      return CategoryKind::Music;
    if (text == "jingle")     return CategoryKind::Jingle;
    if (text == "commercial") return CategoryKind::Commercial;
    if (text == "news")       return CategoryKind::News;
    if (text == "bed")        return CategoryKind::Bed;
    if (text == "sweeper")    return CategoryKind::Sweeper;
    if (text == "promo")      return CategoryKind::Promo;
    return CategoryKind::Other;
}

std::string toString(ElementType type) {
    switch (type) {
    case ElementType::Category:   return "category";
    case ElementType::Jingle:     return "jingle";
    case ElementType::News:       return "news";
    case ElementType::Commercial: return "commercial";
    case ElementType::VoiceTrack: return "voicetrack";
    case ElementType::Fixed:      return "fixed";
    case ElementType::Break:      break;
    }
    return "break";
}

ElementType elementTypeFromString(const std::string& text) {
    if (text == "category")   return ElementType::Category;
    if (text == "jingle")     return ElementType::Jingle;
    if (text == "news")       return ElementType::News;
    if (text == "commercial") return ElementType::Commercial;
    if (text == "voicetrack") return ElementType::VoiceTrack;
    if (text == "fixed")      return ElementType::Fixed;
    return ElementType::Break;
}

std::string utcStringFrom(std::chrono::system_clock::time_point tp) {
    return std::format("{:%F %T}", std::chrono::floor<std::chrono::seconds>(tp));
}

std::string nowUtcString() { return utcStringFrom(std::chrono::system_clock::now()); }

std::chrono::system_clock::time_point parseUtcString(const std::string& text) {
    std::tm tm{};
    std::istringstream iss(text);
    iss >> std::get_time(&tm, "%Y-%m-%d %H:%M:%S");
    if (iss.fail()) return {};
#if defined(_WIN32)
    const auto seconds = _mkgmtime(&tm);
#else
    const auto seconds = timegm(&tm);
#endif
    return std::chrono::system_clock::from_time_t(seconds);
}

// ---------------------------------------------------------- StationRepository

EntityId StationRepository::upsert(const Station& station) {
    if (station.id == kNoEntity) {
        auto stmt = db_.prepare(
            "INSERT INTO station (name, slogan, timezone, target_lufs, ceiling_dbtp, "
            "processor_preset, active) VALUES (?,?,?,?,?,?,?)");
        stmt.bind(1, station.name).bind(2, station.slogan).bind(3, station.timezone)
            .bind(4, station.targetLufs).bind(5, station.ceilingDbtp)
            .bind(6, station.processorPreset).bind(7, station.active);
        stmt.execute();
        return db_.lastInsertId();
    }
    auto stmt = db_.prepare(
        "UPDATE station SET name=?, slogan=?, timezone=?, target_lufs=?, ceiling_dbtp=?, "
        "processor_preset=?, active=? WHERE id=?");
    stmt.bind(1, station.name).bind(2, station.slogan).bind(3, station.timezone)
        .bind(4, station.targetLufs).bind(5, station.ceilingDbtp)
        .bind(6, station.processorPreset).bind(7, station.active).bind(8, station.id);
    stmt.execute();
    return station.id;
}

std::optional<Station> StationRepository::byId(EntityId id) {
    auto stmt = db_.prepare("SELECT id,name,slogan,timezone,target_lufs,ceiling_dbtp,"
                            "processor_preset,active FROM station WHERE id=?");
    stmt.bind(1, id);
    if (!stmt.step()) return std::nullopt;
    return Station{ stmt.columnInt(0), stmt.columnText(1), stmt.columnText(2), stmt.columnText(3),
                    stmt.columnDouble(4), stmt.columnDouble(5), stmt.columnText(6),
                    stmt.columnInt(7) != 0 };
}

std::optional<Station> StationRepository::byName(const std::string& name) {
    auto stmt = db_.prepare("SELECT id FROM station WHERE name=?");
    stmt.bind(1, name);
    if (!stmt.step()) return std::nullopt;
    return byId(stmt.columnInt(0));
}

std::vector<Station> StationRepository::all(bool activeOnly) {
    auto stmt = db_.prepare(std::string("SELECT id,name,slogan,timezone,target_lufs,ceiling_dbtp,"
                                        "processor_preset,active FROM station ") +
                            (activeOnly ? "WHERE active=1 " : "") + "ORDER BY name");
    std::vector<Station> out;
    while (stmt.step())
        out.push_back(Station{ stmt.columnInt(0), stmt.columnText(1), stmt.columnText(2),
                               stmt.columnText(3), stmt.columnDouble(4), stmt.columnDouble(5),
                               stmt.columnText(6), stmt.columnInt(7) != 0 });
    return out;
}

void StationRepository::remove(EntityId id) {
    auto stmt = db_.prepare("DELETE FROM station WHERE id=?");
    stmt.bind(1, id);
    stmt.execute();
}

void StationRepository::setSetting(EntityId stationId, const std::string& key,
                                   const std::string& value) {
    auto stmt = db_.prepare("INSERT INTO setting (station_id,key,value) VALUES (?,?,?) "
                            "ON CONFLICT(station_id,key) DO UPDATE SET value=excluded.value");
    stmt.bind(1, stationId).bind(2, key).bind(3, value);
    stmt.execute();
}

std::optional<std::string> StationRepository::setting(EntityId stationId, const std::string& key) {
    auto stmt = db_.prepare("SELECT value FROM setting WHERE station_id=? AND key=?");
    stmt.bind(1, stationId).bind(2, key);
    if (!stmt.step()) return std::nullopt;
    return stmt.columnText(0);
}

// --------------------------------------------------------- CategoryRepository

EntityId CategoryRepository::upsert(const Category& category) {
    if (category.id == kNoEntity) {
        auto stmt = db_.prepare(
            "INSERT INTO category (station_id,code,name,colour,kind,min_rest_minutes,"
            "min_artist_rest_min,min_title_rest_min,rotation_weight) VALUES (?,?,?,?,?,?,?,?,?)");
        stmt.bind(1, category.stationId).bind(2, category.code).bind(3, category.name)
            .bind(4, category.colour).bind(5, toString(category.kind))
            .bind(6, static_cast<std::int64_t>(category.minRestMinutes))
            .bind(7, static_cast<std::int64_t>(category.minArtistRestMinutes))
            .bind(8, static_cast<std::int64_t>(category.minTitleRestMinutes))
            .bind(9, category.rotationWeight);
        stmt.execute();
        return db_.lastInsertId();
    }
    auto stmt = db_.prepare(
        "UPDATE category SET code=?,name=?,colour=?,kind=?,min_rest_minutes=?,"
        "min_artist_rest_min=?,min_title_rest_min=?,rotation_weight=? WHERE id=?");
    stmt.bind(1, category.code).bind(2, category.name).bind(3, category.colour)
        .bind(4, toString(category.kind))
        .bind(5, static_cast<std::int64_t>(category.minRestMinutes))
        .bind(6, static_cast<std::int64_t>(category.minArtistRestMinutes))
        .bind(7, static_cast<std::int64_t>(category.minTitleRestMinutes))
        .bind(8, category.rotationWeight).bind(9, category.id);
    stmt.execute();
    return category.id;
}

namespace {
Category readCategory(Statement& stmt) {
    Category c;
    c.id                   = stmt.columnInt(0);
    c.stationId            = stmt.columnInt(1);
    c.code                 = stmt.columnText(2);
    c.name                 = stmt.columnText(3);
    c.colour               = stmt.columnText(4);
    c.kind                 = categoryKindFromString(stmt.columnText(5));
    c.minRestMinutes       = static_cast<int>(stmt.columnInt(6));
    c.minArtistRestMinutes = static_cast<int>(stmt.columnInt(7));
    c.minTitleRestMinutes  = static_cast<int>(stmt.columnInt(8));
    c.rotationWeight       = stmt.columnDouble(9);
    return c;
}
constexpr const char* kCategoryColumns =
    "id,station_id,code,name,colour,kind,min_rest_minutes,min_artist_rest_min,"
    "min_title_rest_min,rotation_weight";
} // namespace

std::optional<Category> CategoryRepository::byId(EntityId id) {
    auto stmt = db_.prepare(std::string("SELECT ") + kCategoryColumns + " FROM category WHERE id=?");
    stmt.bind(1, id);
    if (!stmt.step()) return std::nullopt;
    return readCategory(stmt);
}

std::optional<Category> CategoryRepository::byCode(EntityId stationId, const std::string& code) {
    auto stmt = db_.prepare(std::string("SELECT ") + kCategoryColumns +
                            " FROM category WHERE station_id=? AND code=?");
    stmt.bind(1, stationId).bind(2, code);
    if (!stmt.step()) return std::nullopt;
    return readCategory(stmt);
}

std::vector<Category> CategoryRepository::forStation(EntityId stationId) {
    auto stmt = db_.prepare(std::string("SELECT ") + kCategoryColumns +
                            " FROM category WHERE station_id=? ORDER BY code");
    stmt.bind(1, stationId);
    std::vector<Category> out;
    while (stmt.step()) out.push_back(readCategory(stmt));
    return out;
}

void CategoryRepository::remove(EntityId id) {
    auto stmt = db_.prepare("DELETE FROM category WHERE id=?");
    stmt.bind(1, id);
    stmt.execute();
}

// ------------------------------------------------------------ MediaRepository

EntityId MediaRepository::upsert(const MediaItem& item) {
    const char* insertSql =
        "INSERT INTO media_item (station_id,category_id,path,title,artist,album,year,isrc,"
        "duration_ms,intro_ms,outro_ms,hook_start_ms,cue_in_ms,cue_out_ms,fade_in_ms,fade_out_ms,"
        "bpm,music_key,energy,mood,gain_db,loudness_lufs,true_peak_dbtp,fingerprint,sample_rate,"
        "channels,enabled,start_date,end_date) "
        "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) "
        "ON CONFLICT(station_id,path) DO UPDATE SET "
        "category_id=excluded.category_id,title=excluded.title,artist=excluded.artist,"
        "album=excluded.album,year=excluded.year,isrc=excluded.isrc,"
        "duration_ms=excluded.duration_ms,intro_ms=excluded.intro_ms,outro_ms=excluded.outro_ms,"
        "hook_start_ms=excluded.hook_start_ms,cue_in_ms=excluded.cue_in_ms,"
        "cue_out_ms=excluded.cue_out_ms,fade_in_ms=excluded.fade_in_ms,"
        "fade_out_ms=excluded.fade_out_ms,bpm=excluded.bpm,music_key=excluded.music_key,"
        "energy=excluded.energy,mood=excluded.mood,gain_db=excluded.gain_db,"
        "loudness_lufs=excluded.loudness_lufs,true_peak_dbtp=excluded.true_peak_dbtp,"
        "fingerprint=excluded.fingerprint,sample_rate=excluded.sample_rate,"
        "channels=excluded.channels,enabled=excluded.enabled";

    auto stmt = db_.prepare(insertSql);
    stmt.bind(1, item.stationId);
    if (item.categoryId == kNoEntity) stmt.bindNull(2); else stmt.bind(2, item.categoryId);
    stmt.bind(3, item.path).bind(4, item.title).bind(5, item.artist).bind(6, item.album)
        .bind(7, static_cast<std::int64_t>(item.year)).bind(8, item.isrc)
        .bind(9, item.durationMs).bind(10, item.introMs).bind(11, item.outroMs)
        .bind(12, item.hookStartMs).bind(13, item.cueInMs).bind(14, item.cueOutMs)
        .bind(15, item.fadeInMs).bind(16, item.fadeOutMs).bind(17, item.bpm)
        .bind(18, item.musicKey).bind(19, item.energy).bind(20, item.mood).bind(21, item.gainDb);
    if (item.loudnessLufs)  stmt.bind(22, *item.loudnessLufs);  else stmt.bindNull(22);
    if (item.truePeakDbtp)  stmt.bind(23, *item.truePeakDbtp);  else stmt.bindNull(23);
    stmt.bind(24, item.fingerprint).bind(25, static_cast<std::int64_t>(item.sampleRate))
        .bind(26, static_cast<std::int64_t>(item.channels)).bind(27, item.enabled)
        .bind(28, item.startDate).bind(29, item.endDate);
    stmt.execute();

    if (const auto existing = byPath(item.stationId, item.path)) return existing->id;
    return db_.lastInsertId();
}

std::optional<MediaItem> MediaRepository::byId(EntityId id) {
    auto stmt = db_.prepare(std::string("SELECT ") + kMediaColumns + " FROM media_item WHERE id=?");
    stmt.bind(1, id);
    if (!stmt.step()) return std::nullopt;
    return readMedia(stmt);
}

std::optional<MediaItem> MediaRepository::byPath(EntityId stationId, const std::string& path) {
    auto stmt = db_.prepare(std::string("SELECT ") + kMediaColumns +
                            " FROM media_item WHERE station_id=? AND path=?");
    stmt.bind(1, stationId).bind(2, path);
    if (!stmt.step()) return std::nullopt;
    return readMedia(stmt);
}

std::vector<MediaItem> MediaRepository::inCategory(EntityId categoryId, bool enabledOnly) {
    auto stmt = db_.prepare(std::string("SELECT ") + kMediaColumns +
                            " FROM media_item WHERE category_id=?" +
                            (enabledOnly ? " AND enabled=1" : "") + " ORDER BY artist,title");
    stmt.bind(1, categoryId);
    std::vector<MediaItem> out;
    while (stmt.step()) out.push_back(readMedia(stmt));
    return out;
}

std::vector<MediaItem> MediaRepository::search(EntityId stationId, const std::string& text,
                                               std::size_t limit) {
    // FTS5 for word queries, LIKE fallback for short fragments the tokenizer drops.
    std::vector<MediaItem> out;
    if (text.size() >= 2) {
        auto stmt = db_.prepare(
            std::string("SELECT ") + kMediaColumns +
            " FROM media_item WHERE station_id=? AND id IN "
            "(SELECT rowid FROM media_search WHERE media_search MATCH ?) LIMIT ?");
        stmt.bind(1, stationId).bind(2, text + "*").bind(3, static_cast<std::int64_t>(limit));
        try {
            while (stmt.step()) out.push_back(readMedia(stmt));
        } catch (const DatabaseError&) {
            out.clear();   // malformed MATCH expression - fall through to LIKE
        }
    }
    if (!out.empty()) return out;

    auto stmt = db_.prepare(std::string("SELECT ") + kMediaColumns +
                            " FROM media_item WHERE station_id=? AND "
                            "(title LIKE ?1x OR artist LIKE ?1x OR album LIKE ?1x) LIMIT ?");
    // SQLite has no ?1x syntax; build the pattern explicitly instead.
    stmt = db_.prepare(std::string("SELECT ") + kMediaColumns +
                       " FROM media_item WHERE station_id=? AND "
                       "(title LIKE ? OR artist LIKE ? OR album LIKE ?) LIMIT ?");
    const std::string pattern = "%" + text + "%";
    stmt.bind(1, stationId).bind(2, pattern).bind(3, pattern).bind(4, pattern)
        .bind(5, static_cast<std::int64_t>(limit));
    while (stmt.step()) out.push_back(readMedia(stmt));
    return out;
}

std::size_t MediaRepository::countForStation(EntityId stationId) {
    auto stmt = db_.prepare("SELECT COUNT(*) FROM media_item WHERE station_id=?");
    stmt.bind(1, stationId);
    return stmt.step() ? static_cast<std::size_t>(stmt.columnInt(0)) : 0;
}

void MediaRepository::remove(EntityId id) {
    auto stmt = db_.prepare("DELETE FROM media_item WHERE id=?");
    stmt.bind(1, id);
    stmt.execute();
}

void MediaRepository::updateLoudness(EntityId id, double lufs, double truePeakDbtp, double gainDb) {
    auto stmt = db_.prepare("UPDATE media_item SET loudness_lufs=?,true_peak_dbtp=?,gain_db=? WHERE id=?");
    stmt.bind(1, lufs).bind(2, truePeakDbtp).bind(3, gainDb).bind(4, id);
    stmt.execute();
}

void MediaRepository::updateCuePoints(EntityId id, std::int64_t cueInMs, std::int64_t cueOutMs,
                                      std::int64_t introMs, std::int64_t outroMs) {
    auto stmt = db_.prepare("UPDATE media_item SET cue_in_ms=?,cue_out_ms=?,intro_ms=?,outro_ms=? WHERE id=?");
    stmt.bind(1, cueInMs).bind(2, cueOutMs).bind(3, introMs).bind(4, outroMs).bind(5, id);
    stmt.execute();
}

void MediaRepository::markPlayed(EntityId id, const std::string& whenUtc) {
    auto stmt = db_.prepare("UPDATE media_item SET play_count=play_count+1,last_played_utc=? WHERE id=?");
    stmt.bind(1, whenUtc).bind(2, id);
    stmt.execute();
}

std::vector<MediaItem> MediaRepository::rotationCandidates(const RotationQuery& query) {
    // Separation rules are enforced in SQL so that a large library does not have
    // to be pulled into memory on every scheduling pass.
    const std::string sql = std::string("SELECT ") + kMediaColumns + R"( FROM media_item m
        WHERE m.station_id = ?1
          AND m.category_id = ?2
          AND m.enabled = 1
          AND (m.start_date IS NULL OR m.start_date = '' OR m.start_date <= date(?3))
          AND (m.end_date   IS NULL OR m.end_date   = '' OR m.end_date   >= date(?3))
          AND (m.last_played_utc IS NULL
               OR m.last_played_utc <= datetime(?3, ?4))
          AND m.id NOT IN ()" + quoteList(query.pendingIds) + R"()
          AND NOT EXISTS (
                SELECT 1 FROM play_history h
                 WHERE h.station_id = ?1
                   AND h.artist = m.artist
                   AND m.artist <> ''
                   AND h.started_utc > datetime(?3, ?5))
          AND NOT EXISTS (
                SELECT 1 FROM play_history h2
                 WHERE h2.station_id = ?1
                   AND h2.media_id = m.id
                   AND h2.started_utc > datetime(?3, ?6))
        ORDER BY COALESCE(m.last_played_utc, '0000-01-01') ASC, m.play_count ASC
        LIMIT ?7)";

    auto stmt = db_.prepare(sql);
    stmt.bind(1, query.stationId)
        .bind(2, query.categoryId)
        .bind(3, query.nowUtc.empty() ? nowUtcString() : query.nowUtc)
        .bind(4, std::format("-{} minutes", query.minRestMinutes))
        .bind(5, std::format("-{} minutes", query.minArtistRestMinutes))
        .bind(6, std::format("-{} minutes", query.minTitleRestMinutes))
        .bind(7, static_cast<std::int64_t>(query.limit));

    std::vector<MediaItem> out;
    while (stmt.step()) {
        auto item = readMedia(stmt);
        // Artists already placed in the log under construction are not yet in
        // play_history, so they are filtered here.
        const bool clash = !item.artist.empty() &&
            std::find(query.pendingArtists.begin(), query.pendingArtists.end(), item.artist)
                != query.pendingArtists.end();
        if (!clash) out.push_back(std::move(item));
    }
    return out;
}

std::vector<MediaItem> MediaRepository::pendingAnalysis(EntityId stationId, std::size_t limit) {
    auto stmt = db_.prepare(std::string("SELECT ") + kMediaColumns +
                            " FROM media_item WHERE station_id=? AND loudness_lufs IS NULL "
                            "AND enabled=1 ORDER BY added_utc LIMIT ?");
    stmt.bind(1, stationId).bind(2, static_cast<std::int64_t>(limit));
    std::vector<MediaItem> out;
    while (stmt.step()) out.push_back(readMedia(stmt));
    return out;
}

// ---------------------------------------------------------- HistoryRepository

EntityId HistoryRepository::record(const PlayHistoryEntry& entry) {
    auto stmt = db_.prepare(
        "INSERT INTO play_history (station_id,media_id,started_utc,ended_utc,duration_ms,"
        "title,artist,source,loudness_lufs) VALUES (?,?,?,?,?,?,?,?,?)");
    stmt.bind(1, entry.stationId);
    if (entry.mediaId == kNoEntity) stmt.bindNull(2); else stmt.bind(2, entry.mediaId);
    stmt.bind(3, entry.startedUtc.empty() ? nowUtcString() : entry.startedUtc);
    if (entry.endedUtc.empty()) stmt.bindNull(4); else stmt.bind(4, entry.endedUtc);
    stmt.bind(5, entry.durationMs).bind(6, entry.title).bind(7, entry.artist).bind(8, entry.source);
    if (entry.loudnessLufs) stmt.bind(9, *entry.loudnessLufs); else stmt.bindNull(9);
    stmt.execute();
    return db_.lastInsertId();
}

void HistoryRepository::close(EntityId id, const std::string& endedUtc, std::int64_t durationMs) {
    auto stmt = db_.prepare("UPDATE play_history SET ended_utc=?,duration_ms=? WHERE id=?");
    stmt.bind(1, endedUtc).bind(2, durationMs).bind(3, id);
    stmt.execute();
}

std::vector<PlayHistoryEntry> HistoryRepository::recent(EntityId stationId, std::size_t limit) {
    auto stmt = db_.prepare(
        "SELECT id,station_id,media_id,started_utc,ended_utc,duration_ms,title,artist,source,"
        "loudness_lufs FROM play_history WHERE station_id=? ORDER BY started_utc DESC LIMIT ?");
    stmt.bind(1, stationId).bind(2, static_cast<std::int64_t>(limit));
    std::vector<PlayHistoryEntry> out;
    while (stmt.step()) {
        PlayHistoryEntry e;
        e.id         = stmt.columnInt(0);
        e.stationId  = stmt.columnInt(1);
        e.mediaId    = stmt.columnIsNull(2) ? kNoEntity : stmt.columnInt(2);
        e.startedUtc = stmt.columnText(3);
        e.endedUtc   = stmt.columnText(4);
        e.durationMs = stmt.columnInt(5);
        e.title      = stmt.columnText(6);
        e.artist     = stmt.columnText(7);
        e.source     = stmt.columnText(8);
        if (!stmt.columnIsNull(9)) e.loudnessLufs = stmt.columnDouble(9);
        out.push_back(std::move(e));
    }
    return out;
}

std::optional<std::string> HistoryRepository::lastPlayedUtc(EntityId mediaId) {
    auto stmt = db_.prepare("SELECT MAX(started_utc) FROM play_history WHERE media_id=?");
    stmt.bind(1, mediaId);
    if (!stmt.step() || stmt.columnIsNull(0)) return std::nullopt;
    return stmt.columnText(0);
}

std::size_t HistoryRepository::playsSince(EntityId mediaId, const std::string& sinceUtc) {
    auto stmt = db_.prepare("SELECT COUNT(*) FROM play_history WHERE media_id=? AND started_utc>=?");
    stmt.bind(1, mediaId).bind(2, sinceUtc);
    return stmt.step() ? static_cast<std::size_t>(stmt.columnInt(0)) : 0;
}

void HistoryRepository::purgeOlderThan(EntityId stationId, const std::string& cutoffUtc) {
    auto stmt = db_.prepare("DELETE FROM play_history WHERE station_id=? AND started_utc<?");
    stmt.bind(1, stationId).bind(2, cutoffUtc);
    stmt.execute();
}

// --------------------------------------------------------- ScheduleRepository

EntityId ScheduleRepository::append(const ScheduleEntry& entry) {
    auto stmt = db_.prepare(
        "INSERT INTO schedule_log (station_id,scheduled_utc,position,element_type,media_id,"
        "duration_ms,hard_time,state,note) VALUES (?,?,?,?,?,?,?,?,?)");
    stmt.bind(1, entry.stationId).bind(2, entry.scheduledUtc)
        .bind(3, static_cast<std::int64_t>(entry.position))
        .bind(4, toString(entry.elementType));
    if (entry.mediaId == kNoEntity) stmt.bindNull(5); else stmt.bind(5, entry.mediaId);
    stmt.bind(6, entry.durationMs).bind(7, entry.hardTime).bind(8, entry.state).bind(9, entry.note);
    stmt.execute();
    return db_.lastInsertId();
}

void ScheduleRepository::replaceRange(EntityId stationId, const std::string& fromUtc,
                                      const std::string& toUtc,
                                      const std::vector<ScheduleEntry>& entries) {
    db_.transaction([&] {
        auto del = db_.prepare("DELETE FROM schedule_log WHERE station_id=? AND scheduled_utc>=? "
                               "AND scheduled_utc<? AND state='pending'");
        del.bind(1, stationId).bind(2, fromUtc).bind(3, toUtc);
        del.execute();
        for (const auto& entry : entries) append(entry);
    });
}

namespace {
ScheduleEntry readSchedule(Statement& stmt) {
    ScheduleEntry e;
    e.id           = stmt.columnInt(0);
    e.stationId    = stmt.columnInt(1);
    e.scheduledUtc = stmt.columnText(2);
    e.position     = static_cast<int>(stmt.columnInt(3));
    e.elementType  = elementTypeFromString(stmt.columnText(4));
    e.mediaId      = stmt.columnIsNull(5) ? kNoEntity : stmt.columnInt(5);
    e.durationMs   = stmt.columnInt(6);
    e.hardTime     = stmt.columnInt(7) != 0;
    e.state        = stmt.columnText(8);
    e.playedUtc    = stmt.columnText(9);
    e.note         = stmt.columnText(10);
    return e;
}
constexpr const char* kScheduleColumns =
    "id,station_id,scheduled_utc,position,element_type,media_id,duration_ms,hard_time,"
    "state,played_utc,note";
} // namespace

std::vector<ScheduleEntry> ScheduleRepository::range(EntityId stationId, const std::string& fromUtc,
                                                     const std::string& toUtc) {
    auto stmt = db_.prepare(std::string("SELECT ") + kScheduleColumns +
                            " FROM schedule_log WHERE station_id=? AND scheduled_utc>=? "
                            "AND scheduled_utc<? ORDER BY scheduled_utc,position");
    stmt.bind(1, stationId).bind(2, fromUtc).bind(3, toUtc);
    std::vector<ScheduleEntry> out;
    while (stmt.step()) out.push_back(readSchedule(stmt));
    return out;
}

std::vector<ScheduleEntry> ScheduleRepository::pending(EntityId stationId, std::size_t limit) {
    auto stmt = db_.prepare(std::string("SELECT ") + kScheduleColumns +
                            " FROM schedule_log WHERE station_id=? AND state='pending' "
                            "ORDER BY scheduled_utc,position LIMIT ?");
    stmt.bind(1, stationId).bind(2, static_cast<std::int64_t>(limit));
    std::vector<ScheduleEntry> out;
    while (stmt.step()) out.push_back(readSchedule(stmt));
    return out;
}

void ScheduleRepository::markState(EntityId id, const std::string& state,
                                   const std::string& playedUtc) {
    auto stmt = db_.prepare("UPDATE schedule_log SET state=?,played_utc=COALESCE(NULLIF(?,''),played_utc) WHERE id=?");
    stmt.bind(1, state).bind(2, playedUtc).bind(3, id);
    stmt.execute();
}

// ------------------------------------------------------- ClockwheelRepository

EntityId ClockwheelRepository::upsert(const Clockwheel& wheel) {
    EntityId id = wheel.id;
    db_.transaction([&] {
        if (id == kNoEntity) {
            auto stmt = db_.prepare("INSERT INTO clockwheel (station_id,name,description) VALUES (?,?,?)");
            stmt.bind(1, wheel.stationId).bind(2, wheel.name).bind(3, wheel.description);
            stmt.execute();
            id = db_.lastInsertId();
        } else {
            auto stmt = db_.prepare("UPDATE clockwheel SET name=?,description=? WHERE id=?");
            stmt.bind(1, wheel.name).bind(2, wheel.description).bind(3, id);
            stmt.execute();
            auto del = db_.prepare("DELETE FROM clockwheel_slot WHERE clockwheel_id=?");
            del.bind(1, id);
            del.execute();
        }
        int position = 0;
        for (const auto& slot : wheel.slots) {
            auto stmt = db_.prepare(
                "INSERT INTO clockwheel_slot (clockwheel_id,position,element_type,category_id,"
                "media_id,offset_seconds,duration_hint_ms,hard_time,note) VALUES (?,?,?,?,?,?,?,?,?)");
            stmt.bind(1, id).bind(2, static_cast<std::int64_t>(position++))
                .bind(3, toString(slot.elementType));
            if (slot.categoryId == kNoEntity) stmt.bindNull(4); else stmt.bind(4, slot.categoryId);
            if (slot.mediaId == kNoEntity)    stmt.bindNull(5); else stmt.bind(5, slot.mediaId);
            stmt.bind(6, static_cast<std::int64_t>(slot.offsetSeconds))
                .bind(7, slot.durationHintMs).bind(8, slot.hardTime).bind(9, slot.note);
            stmt.execute();
        }
    });
    return id;
}

std::optional<Clockwheel> ClockwheelRepository::byId(EntityId id) {
    auto stmt = db_.prepare("SELECT id,station_id,name,description FROM clockwheel WHERE id=?");
    stmt.bind(1, id);
    if (!stmt.step()) return std::nullopt;

    Clockwheel wheel;
    wheel.id          = stmt.columnInt(0);
    wheel.stationId   = stmt.columnInt(1);
    wheel.name        = stmt.columnText(2);
    wheel.description = stmt.columnText(3);

    auto slots = db_.prepare("SELECT id,clockwheel_id,position,element_type,category_id,media_id,"
                             "offset_seconds,duration_hint_ms,hard_time,note FROM clockwheel_slot "
                             "WHERE clockwheel_id=? ORDER BY position");
    slots.bind(1, id);
    while (slots.step()) {
        ClockwheelSlot slot;
        slot.id             = slots.columnInt(0);
        slot.clockwheelId   = slots.columnInt(1);
        slot.position       = static_cast<int>(slots.columnInt(2));
        slot.elementType    = elementTypeFromString(slots.columnText(3));
        slot.categoryId     = slots.columnIsNull(4) ? kNoEntity : slots.columnInt(4);
        slot.mediaId        = slots.columnIsNull(5) ? kNoEntity : slots.columnInt(5);
        slot.offsetSeconds  = static_cast<int>(slots.columnInt(6));
        slot.durationHintMs = slots.columnInt(7);
        slot.hardTime       = slots.columnInt(8) != 0;
        slot.note           = slots.columnText(9);
        wheel.slots.push_back(std::move(slot));
    }
    return wheel;
}

std::vector<Clockwheel> ClockwheelRepository::forStation(EntityId stationId) {
    auto stmt = db_.prepare("SELECT id FROM clockwheel WHERE station_id=? ORDER BY name");
    stmt.bind(1, stationId);
    std::vector<EntityId> ids;
    while (stmt.step()) ids.push_back(stmt.columnInt(0));

    std::vector<Clockwheel> out;
    for (auto id : ids)
        if (auto wheel = byId(id)) out.push_back(std::move(*wheel));
    return out;
}

void ClockwheelRepository::assign(EntityId stationId, EntityId clockwheelId, int weekday, int hour) {
    auto stmt = db_.prepare("INSERT INTO clock_assignment (station_id,clockwheel_id,weekday,hour) "
                            "VALUES (?,?,?,?) ON CONFLICT(station_id,weekday,hour) "
                            "DO UPDATE SET clockwheel_id=excluded.clockwheel_id");
    stmt.bind(1, stationId).bind(2, clockwheelId)
        .bind(3, static_cast<std::int64_t>(weekday)).bind(4, static_cast<std::int64_t>(hour));
    stmt.execute();
}

std::optional<Clockwheel> ClockwheelRepository::forSlot(EntityId stationId, int weekday, int hour) {
    auto stmt = db_.prepare("SELECT clockwheel_id FROM clock_assignment "
                            "WHERE station_id=? AND weekday=? AND hour=?");
    stmt.bind(1, stationId).bind(2, static_cast<std::int64_t>(weekday))
        .bind(3, static_cast<std::int64_t>(hour));
    if (!stmt.step()) return std::nullopt;
    return byId(stmt.columnInt(0));
}

void ClockwheelRepository::remove(EntityId id) {
    auto stmt = db_.prepare("DELETE FROM clockwheel WHERE id=?");
    stmt.bind(1, id);
    stmt.execute();
}

// --------------------------------------------------------- SecurityRepository

EntityId SecurityRepository::createUser(const std::string& username, const std::string& password,
                                        const std::string& displayName, const std::string& role) {
    constexpr int kIterations = 210000;
    const auto salt = core::randomBytes(16);
    const auto hash = core::pbkdf2Sha256(password, salt, kIterations);

    auto stmt = db_.prepare("INSERT INTO app_user (username,display_name,password_hash,"
                            "password_salt,iterations,role) VALUES (?,?,?,?,?,?)");
    stmt.bind(1, username).bind(2, displayName.empty() ? username : displayName)
        .bind(3, core::toHex(hash)).bind(4, core::toHex(salt))
        .bind(5, static_cast<std::int64_t>(kIterations)).bind(6, role);
    stmt.execute();
    const auto id = db_.lastInsertId();
    audit(id, kNoEntity, "security", "user.create", username);
    return id;
}

std::optional<User> SecurityRepository::authenticate(const std::string& username,
                                                     const std::string& password) {
    auto stmt = db_.prepare("SELECT id,username,display_name,role,enabled,last_login_utc,"
                            "password_hash,password_salt,iterations FROM app_user WHERE username=?");
    stmt.bind(1, username);
    if (!stmt.step()) return std::nullopt;

    User user;
    user.id           = stmt.columnInt(0);
    user.username     = stmt.columnText(1);
    user.displayName  = stmt.columnText(2);
    user.role         = stmt.columnText(3);
    user.enabled      = stmt.columnInt(4) != 0;
    user.lastLoginUtc = stmt.columnText(5);

    const auto storedHash = core::fromHex(stmt.columnText(6));
    const auto salt       = core::fromHex(stmt.columnText(7));
    const auto iterations = static_cast<int>(stmt.columnInt(8));

    const auto computed = core::pbkdf2Sha256(password, salt, iterations, storedHash.size());
    if (!core::constantTimeEquals(storedHash, computed)) {
        audit(user.id, kNoEntity, "security", "login.failed", username);
        return std::nullopt;
    }
    if (!user.enabled) {
        audit(user.id, kNoEntity, "security", "login.disabled", username);
        return std::nullopt;
    }

    const auto now = nowUtcString();
    auto update = db_.prepare("UPDATE app_user SET last_login_utc=? WHERE id=?");
    update.bind(1, now).bind(2, user.id);
    update.execute();
    user.lastLoginUtc = now;

    audit(user.id, kNoEntity, "security", "login.success", username);
    return user;
}

std::optional<User> SecurityRepository::userByName(const std::string& username) {
    auto stmt = db_.prepare("SELECT id,username,display_name,role,enabled,last_login_utc "
                            "FROM app_user WHERE username=?");
    stmt.bind(1, username);
    if (!stmt.step()) return std::nullopt;
    return User{ stmt.columnInt(0), stmt.columnText(1), stmt.columnText(2), stmt.columnText(3),
                 stmt.columnInt(4) != 0, stmt.columnText(5) };
}

std::vector<User> SecurityRepository::users() {
    auto stmt = db_.prepare("SELECT id,username,display_name,role,enabled,last_login_utc "
                            "FROM app_user ORDER BY username");
    std::vector<User> out;
    while (stmt.step())
        out.push_back(User{ stmt.columnInt(0), stmt.columnText(1), stmt.columnText(2),
                            stmt.columnText(3), stmt.columnInt(4) != 0, stmt.columnText(5) });
    return out;
}

void SecurityRepository::setPassword(EntityId userId, const std::string& password) {
    constexpr int kIterations = 210000;
    const auto salt = core::randomBytes(16);
    const auto hash = core::pbkdf2Sha256(password, salt, kIterations);
    auto stmt = db_.prepare("UPDATE app_user SET password_hash=?,password_salt=?,iterations=? WHERE id=?");
    stmt.bind(1, core::toHex(hash)).bind(2, core::toHex(salt))
        .bind(3, static_cast<std::int64_t>(kIterations)).bind(4, userId);
    stmt.execute();
    audit(userId, kNoEntity, "security", "password.change");
}

void SecurityRepository::setEnabled(EntityId userId, bool enabled) {
    auto stmt = db_.prepare("UPDATE app_user SET enabled=? WHERE id=?");
    stmt.bind(1, enabled).bind(2, userId);
    stmt.execute();
    audit(userId, kNoEntity, "security", enabled ? "user.enable" : "user.disable");
}

void SecurityRepository::grant(EntityId userId, EntityId stationId, const std::string& capability) {
    auto stmt = db_.prepare("INSERT OR IGNORE INTO permission (user_id,station_id,capability) VALUES (?,?,?)");
    stmt.bind(1, userId);
    if (stationId == kNoEntity) stmt.bindNull(2); else stmt.bind(2, stationId);
    stmt.bind(3, capability);
    stmt.execute();
    audit(userId, stationId, "security", "permission.grant", capability);
}

void SecurityRepository::revoke(EntityId userId, EntityId stationId, const std::string& capability) {
    auto stmt = db_.prepare("DELETE FROM permission WHERE user_id=? AND capability=? AND "
                            "(station_id=? OR (station_id IS NULL AND ? < 0))");
    stmt.bind(1, userId).bind(2, capability).bind(3, stationId).bind(4, stationId);
    stmt.execute();
    audit(userId, stationId, "security", "permission.revoke", capability);
}

bool SecurityRepository::can(EntityId userId, EntityId stationId, const std::string& capability) {
    // Administrators hold every capability implicitly.
    auto role = db_.prepare("SELECT role,enabled FROM app_user WHERE id=?");
    role.bind(1, userId);
    if (!role.step()) return false;
    if (role.columnInt(1) == 0) return false;
    if (role.columnText(0) == "administrator") return true;

    auto stmt = db_.prepare("SELECT 1 FROM permission WHERE user_id=? AND capability=? "
                            "AND (station_id IS NULL OR station_id=?)");
    stmt.bind(1, userId).bind(2, capability).bind(3, stationId);
    return stmt.step();
}

void SecurityRepository::audit(EntityId userId, EntityId stationId, const std::string& category,
                               const std::string& action, const std::string& detail) {
    auto stmt = db_.prepare("INSERT INTO audit_log (user_id,station_id,category,action,detail) "
                            "VALUES (?,?,?,?,?)");
    if (userId == kNoEntity)    stmt.bindNull(1); else stmt.bind(1, userId);
    if (stationId == kNoEntity) stmt.bindNull(2); else stmt.bind(2, stationId);
    stmt.bind(3, category).bind(4, action).bind(5, detail);
    stmt.execute();
}

std::vector<std::string> SecurityRepository::recentAudit(std::size_t limit) {
    auto stmt = db_.prepare("SELECT occurred_utc,category,action,detail FROM audit_log "
                            "ORDER BY id DESC LIMIT ?");
    stmt.bind(1, static_cast<std::int64_t>(limit));
    std::vector<std::string> out;
    while (stmt.step())
        out.push_back(std::format("{} [{}] {} {}", stmt.columnText(0), stmt.columnText(1),
                                  stmt.columnText(2), stmt.columnText(3)));
    return out;
}

// ----------------------------------------------------- StreamTargetRepository

EntityId StreamTargetRepository::upsert(const StreamTarget& target) {
    if (target.id == kNoEntity) {
        auto stmt = db_.prepare(
            "INSERT INTO stream_target (station_id,name,protocol,host,port,mount,username,"
            "credential_key,codec,bitrate_kbps,sample_rate,channels,processor_preset,"
            "public_listing,genre,website,enabled,reconnect_ms) "
            "VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        stmt.bind(1, target.stationId).bind(2, target.name).bind(3, target.protocol)
            .bind(4, target.host).bind(5, static_cast<std::int64_t>(target.port))
            .bind(6, target.mount).bind(7, target.username).bind(8, target.credentialKey)
            .bind(9, target.codec).bind(10, static_cast<std::int64_t>(target.bitrateKbps))
            .bind(11, static_cast<std::int64_t>(target.sampleRate))
            .bind(12, static_cast<std::int64_t>(target.channels))
            .bind(13, target.processorPreset).bind(14, target.publicListing)
            .bind(15, target.genre).bind(16, target.website).bind(17, target.enabled)
            .bind(18, static_cast<std::int64_t>(target.reconnectMs));
        stmt.execute();
        return db_.lastInsertId();
    }
    auto stmt = db_.prepare(
        "UPDATE stream_target SET name=?,protocol=?,host=?,port=?,mount=?,username=?,"
        "credential_key=?,codec=?,bitrate_kbps=?,sample_rate=?,channels=?,processor_preset=?,"
        "public_listing=?,genre=?,website=?,enabled=?,reconnect_ms=? WHERE id=?");
    stmt.bind(1, target.name).bind(2, target.protocol).bind(3, target.host)
        .bind(4, static_cast<std::int64_t>(target.port)).bind(5, target.mount)
        .bind(6, target.username).bind(7, target.credentialKey).bind(8, target.codec)
        .bind(9, static_cast<std::int64_t>(target.bitrateKbps))
        .bind(10, static_cast<std::int64_t>(target.sampleRate))
        .bind(11, static_cast<std::int64_t>(target.channels))
        .bind(12, target.processorPreset).bind(13, target.publicListing).bind(14, target.genre)
        .bind(15, target.website).bind(16, target.enabled)
        .bind(17, static_cast<std::int64_t>(target.reconnectMs)).bind(18, target.id);
    stmt.execute();
    return target.id;
}

namespace {
StreamTarget readTarget(Statement& stmt) {
    StreamTarget t;
    t.id              = stmt.columnInt(0);
    t.stationId       = stmt.columnInt(1);
    t.name            = stmt.columnText(2);
    t.protocol        = stmt.columnText(3);
    t.host            = stmt.columnText(4);
    t.port            = static_cast<int>(stmt.columnInt(5));
    t.mount           = stmt.columnText(6);
    t.username        = stmt.columnText(7);
    t.credentialKey   = stmt.columnText(8);
    t.codec           = stmt.columnText(9);
    t.bitrateKbps     = static_cast<int>(stmt.columnInt(10));
    t.sampleRate      = static_cast<int>(stmt.columnInt(11));
    t.channels        = static_cast<int>(stmt.columnInt(12));
    t.processorPreset = stmt.columnText(13);
    t.publicListing   = stmt.columnInt(14) != 0;
    t.genre           = stmt.columnText(15);
    t.website         = stmt.columnText(16);
    t.enabled         = stmt.columnInt(17) != 0;
    t.reconnectMs     = static_cast<int>(stmt.columnInt(18));
    return t;
}
constexpr const char* kTargetColumns =
    "id,station_id,name,protocol,host,port,mount,username,credential_key,codec,bitrate_kbps,"
    "sample_rate,channels,processor_preset,public_listing,genre,website,enabled,reconnect_ms";
} // namespace

std::vector<StreamTarget> StreamTargetRepository::forStation(EntityId stationId, bool enabledOnly) {
    auto stmt = db_.prepare(std::string("SELECT ") + kTargetColumns +
                            " FROM stream_target WHERE station_id=?" +
                            (enabledOnly ? " AND enabled=1" : "") + " ORDER BY name");
    stmt.bind(1, stationId);
    std::vector<StreamTarget> out;
    while (stmt.step()) out.push_back(readTarget(stmt));
    return out;
}

std::optional<StreamTarget> StreamTargetRepository::byId(EntityId id) {
    auto stmt = db_.prepare(std::string("SELECT ") + kTargetColumns + " FROM stream_target WHERE id=?");
    stmt.bind(1, id);
    if (!stmt.step()) return std::nullopt;
    return readTarget(stmt);
}

void StreamTargetRepository::remove(EntityId id) {
    auto stmt = db_.prepare("DELETE FROM stream_target WHERE id=?");
    stmt.bind(1, id);
    stmt.execute();
}

void StreamTargetRepository::recordHealth(EntityId targetId, const std::string& state, int listeners,
                                          std::int64_t bytesSent, int droppedFrames, int latencyMs,
                                          const std::string& detail) {
    auto stmt = db_.prepare("INSERT INTO stream_health (target_id,state,listeners,bytes_sent,"
                            "dropped_frames,latency_ms,detail) VALUES (?,?,?,?,?,?,?)");
    stmt.bind(1, targetId).bind(2, state).bind(3, static_cast<std::int64_t>(listeners))
        .bind(4, bytesSent).bind(5, static_cast<std::int64_t>(droppedFrames))
        .bind(6, static_cast<std::int64_t>(latencyMs)).bind(7, detail);
    stmt.execute();
}

} // namespace cw::db
