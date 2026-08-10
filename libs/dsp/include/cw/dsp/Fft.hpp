// CarrierWave DSP - Radix-2 FFT with precomputed twiddles and window functions
#pragma once

#include "cw/core/Types.hpp"

#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

namespace cw::dsp {

enum class WindowType : std::uint8_t { Rectangular, Hann, Hamming, BlackmanHarris, FlatTop };

/// Fills `out` with the chosen window and returns its coherent gain, which the
/// analyser divides out so that a full-scale sine reads 0 dBFS.
inline double makeWindow(WindowType type, std::vector<double>& out, std::size_t size) {
    out.resize(size);
    const double N = static_cast<double>(size - 1);
    double sum = 0.0;
    for (std::size_t n = 0; n < size; ++n) {
        const double t = static_cast<double>(n) / N;
        double w = 1.0;
        switch (type) {
        case WindowType::Rectangular: w = 1.0; break;
        case WindowType::Hann:        w = 0.5 - 0.5 * std::cos(2.0 * core::kPi * t); break;
        case WindowType::Hamming:     w = 0.54 - 0.46 * std::cos(2.0 * core::kPi * t); break;
        case WindowType::BlackmanHarris:
            w = 0.35875 - 0.48829 * std::cos(2.0 * core::kPi * t)
                        + 0.14128 * std::cos(4.0 * core::kPi * t)
                        - 0.01168 * std::cos(6.0 * core::kPi * t);
            break;
        case WindowType::FlatTop:
            w = 0.21557895 - 0.41663158 * std::cos(2.0 * core::kPi * t)
                           + 0.277263158 * std::cos(4.0 * core::kPi * t)
                           - 0.083578947 * std::cos(6.0 * core::kPi * t)
                           + 0.006947368 * std::cos(8.0 * core::kPi * t);
            break;
        }
        out[n] = w;
        sum += w;
    }
    return sum / static_cast<double>(size);
}

/// In-place iterative radix-2 decimation-in-time FFT.
class Fft {
public:
    explicit Fft(std::size_t size) { resize(size); }
    Fft() = default;

    void resize(std::size_t size) {
        size_ = 1;
        while (size_ < size) size_ <<= 1;
        twiddles_.resize(size_ / 2);
        for (std::size_t k = 0; k < size_ / 2; ++k) {
            const double angle = -2.0 * core::kPi * static_cast<double>(k) / static_cast<double>(size_);
            twiddles_[k] = std::complex<double>(std::cos(angle), std::sin(angle));
        }
        reversal_.resize(size_);
        const std::size_t bits = static_cast<std::size_t>(std::log2(static_cast<double>(size_)));
        for (std::size_t i = 0; i < size_; ++i) {
            std::size_t r = 0;
            for (std::size_t b = 0; b < bits; ++b)
                if (i & (std::size_t{1} << b)) r |= std::size_t{1} << (bits - 1 - b);
            reversal_[i] = r;
        }
        scratch_.resize(size_);
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    void forward(std::vector<std::complex<double>>& data) const {
        if (data.size() != size_) data.resize(size_, {});
        for (std::size_t i = 0; i < size_; ++i)
            if (i < reversal_[i]) std::swap(data[i], data[reversal_[i]]);

        for (std::size_t len = 2; len <= size_; len <<= 1) {
            const std::size_t half = len / 2;
            const std::size_t step = size_ / len;
            for (std::size_t i = 0; i < size_; i += len) {
                for (std::size_t j = 0; j < half; ++j) {
                    const auto w = twiddles_[j * step];
                    const auto u = data[i + j];
                    const auto v = data[i + j + half] * w;
                    data[i + j]        = u + v;
                    data[i + j + half] = u - v;
                }
            }
        }
    }

    /// Real-input magnitude spectrum. `magnitudes` receives size()/2 + 1 bins.
    void magnitudeSpectrum(const std::vector<double>& realInput,
                           std::vector<double>& magnitudes) const {
        scratch_.assign(size_, std::complex<double>{});
        const auto n = std::min(size_, realInput.size());
        for (std::size_t i = 0; i < n; ++i) scratch_[i] = { realInput[i], 0.0 };
        forward(scratch_);
        magnitudes.resize(size_ / 2 + 1);
        const double norm = 2.0 / static_cast<double>(size_);
        for (std::size_t k = 0; k <= size_ / 2; ++k)
            magnitudes[k] = std::abs(scratch_[k]) * norm;
    }

private:
    std::size_t                                size_{1024};
    std::vector<std::complex<double>>          twiddles_;
    std::vector<std::size_t>                   reversal_;
    mutable std::vector<std::complex<double>>  scratch_;
};

} // namespace cw::dsp
