#include "cw/sched/Scheduler.hpp"

#include "cw/core/Logger.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace cw::sched {
namespace {

/// Camelot notation: "8A", "12B". Returns {number, isMinor} or nullopt.
std::optional<std::pair<int, bool>> parseCamelot(const std::string& key) {
    if (key.size() < 2) return std::nullopt;
    const char letter = static_cast<char>(std::toupper(key.back()));
    if (letter != 'A' && letter != 'B') return std::nullopt;
    try {
        const int number = std::stoi(key.substr(0, key.size() - 1));
        if (number < 1 || number > 12) return std::nullopt;
        return std::make_pair(number, letter == 'A');
    } catch (...) {
        return std::nullopt;
    }
}

double normalise(double value, double lo, double hi) {
    if (hi <= lo) return 0.0;
    return std::clamp((value - lo) / (hi - lo), 0.0, 1.0);
}

} // namespace

int RotationEngine::camelotDistance(const std::string& a, const std::string& b) {
    const auto left  = parseCamelot(a);
    const auto right = parseCamelot(b);
    if (!left || !right) return 3;                       // unknown key: neutral cost

    const int wheelDistance = std::min(std::abs(left->first - right->first),
                                       12 - std::abs(left->first - right->first));
    const bool sameMode = left->second == right->second;

    if (wheelDistance == 0 && sameMode) return 0;        // identical key
    if (wheelDistance == 0)             return 1;        // relative major/minor
    if (wheelDistance == 1 && sameMode) return 1;        // adjacent on the wheel
    return 2 + wheelDistance;
}

std::vector<ScoredCandidate> RotationEngine::rank(EntityId stationId, const Category& category,
                                                  const RotationContext& context,
                                                  const std::vector<EntityId>& pendingIds,
                                                  const std::vector<std::string>& pendingArtists) {
    db::RotationQuery query;
    query.stationId            = stationId;
    query.categoryId           = category.id;
    query.minRestMinutes       = category.minRestMinutes;
    query.minArtistRestMinutes = category.minArtistRestMinutes;
    query.minTitleRestMinutes  = category.minTitleRestMinutes;
    query.nowUtc               = db::utcStringFrom(context.slotTime);
    query.limit                = 40;
    query.pendingIds           = pendingIds;
    query.pendingArtists       = pendingArtists;

    auto candidates = media_.rotationCandidates(query);
    if (candidates.empty()) return {};

    // The SQL already ordered by rest time, so index position is the rest rank.
    std::vector<ScoredCandidate> scored;
    scored.reserve(candidates.size());

    std::int64_t maxPlays = 1;
    for (const auto& item : candidates) maxPlays = std::max(maxPlays, item.playCount);

    std::uniform_real_distribution<double> jitter(0.0, 1.0);

    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const auto& item = candidates[i];

        const double restScore =
            1.0 - static_cast<double>(i) / static_cast<double>(candidates.size());
        const double balanceScore =
            1.0 - normalise(static_cast<double>(item.playCount), 0.0, static_cast<double>(maxPlays));
        const double energyScore =
            1.0 - std::min(1.0, std::fabs(item.energy - context.targetEnergy) / 0.5);

        double tempoScore = 0.5;
        if (context.previousBpm > 1.0 && item.bpm > 1.0) {
            const double delta = std::fabs(item.bpm - context.previousBpm);
            // Within 6 BPM is a seamless transition; beyond 24 BPM is a hard cut.
            tempoScore = 1.0 - std::clamp((delta - 6.0) / 18.0, 0.0, 1.0);
        }

        const double keyScore = 1.0 - std::clamp(
            static_cast<double>(camelotDistance(context.previousKey, item.musicKey)) / 6.0, 0.0, 1.0);

        const double random = jitter(rng_);

        const double score = weights_.restTime    * restScore
                           + weights_.playBalance * balanceScore
                           + weights_.energyMatch * energyScore
                           + weights_.tempoFlow   * tempoScore
                           + weights_.keyCompat   * keyScore
                           + weights_.randomness  * random;

        scored.push_back(ScoredCandidate{
            item, score,
            std::format("rest {:.2f} balance {:.2f} energy {:.2f} tempo {:.2f} key {:.2f}",
                        restScore, balanceScore, energyScore, tempoScore, keyScore) });
    }

    std::stable_sort(scored.begin(), scored.end(),
                     [](const auto& a, const auto& b) { return a.score > b.score; });
    return scored;
}

std::optional<MediaItem> RotationEngine::pick(EntityId stationId, const Category& category,
                                              const RotationContext& context,
                                              const std::vector<EntityId>& pendingIds,
                                              const std::vector<std::string>& pendingArtists) {
    auto ranked = rank(stationId, category, context, pendingIds, pendingArtists);
    if (!ranked.empty()) return ranked.front().item;

    // Rules exhausted the category. Relax artist separation first, then title
    // rest; going silent is never an acceptable outcome on air.
    Category relaxed = category;
    relaxed.minArtistRestMinutes = std::max(0, category.minArtistRestMinutes / 3);
    ranked = rank(stationId, relaxed, context, pendingIds, {});
    if (!ranked.empty()) {
        CW_LOG_WARN("sched", "relaxed artist separation for category {}", category.code);
        return ranked.front().item;
    }

    relaxed.minRestMinutes      = 0;
    relaxed.minTitleRestMinutes = 0;
    ranked = rank(stationId, relaxed, context, pendingIds, {});
    if (!ranked.empty()) {
        CW_LOG_WARN("sched", "relaxed all separation rules for category {}", category.code);
        return ranked.front().item;
    }
    return std::nullopt;
}

