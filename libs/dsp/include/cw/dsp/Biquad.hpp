// CarrierWave DSP - Biquad filter primitives (RBJ cookbook designs, TDF-II)
#pragma once

#include "cw/core/Types.hpp"

#include <cmath>

namespace cw::dsp {

using core::SampleRate;

struct BiquadCoeffs {
    double b0{1.0}, b1{0.0}, b2{0.0}, a1{0.0}, a2{0.0};

    [[nodiscard]] static BiquadCoeffs identity() noexcept { return {}; }

    /// Complex magnitude response at frequency `f` (Hz) for design verification.
    [[nodiscard]] double magnitudeAt(double f, SampleRate sr) const noexcept {
        const double w   = 2.0 * core::kPi * f / sr;
        const double cw1 = std::cos(w),  sw1 = std::sin(w);
        const double cw2 = std::cos(2*w), sw2 = std::sin(2*w);
        const double nr = b0 + b1 * cw1 + b2 * cw2;
        const double ni = -(b1 * sw1 + b2 * sw2);
        const double dr = 1.0 + a1 * cw1 + a2 * cw2;
        const double di = -(a1 * sw1 + a2 * sw2);
        const double n  = std::sqrt(nr * nr + ni * ni);
        const double d  = std::sqrt(dr * dr + di * di);
        return d > 1e-20 ? n / d : 0.0;
    }
};

enum class FilterType : std::uint8_t {
    LowPass, HighPass, BandPass, Notch, AllPass, Peaking, LowShelf, HighShelf
};

/// Coefficient designer. All designs are normalised so that a0 == 1.
class BiquadDesign {
public:
    [[nodiscard]] static BiquadCoeffs make(FilterType type, double freq, double q,
                                           double gainDb, SampleRate sr) noexcept {
        BiquadCoeffs c;
        if (sr <= 0.0) return c;
        freq = std::clamp(freq, 1.0, sr * 0.4999);
        q    = std::max(q, 0.05);

        const double A     = std::pow(10.0, gainDb / 40.0);
        const double w0    = 2.0 * core::kPi * freq / sr;
        const double cosw0 = std::cos(w0);
        const double sinw0 = std::sin(w0);
        const double alpha = sinw0 / (2.0 * q);

        double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
        switch (type) {
        case FilterType::LowPass:
            b0 = (1 - cosw0) / 2; b1 = 1 - cosw0; b2 = b0;
            a0 = 1 + alpha; a1 = -2 * cosw0; a2 = 1 - alpha; break;
        case FilterType::HighPass:
            b0 = (1 + cosw0) / 2; b1 = -(1 + cosw0); b2 = b0;
            a0 = 1 + alpha; a1 = -2 * cosw0; a2 = 1 - alpha; break;
        case FilterType::BandPass: // constant 0 dB peak gain
            b0 = alpha; b1 = 0; b2 = -alpha;
            a0 = 1 + alpha; a1 = -2 * cosw0; a2 = 1 - alpha; break;
        case FilterType::Notch:
            b0 = 1; b1 = -2 * cosw0; b2 = 1;
            a0 = 1 + alpha; a1 = -2 * cosw0; a2 = 1 - alpha; break;
        case FilterType::AllPass:
            b0 = 1 - alpha; b1 = -2 * cosw0; b2 = 1 + alpha;
            a0 = 1 + alpha; a1 = -2 * cosw0; a2 = 1 - alpha; break;
        case FilterType::Peaking:
            b0 = 1 + alpha * A; b1 = -2 * cosw0; b2 = 1 - alpha * A;
            a0 = 1 + alpha / A; a1 = -2 * cosw0; a2 = 1 - alpha / A; break;
        case FilterType::LowShelf: {
            const double s = 2.0 * std::sqrt(A) * alpha;
            b0 =      A * ((A + 1) - (A - 1) * cosw0 + s);
            b1 =  2 * A * ((A - 1) - (A + 1) * cosw0);
            b2 =      A * ((A + 1) - (A - 1) * cosw0 - s);
            a0 =           (A + 1) + (A - 1) * cosw0 + s;
            a1 =     -2 * ((A - 1) + (A + 1) * cosw0);
            a2 =           (A + 1) + (A - 1) * cosw0 - s;
            break; }
        case FilterType::HighShelf: {
            const double s = 2.0 * std::sqrt(A) * alpha;
            b0 =      A * ((A + 1) + (A - 1) * cosw0 + s);
            b1 = -2 * A * ((A - 1) + (A + 1) * cosw0);
            b2 =      A * ((A + 1) + (A - 1) * cosw0 - s);
            a0 =           (A + 1) - (A - 1) * cosw0 + s;
            a1 =      2 * ((A - 1) - (A + 1) * cosw0);
            a2 =           (A + 1) - (A - 1) * cosw0 - s;
            break; }
        }
        const double inv = 1.0 / a0;
        c.b0 = b0 * inv; c.b1 = b1 * inv; c.b2 = b2 * inv;
        c.a1 = a1 * inv; c.a2 = a2 * inv;
        return c;
    }

