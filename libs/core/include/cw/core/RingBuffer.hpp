// CarrierWave Broadcast Suite - Lock-free SPSC ring buffer (audio-thread safe)
#pragma once

#include <atomic>
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <vector>

namespace cw::core {

/// Single-producer / single-consumer wait-free ring buffer.
/// Capacity is rounded up to a power of two so index wrapping is a mask.
template <typename T>
class RingBuffer {
    static_assert(std::is_trivially_copyable_v<T>, "RingBuffer requires trivially copyable T");

public:
    explicit RingBuffer(std::size_t minimumCapacity) {
        std::size_t cap = 2;
        while (cap < minimumCapacity + 1) cap <<= 1;
        capacity_ = cap;
        mask_     = cap - 1;
        storage_.resize(cap);
    }

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_ - 1; }

    [[nodiscard]] std::size_t sizeApprox() const noexcept {
        const auto w = write_.load(std::memory_order_acquire);
        const auto r = read_.load(std::memory_order_acquire);
        return (w - r) & mask_;
    }

    [[nodiscard]] std::size_t freeApprox() const noexcept { return capacity() - sizeApprox(); }

    /// Producer side. Returns the number of items actually written.
    std::size_t write(const T* data, std::size_t count) noexcept {
        const auto w     = write_.load(std::memory_order_relaxed);
        const auto r     = read_.load(std::memory_order_acquire);
        const auto avail = capacity_ - 1 - ((w - r) & mask_);
        const auto n     = count < avail ? count : avail;

        const auto first = std::min(n, capacity_ - w);
        std::memcpy(storage_.data() + w, data, first * sizeof(T));
        if (n > first) std::memcpy(storage_.data(), data + first, (n - first) * sizeof(T));

        write_.store((w + n) & mask_, std::memory_order_release);
        return n;
    }

    /// Consumer side. Returns the number of items actually read.
    std::size_t read(T* out, std::size_t count) noexcept {
        const auto r     = read_.load(std::memory_order_relaxed);
        const auto w     = write_.load(std::memory_order_acquire);
        const auto avail = (w - r) & mask_;
        const auto n     = count < avail ? count : avail;

        const auto first = std::min(n, capacity_ - r);
        std::memcpy(out, storage_.data() + r, first * sizeof(T));
        if (n > first) std::memcpy(out + first, storage_.data(), (n - first) * sizeof(T));

        read_.store((r + n) & mask_, std::memory_order_release);
        return n;
    }

    /// Consumer side, non-destructive.
    std::size_t peek(T* out, std::size_t count) const noexcept {
        const auto r     = read_.load(std::memory_order_relaxed);
        const auto w     = write_.load(std::memory_order_acquire);
        const auto avail = (w - r) & mask_;
        const auto n     = count < avail ? count : avail;
        const auto first = std::min(n, capacity_ - r);
        std::memcpy(out, storage_.data() + r, first * sizeof(T));
        if (n > first) std::memcpy(out + first, storage_.data(), (n - first) * sizeof(T));
        return n;
    }

    std::size_t discard(std::size_t count) noexcept {
        const auto r     = read_.load(std::memory_order_relaxed);
        const auto w     = write_.load(std::memory_order_acquire);
        const auto avail = (w - r) & mask_;
        const auto n     = count < avail ? count : avail;
        read_.store((r + n) & mask_, std::memory_order_release);
        return n;
    }

    void reset() noexcept {
        read_.store(0, std::memory_order_relaxed);
        write_.store(0, std::memory_order_relaxed);
    }

private:
    std::size_t          capacity_{};
    std::size_t          mask_{};
    std::vector<T>       storage_;
    alignas(64) std::atomic<std::size_t> read_{0};
    alignas(64) std::atomic<std::size_t> write_{0};
};

} // namespace cw::core