// ------------------------------------------------------------------ LogBuilder

double LogBuilder::energyForHour(int hour) const {
    if (energyCurve_) return std::clamp(energyCurve_(hour), 0.0, 1.0);
    // Default curve: breakfast and drive time are high energy, overnight is calm.
    static constexpr double kCurve[24] = {
        0.25, 0.20, 0.20, 0.25, 0.35, 0.55, 0.75, 0.85,
        0.85, 0.70, 0.60, 0.60, 0.65, 0.60, 0.60, 0.70,
        0.85, 0.85, 0.75, 0.65, 0.60, 0.50, 0.40, 0.30 };
    return kCurve[std::clamp(hour, 0, 23)];
}

BuiltHour LogBuilder::buildHour(EntityId stationId,
                                std::chrono::system_clock::time_point hourStart) {
    BuiltHour result;

    const auto days   = std::chrono::floor<std::chrono::days>(hourStart);
    const std::chrono::year_month_day date{ days };
    const std::chrono::weekday weekday{ days };
    const auto timeOfDay = std::chrono::hh_mm_ss{ hourStart - days };
    const int  hour      = static_cast<int>(timeOfDay.hours().count());
    // std::chrono::weekday is Sunday-based; the schema uses Monday = 0.
    const int  weekdayIndex = static_cast<int>((weekday.c_encoding() + 6) % 7);
    (void)date;

    auto wheel = clocks_.forSlot(stationId, weekdayIndex, hour);
    if (!wheel) {
        result.warnings.push_back(
            std::format("no clockwheel assigned for weekday {} hour {}", weekdayIndex, hour));
        return result;
    }

    RotationContext context;
    context.targetEnergy = energyForHour(hour);
    context.slotTime     = hourStart;

    std::vector<EntityId>    pendingIds;
    std::vector<std::string> pendingArtists;

    std::int64_t cursorMs = 0;
    int          position = 0;

    for (const auto& slot : wheel->slots) {
        // Hard-timed elements (news, network joins) reset the cursor: everything
        // before them is trimmed, everything after is pushed back.
        if (slot.hardTime && slot.offsetSeconds >= 0) {
            const std::int64_t target = static_cast<std::int64_t>(slot.offsetSeconds) * 1000;
            if (cursorMs > target + maxDriftMs_) {
                result.warnings.push_back(std::format(
                    "hard time at {}s overrun by {} ms", slot.offsetSeconds, cursorMs - target));
            }
            cursorMs = target;
        }

        ScheduleEntry entry;
        entry.stationId    = stationId;
        entry.position     = position++;
        entry.elementType  = slot.elementType;
        entry.hardTime     = slot.hardTime;
        entry.scheduledUtc = db::utcStringFrom(hourStart + std::chrono::milliseconds(cursorMs));
        entry.note         = slot.note;

        std::optional<MediaItem> chosen;

        if (slot.mediaId != kNoEntity) {
            chosen = media_.byId(slot.mediaId);
            if (!chosen)
                result.warnings.push_back(std::format("fixed media {} is missing", slot.mediaId));
        } else if (slot.categoryId != kNoEntity) {
            if (auto category = categories_.byId(slot.categoryId)) {
                chosen = rotation_.pick(stationId, *category, context, pendingIds, pendingArtists);
                if (!chosen)
                    result.warnings.push_back(
                        std::format("category {} has no playable item", category->code));
            } else {
                result.warnings.push_back(std::format("category {} is missing", slot.categoryId));
            }
        }

        if (chosen) {
            entry.mediaId    = chosen->id;
            entry.durationMs = chosen->effectiveDurationMs();

            pendingIds.push_back(chosen->id);
            if (!chosen->artist.empty()) pendingArtists.push_back(chosen->artist);
            context.previousBpm    = chosen->bpm;
            context.previousKey    = chosen->musicKey;
            context.previousArtist = chosen->artist;
        } else {
            entry.durationMs = slot.durationHintMs;
            entry.state      = "unresolved";
        }

        cursorMs += entry.durationMs;
        context.slotTime = hourStart + std::chrono::milliseconds(cursorMs);
        result.entries.push_back(std::move(entry));
    }

    result.plannedMs = cursorMs;
    result.driftMs   = cursorMs - 3600000;

    if (std::llabs(result.driftMs) > maxDriftMs_) {
        result.warnings.push_back(std::format(
            "hour drifts by {} ms, beyond the {} ms tolerance", result.driftMs, maxDriftMs_));
    }
    return result;
}

std::vector<BuiltHour> LogBuilder::buildAndStore(EntityId stationId,
                                                 std::chrono::system_clock::time_point from,
                                                 int hours) {
    std::vector<BuiltHour> built;
    built.reserve(static_cast<std::size_t>(std::max(0, hours)));

    auto cursor = std::chrono::floor<std::chrono::hours>(from);
    for (int i = 0; i < hours; ++i) {
        auto hour = buildHour(stationId, cursor);
        if (!hour.entries.empty()) {
            schedule_.replaceRange(stationId,
                                   db::utcStringFrom(cursor),
                                   db::utcStringFrom(cursor + std::chrono::hours(1)),
                                   hour.entries);
        }
        for (const auto& warning : hour.warnings)
            CW_LOG_WARN("sched", "{}: {}", db::utcStringFrom(cursor), warning);

        built.push_back(std::move(hour));
        cursor += std::chrono::hours(1);
    }
    return built;
}

} // namespace cw::sched