    /// ITU-R BS.1770-4 stage 1: head-related high-frequency shelf.
    [[nodiscard]] static BiquadCoeffs kWeightingShelf(SampleRate sr) noexcept {
        constexpr double f0 = 1681.974450955533;
        constexpr double G  = 3.999843853973347;
        constexpr double Q  = 0.7071752369554196;
        const double K  = std::tan(core::kPi * f0 / sr);
        const double Vh = std::pow(10.0, G / 20.0);
        const double Vb = std::pow(Vh, 0.4996667741545416);
        const double a0 = 1.0 + K / Q + K * K;
        BiquadCoeffs c;
        c.b0 = (Vh + Vb * K / Q + K * K) / a0;
        c.b1 = 2.0 * (K * K - Vh) / a0;
        c.b2 = (Vh - Vb * K / Q + K * K) / a0;
        c.a1 = 2.0 * (K * K - 1.0) / a0;
        c.a2 = (1.0 - K / Q + K * K) / a0;
        return c;
    }

    /// ITU-R BS.1770-4 stage 2: RLB high-pass.
    [[nodiscard]] static BiquadCoeffs kWeightingHighPass(SampleRate sr) noexcept {
        constexpr double f0 = 38.13547087602444;
        constexpr double Q  = 0.5003270373238773;
        const double K  = std::tan(core::kPi * f0 / sr);
        const double den = 1.0 + K / Q + K * K;
        BiquadCoeffs c;
        c.b0 = 1.0; c.b1 = -2.0; c.b2 = 1.0;
        c.a1 = 2.0 * (K * K - 1.0) / den;
        c.a2 = (1.0 - K / Q + K * K) / den;
        return c;
    }
};

/// Transposed Direct Form II biquad - best numerical behaviour for float audio.
class Biquad {
public:
    void setCoeffs(const BiquadCoeffs& c) noexcept { c_ = c; }
    [[nodiscard]] const BiquadCoeffs& coeffs() const noexcept { return c_; }

    void reset() noexcept { z1_ = z2_ = 0.0; }

    [[nodiscard]] inline double processSample(double x) noexcept {
        const double y = c_.b0 * x + z1_;
        z1_ = c_.b1 * x - c_.a1 * y + z2_;
        z2_ = c_.b2 * x - c_.a2 * y;
        if (std::fabs(z1_) < 1e-30) z1_ = 0.0;
        if (std::fabs(z2_) < 1e-30) z2_ = 0.0;
        return y;
    }

    void process(float* buffer, std::size_t n) noexcept {
        for (std::size_t i = 0; i < n; ++i)
            buffer[i] = static_cast<float>(processSample(static_cast<double>(buffer[i])));
    }

private:
    BiquadCoeffs c_{};
    double       z1_{0.0}, z2_{0.0};
};

} // namespace cw::dsp
