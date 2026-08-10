// CarrierWave Database - domain models
#pragma once

#include "cw/core/Types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace cw::db {

using core::EntityId;
using core::kNoEntity;

struct Station {
    EntityId    id{kNoEntity};
    std::string name;
    std::string slogan;
    std::string timezone{"UTC"};
    double      targetLufs{-16.0};
    double      ceilingDbtp{-1.0};
    std::string processorPreset{"Internet Radio"};
    bool        active{true};
};

enum class CategoryKind { Music, Jingle, Commercial, News, Bed, Sweeper, Promo, Other };

[[nodiscard]] std::string toString(CategoryKind kind);
[[nodiscard]] CategoryKind categoryKindFromString(const std::string& text);

struct Category {
    EntityId     id{kNoEntity};
    EntityId     stationId{kNoEntity};
    std::string  code;
    std::string  name;
    std::string  colour{"#4C8DFF"};
    CategoryKind kind{CategoryKind::Music};
    int          minRestMinutes{90};
    int          minArtistRestMinutes{45};
    int          minTitleRestMinutes{240};
    double       rotationWeight{1.0};
};

struct MediaItem {
    EntityId    id{kNoEntity};
    EntityId    stationId{kNoEntity};
    EntityId    categoryId{kNoEntity};
    std::string path;
    std::string title;
    std::string artist;
    std::string album;
    int         year{0};
    std::string isrc;
    std::int64_t durationMs{0};
    std::int64_t introMs{0};
    std::int64_t outroMs{0};
    std::int64_t hookStartMs{0};
    std::int64_t cueInMs{0};
    std::int64_t cueOutMs{0};
    std::int64_t fadeInMs{0};
    std::int64_t fadeOutMs{0};
    double       bpm{0.0};
    std::string  musicKey;
    double       energy{0.5};
    std::string  mood;
    double       gainDb{0.0};
    std::optional<double> loudnessLufs;
    std::optional<double> truePeakDbtp;
    std::string  fingerprint;
    int          sampleRate{0};
    int          channels{2};
    bool         enabled{true};
    std::int64_t playCount{0};
    std::string  lastPlayedUtc;
    std::string  startDate;
    std::string  endDate;

    /// Effective playable length once cue points are honoured.
    [[nodiscard]] std::int64_t effectiveDurationMs() const noexcept {
        const auto out = cueOutMs > 0 ? cueOutMs : durationMs;
        return out > cueInMs ? out - cueInMs : durationMs;
    }
};

enum class ElementType { Category, Jingle, News, Commercial, VoiceTrack, Fixed, Break };

[[nodiscard]] std::string toString(ElementType type);
[[nodiscard]] ElementType elementTypeFromString(const std::string& text);

struct ClockwheelSlot {
    EntityId    id{kNoEntity};
    EntityId    clockwheelId{kNoEntity};
    int         position{0};
    ElementType elementType{ElementType::Category};
    EntityId    categoryId{kNoEntity};
    EntityId    mediaId{kNoEntity};
    int         offsetSeconds{-1};       ///< -1 = sequential; otherwise a fixed offset in the hour
    std::int64_t durationHintMs{0};
    bool        hardTime{false};
    std::string note;
};

struct Clockwheel {
    EntityId    id{kNoEntity};
    EntityId    stationId{kNoEntity};
    std::string name;
    std::string description;
    std::vector<ClockwheelSlot> slots;

    [[nodiscard]] std::int64_t plannedDurationMs() const noexcept {
        std::int64_t total = 0;
        for (const auto& slot : slots) total += slot.durationHintMs;
        return total;
    }
};

struct ScheduleEntry {
    EntityId     id{kNoEntity};
    EntityId     stationId{kNoEntity};
    std::string  scheduledUtc;
    int          position{0};
    ElementType  elementType{ElementType::Category};
    EntityId     mediaId{kNoEntity};
    std::int64_t durationMs{0};
    bool         hardTime{false};
    std::string  state{"pending"};
    std::string  playedUtc;
    std::string  note;
};

struct PlayHistoryEntry {
    EntityId     id{kNoEntity};
    EntityId     stationId{kNoEntity};
    EntityId     mediaId{kNoEntity};
    std::string  startedUtc;
    std::string  endedUtc;
    std::int64_t durationMs{0};
    std::string  title;
    std::string  artist;
    std::string  source{"automation"};
    std::optional<double> loudnessLufs;
};

struct User {
    EntityId    id{kNoEntity};
    std::string username;
    std::string displayName;
    std::string role{"presenter"};
    bool        enabled{true};
    std::string lastLoginUtc;
};

struct StreamTarget {
    EntityId     id{kNoEntity};
    EntityId     stationId{kNoEntity};
    std::string  name;
    std::string  protocol{"icecast"};
    std::string  host;
    int          port{8000};
    std::string  mount{"/stream"};
    std::string  username{"source"};
    std::string  credentialKey;
    std::string  codec{"mp3"};
    int          bitrateKbps{128};
    int          sampleRate{44100};
    int          channels{2};
    std::string  processorPreset;
    bool         publicListing{true};
    std::string  genre;
    std::string  website;
    bool         enabled{true};
    int          reconnectMs{5000};
};

} // namespace cw::db
