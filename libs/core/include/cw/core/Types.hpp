// CarrierWave Broadcast Suite - Core type vocabulary
// Copyright (c) 2026 CarrierWave Systems. All rights reserved.
#pragma once

#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

namespace cw::core {

using SampleRate   = double;
using ChannelIndex = std::uint32_t;
using FrameCount   = std::uint32_t;
using SampleIndex  = std::uint64_t;
using Sample       = float;      // interleaved-free planar float is the engine currency
using Decibels     = double;

using Clock     = std::chrono::steady_clock;
using WallClock = std::chrono::system_clock;
using Millis    = std::chrono::milliseconds;

/// Unique, stable identifier for a persisted entity (SQLite rowid domain).
using EntityId                 = std::int64_t;
inline constexpr EntityId kNoEntity = -1;

inline constexpr double kPi     = 3.14159265358979323846;
inline constexpr double kSqrt2  = 1.41421356237309504880;
inline constexpr double kMinGain = 1.0e-9;          // -180 dBFS, our silence floor
inline constexpr Decibels kSilenceDb = -180.0;

[[nodiscard]] inline Decibels gainToDb(double gain) noexcept {
    return gain <= kMinGain ? kSilenceDb : 20.0 * std::log10(gain);
}

[[nodiscard]] inline double dbToGain(Decibels db) noexcept {
    return db <= kSilenceDb ? 0.0 : std::pow(10.0, db / 20.0);
}

/// Time-constant to one-pole coefficient. `tauMs` is the 1/e time.
[[nodiscard]] inline double onePoleCoeff(double tauMs, SampleRate sr) noexcept {
    if (tauMs <= 0.0 || sr <= 0.0) return 0.0;
    return std::exp(-1.0 / ((tauMs / 1000.0) * sr));
}

/// Flush denormals cheaply and portably (no FTZ dependency).
[[nodiscard]] inline float flushDenormal(float v) noexcept {
    return (std::fabs(v) < 1.0e-30f) ? 0.0f : v;
}

enum class TransportState : std::uint8_t { Stopped, Cueing, Playing, Paused, Ending, Faded };

enum class ChannelLayout : std::uint8_t { Mono = 1, Stereo = 2 };

struct AudioFormat {
    SampleRate    sampleRate  = 48000.0;
    ChannelIndex  channels    = 2;
    FrameCount    blockFrames = 512;

    [[nodiscard]] bool operator==(const AudioFormat&) const noexcept = default;
    [[nodiscard]] double blockMillis() const noexcept {
        return sampleRate > 0.0 ? (1000.0 * static_cast<double>(blockFrames) / sampleRate) : 0.0;
    }
};

} // namespace cw::core
