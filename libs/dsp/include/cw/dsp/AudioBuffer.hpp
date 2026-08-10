// CarrierWave DSP - Planar audio buffers and non-owning views
#pragma once

#include "cw/core/Types.hpp"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <span>
#include <vector>

namespace cw::dsp {

using core::ChannelIndex;
using core::FrameCount;
using core::Sample;

/// Non-owning planar view handed to DSP modules. Zero allocation, zero copy.
class AudioBufferView {
public:
    AudioBufferView() = default;
    AudioBufferView(Sample* const* channels, ChannelIndex channelCount, FrameCount frames)
        : channels_(channels), channelCount_(channelCount), frames_(frames) {}

    [[nodiscard]] ChannelIndex channels() const noexcept { return channelCount_; }
    [[nodiscard]] FrameCount   frames()   const noexcept { return frames_; }
    [[nodiscard]] bool         empty()    const noexcept { return channelCount_ == 0 || frames_ == 0; }

    [[nodiscard]] Sample*       channel(ChannelIndex c)       noexcept { return channels_[c]; }
    [[nodiscard]] const Sample* channel(ChannelIndex c) const noexcept { return channels_[c]; }

    [[nodiscard]] std::span<Sample> span(ChannelIndex c) noexcept {
        return { channels_[c], frames_ };
    }
    [[nodiscard]] std::span<const Sample> span(ChannelIndex c) const noexcept {
        return { channels_[c], frames_ };
    }

    void clear() noexcept {
        for (ChannelIndex c = 0; c < channelCount_; ++c)
            std::memset(channels_[c], 0, sizeof(Sample) * frames_);
    }

    void applyGain(float gain) noexcept {
        for (ChannelIndex c = 0; c < channelCount_; ++c) {
            Sample* p = channels_[c];
            for (FrameCount i = 0; i < frames_; ++i) p[i] *= gain;
        }
    }

    /// Linear ramp, used for click-free fader moves inside a block.
    void applyGainRamp(float from, float to) noexcept {
        if (frames_ == 0) return;
        const float step = (to - from) / static_cast<float>(frames_);
        for (ChannelIndex c = 0; c < channelCount_; ++c) {
            Sample* p = channels_[c];
            float   g = from;
            for (FrameCount i = 0; i < frames_; ++i, g += step) p[i] *= g;
        }
    }

    void addFrom(const AudioBufferView& src, float gain = 1.0f) noexcept {
        const auto ch = std::min(channelCount_, src.channels());
        const auto n  = std::min(frames_, src.frames());
        for (ChannelIndex c = 0; c < ch; ++c) {
            Sample*       d = channels_[c];
            const Sample* s = src.channel(c);
            for (FrameCount i = 0; i < n; ++i) d[i] += s[i] * gain;
        }
    }

    void copyFrom(const AudioBufferView& src) noexcept {
        const auto ch = std::min(channelCount_, src.channels());
        const auto n  = std::min(frames_, src.frames());
        for (ChannelIndex c = 0; c < ch; ++c)
            std::memcpy(channels_[c], src.channel(c), sizeof(Sample) * n);
    }

    [[nodiscard]] float peak() const noexcept {
        float m = 0.0f;
        for (ChannelIndex c = 0; c < channelCount_; ++c) {
            const Sample* p = channels_[c];
            for (FrameCount i = 0; i < frames_; ++i) m = std::max(m, std::fabs(p[i]));
        }
        return m;
    }

    [[nodiscard]] AudioBufferView withFrames(FrameCount n) const noexcept {
        return AudioBufferView(channels_, channelCount_, std::min(n, frames_));
    }

private:
    Sample* const* channels_{nullptr};
    ChannelIndex   channelCount_{0};
    FrameCount     frames_{0};
};

/// Owning planar buffer with a stable channel-pointer table.
class AudioBuffer {
public:
    AudioBuffer() = default;
    AudioBuffer(ChannelIndex channels, FrameCount frames) { resize(channels, frames); }

    // The channel pointer table points into our own storage, so the compiler
    // generated copy would leave a copy aliasing the source buffer. Copies and
    // moves therefore rebuild the table.
    AudioBuffer(const AudioBuffer& other) { assignFrom(other); }
    AudioBuffer& operator=(const AudioBuffer& other) {
        if (this != &other) assignFrom(other);
        return *this;
    }
    AudioBuffer(AudioBuffer&& other) noexcept { moveFrom(std::move(other)); }
    AudioBuffer& operator=(AudioBuffer&& other) noexcept {
        if (this != &other) moveFrom(std::move(other));
        return *this;
    }
    ~AudioBuffer() = default;

    void resize(ChannelIndex channels, FrameCount frames) {
        channelCount_ = channels;
        frames_       = frames;
        data_.assign(static_cast<std::size_t>(channels) * frames, 0.0f);
        rebuildPointers();
    }

    [[nodiscard]] ChannelIndex channels() const noexcept { return channelCount_; }
    [[nodiscard]] FrameCount   frames()   const noexcept { return frames_; }

    [[nodiscard]] Sample*       channel(ChannelIndex c)       noexcept { return pointers_[c]; }
    [[nodiscard]] const Sample* channel(ChannelIndex c) const noexcept { return pointers_[c]; }

    [[nodiscard]] AudioBufferView view() noexcept {
        return AudioBufferView(pointers_.data(), channelCount_, frames_);
    }
    [[nodiscard]] AudioBufferView view(FrameCount frames) noexcept {
        return AudioBufferView(pointers_.data(), channelCount_, std::min(frames, frames_));
    }

    void clear() noexcept { std::fill(data_.begin(), data_.end(), 0.0f); }

private:
    void assignFrom(const AudioBuffer& other) {
        data_         = other.data_;
        channelCount_ = other.channelCount_;
        frames_       = other.frames_;
        rebuildPointers();
    }

    void moveFrom(AudioBuffer&& other) noexcept {
        data_         = std::move(other.data_);
        channelCount_ = other.channelCount_;
        frames_       = other.frames_;
        other.channelCount_ = 0;
        other.frames_       = 0;
        other.pointers_.clear();
        rebuildPointers();
    }

    void rebuildPointers() {
        pointers_.resize(channelCount_);
        for (ChannelIndex c = 0; c < channelCount_; ++c)
            pointers_[c] = data_.data() + static_cast<std::size_t>(c) * frames_;
    }

    std::vector<Sample>  data_;
    std::vector<Sample*> pointers_;
    ChannelIndex         channelCount_{0};
    FrameCount           frames_{0};
};

} // namespace cw::dsp
