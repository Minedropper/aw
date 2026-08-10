// CarrierWave Scheduler - rotation rules, clockwheels and log construction
#pragma once

#include "cw/db/Models.hpp"
#include "cw/db/Repositories.hpp"

#include <chrono>
#include <functional>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace cw::sched {

using db::Category;
using db::Clockwheel;
using db::ElementType;
using db::EntityId;
using db::MediaItem;
using db::ScheduleEntry;
using db::kNoEntity;

/// Weighting applied when scoring rotation candidates. Every term is normalised
/// to 0..1 before weighting, so the weights are directly comparable.
struct RotationWeights {
    double restTime      = 1.0;   ///< favour titles that have been resting longest
    double playBalance   = 0.6;   ///< favour titles with fewer total plays
    double energyMatch   = 0.5;   ///< match the target energy of the daypart
    double tempoFlow     = 0.35;  ///< prefer smooth BPM transitions
    double keyCompat     = 0.2;   ///< prefer harmonically compatible keys
    double randomness    = 0.15;  ///< breaks ties, keeps the sound unpredictable
};

/// Everything the scoring function needs to know about where we are in the hour.
struct RotationContext {
    double      targetEnergy{0.5};
    double      previousBpm{0.0};
    std::string previousKey;
    std::string previousArtist;
    std::chrono::system_clock::time_point slotTime{};
};

struct ScoredCandidate {
    MediaItem item;
    double    score{0.0};
    std::string reason;
};

/// Selects the next title for a category, honouring separation and flow rules.
class RotationEngine {
public:
    RotationEngine(db::MediaRepository& media, db::HistoryRepository& history)
        : media_(media), history_(history) {}

    void setWeights(const RotationWeights& weights) noexcept { weights_ = weights; }
    [[nodiscard]] const RotationWeights& weights() const noexcept { return weights_; }

    void setSeed(std::uint32_t seed) noexcept { rng_.seed(seed); }

    /// Ranks the legal candidates for `category`. Empty when the rules leave
    /// nothing playable, which the log builder handles by relaxing separation.
    [[nodiscard]] std::vector<ScoredCandidate> rank(EntityId stationId, const Category& category,
                                                    const RotationContext& context,
                                                    const std::vector<EntityId>& pendingIds,
                                                    const std::vector<std::string>& pendingArtists);

    /// Convenience: the single best candidate, or nullopt.
    [[nodiscard]] std::optional<MediaItem> pick(EntityId stationId, const Category& category,
                                                const RotationContext& context,
                                                const std::vector<EntityId>& pendingIds,
                                                const std::vector<std::string>& pendingArtists);

    /// Harmonic distance on the Camelot wheel; 0 = same key, 6 = furthest.
    [[nodiscard]] static int camelotDistance(const std::string& a, const std::string& b);

private:
    db::MediaRepository&  media_;
    db::HistoryRepository& history_;
    RotationWeights       weights_{};
    std::mt19937          rng_{0xC0FFEEu};
};

/// Result of building one hour of programming.
struct BuiltHour {
    std::vector<ScheduleEntry> entries;
    std::int64_t               plannedMs{0};
    std::int64_t               driftMs{0};    ///< positive = hour overruns
    std::vector<std::string>   warnings;
    [[nodiscard]] bool ok() const noexcept { return warnings.empty(); }
};

/// Builds the playout log from clockwheels, rotation rules and traffic.
///
/// The builder is deterministic given the same seed, database state and start
/// time, which is what makes the scheduler testable and makes a rebuilt log
/// reproducible after an operator edit.
class LogBuilder {
public:
    LogBuilder(db::MediaRepository& media, db::CategoryRepository& categories,
               db::ClockwheelRepository& clocks, db::ScheduleRepository& schedule,
               RotationEngine& rotation)
        : media_(media), categories_(categories), clocks_(clocks),
          schedule_(schedule), rotation_(rotation) {}

    /// Builds a single hour starting at `hourStart` (UTC, minute and second zero).
    [[nodiscard]] BuiltHour buildHour(EntityId stationId,
                                      std::chrono::system_clock::time_point hourStart);

    /// Builds and persists `hours` consecutive hours, replacing pending entries.
    [[nodiscard]] std::vector<BuiltHour> buildAndStore(EntityId stationId,
                                                       std::chrono::system_clock::time_point from,
                                                       int hours);

    /// Energy curve across the broadcast day; drives the rotation context.
    void setDaypartEnergy(std::function<double(int hour)> curve) { energyCurve_ = std::move(curve); }

    /// Maximum tolerated drift before the builder trims or pads the hour.
    void setMaxDriftMs(std::int64_t ms) noexcept { maxDriftMs_ = ms; }

private:
    [[nodiscard]] double energyForHour(int hour) const;

    db::MediaRepository&      media_;
    db::CategoryRepository&   categories_;
    db::ClockwheelRepository& clocks_;
    db::ScheduleRepository&   schedule_;
    RotationEngine&           rotation_;
    std::function<double(int)> energyCurve_;
    std::int64_t              maxDriftMs_{120000};
};

} // namespace cw::sched
