#include "cw/engine/AudioEngine.hpp"

#include "cw/core/Logger.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace cw::engine {
namespace {

std::uint32_t readLe32(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint16_t readLe16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>(static_cast<std::uint32_t>(p[0]) |
                                      (static_cast<std::uint32_t>(p[1]) << 8));
}

void writeLe32(std::FILE* file, std::uint32_t value) {
    const std::uint8_t bytes[4] = { static_cast<std::uint8_t>(value & 0xff),
                                    static_cast<std::uint8_t>((value >> 8) & 0xff),
                                    static_cast<std::uint8_t>((value >> 16) & 0xff),
                                    static_cast<std::uint8_t>((value >> 24) & 0xff) };
    std::fwrite(bytes, 1, 4, file);
}

void writeLe16(std::FILE* file, std::uint16_t value) {
    const std::uint8_t bytes[2] = { static_cast<std::uint8_t>(value & 0xff),
                                    static_cast<std::uint8_t>((value >> 8) & 0xff) };
    std::fwrite(bytes, 1, 2, file);
}

float decodeSample(const std::uint8_t* p, int bits, bool isFloat) {
    if (isFloat) {
        if (bits == 32) { float v; std::memcpy(&v, p, 4); return v; }
        if (bits == 64) { double v; std::memcpy(&v, p, 8); return static_cast<float>(v); }
        return 0.0f;
    }
    switch (bits) {
    case 8:  return (static_cast<int>(p[0]) - 128) / 128.0f;
    case 16: return static_cast<float>(static_cast<std::int16_t>(readLe16(p))) / 32768.0f;
    case 24: {
        std::int32_t v = static_cast<std::int32_t>(
            (static_cast<std::uint32_t>(p[0]) << 8) | (static_cast<std::uint32_t>(p[1]) << 16) |
            (static_cast<std::uint32_t>(p[2]) << 24));
        return static_cast<float>(v >> 8) / 8388608.0f;
    }
    case 32: return static_cast<float>(static_cast<std::int32_t>(readLe32(p))) / 2147483648.0f;
    default: return 0.0f;
    }
}

} // namespace

// ---------------------------------------------------------------- WavFileSource

WavFileSource::WavFileSource(const std::filesystem::path& path) : path_(path) {
    std::FILE* file = std::fopen(path.string().c_str(), "rb");
    if (file == nullptr) { error_ = "cannot open file"; return; }
    file_ = file;

    std::uint8_t header[12]{};
    if (std::fread(header, 1, 12, file) != 12 ||
        std::memcmp(header, "RIFF", 4) != 0 || std::memcmp(header + 8, "WAVE", 4) != 0) {
        error_ = "not a RIFF/WAVE file";
        return;
    }

    bool haveFormat = false;
    while (true) {
        std::uint8_t chunkHeader[8]{};
        if (std::fread(chunkHeader, 1, 8, file) != 8) break;
        const std::uint32_t chunkSize = readLe32(chunkHeader + 4);

        if (std::memcmp(chunkHeader, "fmt ", 4) == 0) {
            std::vector<std::uint8_t> fmt(std::max<std::uint32_t>(chunkSize, 16));
            if (std::fread(fmt.data(), 1, chunkSize, file) != chunkSize) break;
            std::uint16_t formatTag = readLe16(fmt.data());
            channels_      = readLe16(fmt.data() + 2);
            sampleRate_    = static_cast<double>(readLe32(fmt.data() + 4));
            bitsPerSample_ = readLe16(fmt.data() + 14);
            if (formatTag == 0xFFFE && chunkSize >= 40) formatTag = readLe16(fmt.data() + 24);
            isFloat_   = (formatTag == 3);
            haveFormat = (formatTag == 1 || formatTag == 3);
            if (chunkSize % 2 == 1) std::fseek(file, 1, SEEK_CUR);
        } else if (std::memcmp(chunkHeader, "data", 4) == 0) {
            dataOffset_ = static_cast<std::uint64_t>(std::ftell(file));
            const std::uint32_t bytesPerFrame =
                static_cast<std::uint32_t>(channels_) * static_cast<std::uint32_t>(bitsPerSample_ / 8);
            lengthFrames_ = bytesPerFrame > 0 ? chunkSize / bytesPerFrame : 0;
            break;
        } else {
            std::fseek(file, static_cast<long>(chunkSize + (chunkSize % 2)), SEEK_CUR);
        }
    }

    if (!haveFormat || dataOffset_ == 0 || channels_ == 0) {
        error_ = "unsupported or truncated WAV file";
        return;
    }
    std::fseek(file, static_cast<long>(dataOffset_), SEEK_SET);
    valid_ = true;
}

WavFileSource::~WavFileSource() {
    if (file_ != nullptr) std::fclose(static_cast<std::FILE*>(file_));
}

FrameCount WavFileSource::read(AudioBufferView& buffer) {
    if (!valid_ || file_ == nullptr) { buffer.clear(); return 0; }

    const auto bytesPerSample = static_cast<std::size_t>(bitsPerSample_ / 8);
    const auto bytesPerFrame  = bytesPerSample * channels_;
    const auto wanted         = std::min<std::uint64_t>(buffer.frames(),
                                                        lengthFrames_ - std::min(position_, lengthFrames_));
    if (wanted == 0) { buffer.clear(); return 0; }

    scratch_.resize(static_cast<std::size_t>(wanted) * bytesPerFrame);
    const auto got = std::fread(scratch_.data(), 1, scratch_.size(), static_cast<std::FILE*>(file_));
    const auto frames = static_cast<FrameCount>(got / bytesPerFrame);

    const auto outChannels = std::min<core::ChannelIndex>(buffer.channels(), channels_);
    for (FrameCount i = 0; i < frames; ++i) {
        const std::uint8_t* frame = scratch_.data() + static_cast<std::size_t>(i) * bytesPerFrame;
        for (core::ChannelIndex c = 0; c < outChannels; ++c)
            buffer.channel(c)[i] = decodeSample(frame + c * bytesPerSample, bitsPerSample_, isFloat_);
        // Upmix mono sources so a mono cart still fills a stereo deck.
        for (core::ChannelIndex c = outChannels; c < buffer.channels(); ++c)
            buffer.channel(c)[i] = buffer.channel(0)[i];
    }
    for (FrameCount i = frames; i < buffer.frames(); ++i)
        for (core::ChannelIndex c = 0; c < buffer.channels(); ++c)
            buffer.channel(c)[i] = 0.0f;

    position_ += frames;
    return frames;
}

bool WavFileSource::seek(core::SampleIndex frame) {
    if (!valid_ || file_ == nullptr) return false;
    const auto bytesPerFrame = static_cast<std::uint64_t>(bitsPerSample_ / 8) * channels_;
    const auto target = dataOffset_ + std::min(frame, lengthFrames_) * bytesPerFrame;
    if (std::fseek(static_cast<std::FILE*>(file_), static_cast<long>(target), SEEK_SET) != 0)
        return false;
    position_ = std::min(frame, lengthFrames_);
    return true;
}

bool WavFileSource::write(const std::filesystem::path& path, const AudioBuffer& audio,
                          core::SampleRate sampleRate, int bitsPerSample) {
    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);

    std::FILE* file = std::fopen(path.string().c_str(), "wb");
    if (file == nullptr) return false;

    const auto channels      = audio.channels();
    const auto frames        = audio.frames();
    const int  bytesPerSample = bitsPerSample / 8;
    const std::uint32_t dataBytes =
        static_cast<std::uint32_t>(frames) * channels * static_cast<std::uint32_t>(bytesPerSample);

    std::fwrite("RIFF", 1, 4, file);
    writeLe32(file, 36 + dataBytes);
    std::fwrite("WAVEfmt ", 1, 8, file);
    writeLe32(file, 16);
    writeLe16(file, 1);                                    // PCM
    writeLe16(file, static_cast<std::uint16_t>(channels));
    writeLe32(file, static_cast<std::uint32_t>(sampleRate));
    writeLe32(file, static_cast<std::uint32_t>(sampleRate) * channels *
                    static_cast<std::uint32_t>(bytesPerSample));
    writeLe16(file, static_cast<std::uint16_t>(channels * bytesPerSample));
    writeLe16(file, static_cast<std::uint16_t>(bitsPerSample));
    std::fwrite("data", 1, 4, file);
    writeLe32(file, dataBytes);

    for (FrameCount i = 0; i < frames; ++i) {
        for (core::ChannelIndex c = 0; c < channels; ++c) {
            const double sample = std::clamp(static_cast<double>(audio.channel(c)[i]), -1.0, 1.0);
            if (bitsPerSample == 16) {
                writeLe16(file, static_cast<std::uint16_t>(
                    static_cast<std::int16_t>(std::lround(sample * 32767.0))));
            } else if (bitsPerSample == 24) {
                const std::int32_t v = static_cast<std::int32_t>(std::lround(sample * 8388607.0));
                const std::uint8_t bytes[3] = { static_cast<std::uint8_t>(v & 0xff),
                                                static_cast<std::uint8_t>((v >> 8) & 0xff),
                                                static_cast<std::uint8_t>((v >> 16) & 0xff) };
                std::fwrite(bytes, 1, 3, file);
            } else {
                writeLe32(file, static_cast<std::uint32_t>(
                    static_cast<std::int32_t>(std::llround(sample * 2147483647.0))));
            }
        }
    }
    std::fclose(file);
    return true;
}

FrameCount ToneSource::read(AudioBufferView& buffer) {
    const double increment = 2.0 * core::kPi * frequency_ / sr_;
    for (FrameCount i = 0; i < buffer.frames(); ++i) {
        const auto value = static_cast<float>(std::sin(phase_) * gain_);
        for (core::ChannelIndex c = 0; c < buffer.channels(); ++c) buffer.channel(c)[i] = value;
        phase_ += increment;
        if (phase_ > 2.0 * core::kPi) phase_ -= 2.0 * core::kPi;
    }
    position_ += buffer.frames();
    return buffer.frames();
}

// ------------------------------------------------------------------ PlayoutDeck

void PlayoutDeck::prepare(core::SampleRate sampleRate, core::ChannelIndex channels,
                          FrameCount maxFrames) {
    std::lock_guard lock(mutex_);
    sampleRate_ = sampleRate;
    channels_   = channels;
    scratch_.resize(channels, maxFrames);
}

void PlayoutDeck::load(std::shared_ptr<ISampleSource> source, const DeckCue& cue) {
    std::lock_guard lock(mutex_);
    source_ = std::move(source);
    cue_    = cue;

    const double sr = source_ ? source_->sampleRate() : sampleRate_;
    cueInFrames_  = static_cast<core::SampleIndex>(cue.cueInMs * sr / 1000.0);
    cueOutFrames_ = cue.cueOutMs > 0
        ? static_cast<core::SampleIndex>(cue.cueOutMs * sr / 1000.0)
        : (source_ ? source_->lengthFrames() : 0);

    if (source_) source_->seek(cueInFrames_);
    positionFrames_.store(cueInFrames_, std::memory_order_release);

    currentGain_ = core::dbToGain(cue.gainDb);
    targetGain_.store(currentGain_, std::memory_order_relaxed);
    fadeGain_ = cue.fadeInMs > 0 ? 0.0 : 1.0;
    fadeStep_ = cue.fadeInMs > 0 ? 1.0 / (cue.fadeInMs * 0.001 * sampleRate_) : 0.0;
    fading_   = cue.fadeInMs > 0;
    nearEndSignalled_ = false;

    setState(TransportState::Cueing);
}

void PlayoutDeck::unload() {
    std::lock_guard lock(mutex_);
    source_.reset();
    cue_ = DeckCue{};
    setState(TransportState::Stopped);
}

void PlayoutDeck::play() {
    std::lock_guard lock(mutex_);
    if (!source_) return;
    setState(TransportState::Playing);
}

void PlayoutDeck::pause() {
    if (state() == TransportState::Playing) setState(TransportState::Paused);
}

void PlayoutDeck::stop() {
    std::lock_guard lock(mutex_);
    if (source_) source_->seek(cueInFrames_);
    positionFrames_.store(cueInFrames_, std::memory_order_release);
    fadeGain_ = 1.0;
    fading_   = false;
    setState(TransportState::Stopped);
}

void PlayoutDeck::fadeOut(double ms) {
    std::lock_guard lock(mutex_);
    if (ms <= 0.0) { setState(TransportState::Stopped); return; }
    fadeStep_ = -1.0 / (ms * 0.001 * sampleRate_);
    fading_   = true;
    setState(TransportState::Ending);
}

void PlayoutDeck::setState(TransportState state) {
    const auto previous = state_.exchange(state, std::memory_order_acq_rel);
    if (previous != state)
        bus_.post(DeckStateChangedEvent{ index_, state, cue_.title });
}

void PlayoutDeck::process(AudioBufferView& buffer, bool add) {
    const auto current = state();
    if (current != TransportState::Playing && current != TransportState::Ending) {
        if (!add) buffer.clear();
        return;
    }

    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !source_) {
        if (!add) buffer.clear();
        return;
    }

    auto scratch = scratch_.view(buffer.frames());
    const auto produced = source_->read(scratch);

    const auto position = source_->position();
    positionFrames_.store(position, std::memory_order_release);

    // Automatic fade-out into the cue-out point.
    if (cueOutFrames_ > 0 && cue_.fadeOutMs > 0 && !fading_) {
        const auto fadeFrames = static_cast<core::SampleIndex>(cue_.fadeOutMs * 0.001 * sampleRate_);
        if (position + fadeFrames >= cueOutFrames_) {
            fadeStep_ = -1.0 / (cue_.fadeOutMs * 0.001 * sampleRate_);
            fading_   = true;
        }
    }

    const double gain = targetGain_.load(std::memory_order_relaxed);
    for (FrameCount i = 0; i < buffer.frames(); ++i) {
        if (fading_) {
            fadeGain_ = std::clamp(fadeGain_ + fadeStep_, 0.0, 1.0);
            if (fadeGain_ <= 0.0 && fadeStep_ < 0.0) { fading_ = false; }
            if (fadeGain_ >= 1.0 && fadeStep_ > 0.0) { fading_ = false; }
        }
        currentGain_ += (gain - currentGain_) * 0.001;   // click-free fader moves
        const auto applied = static_cast<float>(currentGain_ * fadeGain_);
        for (core::ChannelIndex c = 0; c < buffer.channels(); ++c) {
            const float sample = scratch.channel(c)[i] * applied;
            if (add) buffer.channel(c)[i] += sample;
            else     buffer.channel(c)[i]  = sample;
        }
    }

    const double remaining = remainingSeconds();
    if (!nearEndSignalled_ && remaining > 0.0 && remaining <= 10.0) {
        nearEndSignalled_ = true;
        bus_.post(DeckNearEndEvent{ index_, remaining });
    }

    const bool reachedCueOut = cueOutFrames_ > 0 && position >= cueOutFrames_;
    const bool endOfStream   = produced < buffer.frames();
    const bool fadedToZero   = fadeGain_ <= 0.0 && fadeStep_ < 0.0;

    if (reachedCueOut || endOfStream || fadedToZero) {
        state_.store(fadedToZero ? TransportState::Faded : TransportState::Stopped,
                     std::memory_order_release);
        bus_.post(DeckStateChangedEvent{ index_, state_.load(), cue_.title });
    }
}

bool PlayoutDeck::loaded() const {
    std::lock_guard lock(mutex_);
    return static_cast<bool>(source_);
}

double PlayoutDeck::positionSeconds() const {
    const auto frames = positionFrames_.load(std::memory_order_acquire);
    return frames > cueInFrames_ ? static_cast<double>(frames - cueInFrames_) / sampleRate_ : 0.0;
}

double PlayoutDeck::durationSeconds() const {
    if (cueOutFrames_ <= cueInFrames_) return 0.0;
    return static_cast<double>(cueOutFrames_ - cueInFrames_) / sampleRate_;
}

double PlayoutDeck::remainingSeconds() const {
    const auto frames = positionFrames_.load(std::memory_order_acquire);
    if (cueOutFrames_ <= frames) return 0.0;
    return static_cast<double>(cueOutFrames_ - frames) / sampleRate_;
}

bool PlayoutDeck::inOutro() const {
    const double duration = durationSeconds();
    if (duration <= 0.0) return false;

    // The outro window is capped at half the item so that a short jingle or
    // stinger cannot be considered "already ending" the instant it starts.
    // Without this cap a 1.5 s cart with no outro marker would satisfy the
    // default two-second window immediately and the automation would fire the
    // next item on top of it.
    const double marked = cue_.outroMs > 0 ? static_cast<double>(cue_.outroMs) * 0.001 : 2.0;
    const double window = std::min(marked, duration * 0.5);
    return remainingSeconds() <= window;
}

// ------------------------------------------------------------------------ Mixer

void Mixer::prepare(core::SampleRate sampleRate, core::ChannelIndex channels, FrameCount maxFrames) {
    std::lock_guard lock(mutex_);
    sampleRate_   = sampleRate;
    channelWidth_ = channels;
    scratch_.resize(channels, maxFrames);
    cue_.resize(channels, maxFrames);
    record_.resize(channels, maxFrames);
}

int Mixer::addChannel(const MixerChannelSettings& settings, std::shared_ptr<ISampleSource> source) {
    std::lock_guard lock(mutex_);
    auto channel      = std::make_unique<Channel>();
    channel->id       = nextId_++;
    channel->settings = settings;
    channel->source   = std::move(source);
    const int id      = channel->id;
    channels_.push_back(std::move(channel));
    return id;
}

int Mixer::addDeckChannel(const MixerChannelSettings& settings, PlayoutDeck* deck) {
    std::lock_guard lock(mutex_);
    auto channel      = std::make_unique<Channel>();
    channel->id       = nextId_++;
    channel->settings = settings;
    channel->deck     = deck;
    const int id      = channel->id;
    channels_.push_back(std::move(channel));
    return id;
}

void Mixer::removeChannel(int channelId) {
    std::lock_guard lock(mutex_);
    std::erase_if(channels_, [channelId](const auto& c) { return c->id == channelId; });
}

void Mixer::setChannelSettings(int channelId, const MixerChannelSettings& settings) {
    std::lock_guard lock(mutex_);
    for (auto& channel : channels_)
        if (channel->id == channelId) channel->settings = settings;
}

MixerChannelSettings Mixer::channelSettings(int channelId) const {
    std::lock_guard lock(mutex_);
    for (const auto& channel : channels_)
        if (channel->id == channelId) return channel->settings;
    return {};
}

std::size_t Mixer::channelCount() const {
    std::lock_guard lock(mutex_);
    return channels_.size();
}

double Mixer::channelPeak(int channelId) const {
    std::lock_guard lock(mutex_);
    for (const auto& channel : channels_)
        if (channel->id == channelId) return channel->peak.load(std::memory_order_relaxed);
    return 0.0;
}

void Mixer::process(AudioBufferView& program) {
    std::lock_guard lock(mutex_);
    program.clear();
    auto cue    = cue_.view(program.frames());
    auto record = record_.view(program.frames());
    cue.clear();
    record.clear();

    bool anySolo = false;
    for (const auto& channel : channels_) anySolo |= channel->settings.solo;

    for (auto& channel : channels_) {
        auto scratch = scratch_.view(program.frames());
        scratch.clear();

        if (channel->deck != nullptr)      channel->deck->process(scratch, false);
        else if (channel->source)          channel->source->read(scratch);
        else                               continue;

        const bool audible = anySolo ? channel->settings.solo : !channel->settings.mute;
        const double gain  = core::dbToGain(channel->settings.gainDb);

        // Constant-power pan keeps perceived level steady across the image.
        const double panAngle = (std::clamp(channel->settings.pan, -1.0, 1.0) + 1.0) * 0.25 * core::kPi;
        const double leftGain  = std::cos(panAngle) * gain;
        const double rightGain = std::sin(panAngle) * gain;

        double peak = 0.0;
        for (core::ChannelIndex c = 0; c < scratch.channels(); ++c) {
            const double channelGain = (scratch.channels() >= 2)
                ? (c == 0 ? leftGain : (c == 1 ? rightGain : gain))
                : gain;
            for (FrameCount i = 0; i < scratch.frames(); ++i) {
                const float sample = static_cast<float>(static_cast<double>(scratch.channel(c)[i]) * channelGain);
                peak = std::max(peak, std::fabs(static_cast<double>(sample)));
                if (audible && channel->settings.toProgram) program.channel(c)[i] += sample;
                if (channel->settings.toCue)                cue.channel(c)[i]     += sample;
                if (audible && channel->settings.toRecord)  record.channel(c)[i]  += sample;
            }
        }
        channel->peak.store(peak, std::memory_order_relaxed);
    }
}

AudioBufferView Mixer::cueBus(FrameCount frames)    { return cue_.view(frames); }
AudioBufferView Mixer::recordBus(FrameCount frames) { return record_.view(frames); }

// ---------------------------------------------------------------- RoutingMatrix

void RoutingMatrix::resize(std::size_t sources, std::size_t destinations) {
    std::lock_guard lock(mutex_);
    sources_      = sources;
    destinations_ = destinations;
    grid_.assign(sources * destinations, Crosspoint{});
}

void RoutingMatrix::setGainDb(std::size_t source, std::size_t destination, double db) {
    std::lock_guard lock(mutex_);
    if (source >= sources_ || destination >= destinations_) return;
    grid_[source * destinations_ + destination].target = core::dbToGain(db);
}

double RoutingMatrix::gainDb(std::size_t source, std::size_t destination) const {
    std::lock_guard lock(mutex_);
    if (source >= sources_ || destination >= destinations_) return core::kSilenceDb;
    return core::gainToDb(grid_[source * destinations_ + destination].target);
}

void RoutingMatrix::setConnected(std::size_t source, std::size_t destination, bool connected) {
    std::lock_guard lock(mutex_);
    if (source >= sources_ || destination >= destinations_) return;
    grid_[source * destinations_ + destination].target = connected ? 1.0 : 0.0;
}

bool RoutingMatrix::connected(std::size_t source, std::size_t destination) const {
    std::lock_guard lock(mutex_);
    if (source >= sources_ || destination >= destinations_) return false;
    return grid_[source * destinations_ + destination].target > 0.0;
}

void RoutingMatrix::process(const std::vector<AudioBufferView>& sources,
                            std::vector<AudioBufferView>& destinations) {
    std::lock_guard lock(mutex_);
    for (auto& destination : destinations) destination.clear();

    const auto sourceCount = std::min(sources.size(), sources_);
    const auto destCount   = std::min(destinations.size(), destinations_);

    for (std::size_t s = 0; s < sourceCount; ++s) {
        for (std::size_t d = 0; d < destCount; ++d) {
            auto& crosspoint = grid_[s * destinations_ + d];
            if (crosspoint.target == 0.0 && crosspoint.current == 0.0) continue;

            auto&       destination = destinations[d];
            const auto& source      = sources[s];
            const auto  channels    = std::min(source.channels(), destination.channels());
            const auto  frames      = std::min(source.frames(), destination.frames());

            for (FrameCount i = 0; i < frames; ++i) {
                // 5 ms crossfade per crosspoint change: patching stays silent.
                crosspoint.current += (crosspoint.target - crosspoint.current) * 0.002;
                const auto gain = static_cast<float>(crosspoint.current);
                for (core::ChannelIndex c = 0; c < channels; ++c)
                    destination.channel(c)[i] += source.channel(c)[i] * gain;
            }
        }
    }
}

// -------------------------------------------------------------- DeadAirDetector

void DeadAirDetector::prepare(core::SampleRate sampleRate, double thresholdDb,
                              double triggerSeconds) {
    sampleRate_    = sampleRate > 0.0 ? sampleRate : 48000.0;
    threshold_     = core::dbToGain(thresholdDb);
    triggerFrames_ = static_cast<std::uint64_t>(triggerSeconds * sampleRate_);
    reset();
}

void DeadAirDetector::reset() noexcept {
    silentFrames_.store(0, std::memory_order_release);
    alarming_.store(false, std::memory_order_release);
}

bool DeadAirDetector::process(const AudioBufferView& buffer) noexcept {
    if (buffer.empty()) return false;

    // Frame-accurate accounting: a burst of noise in an otherwise silent block
    // resets the counter, and a partly silent block still accumulates.
    std::uint64_t silent = silentFrames_.load(std::memory_order_relaxed);
    bool declared = false;

    for (FrameCount i = 0; i < buffer.frames(); ++i) {
        double peak = 0.0;
        for (core::ChannelIndex c = 0; c < buffer.channels(); ++c)
            peak = std::max(peak, std::fabs(static_cast<double>(buffer.channel(c)[i])));

        if (peak < threshold_) {
            ++silent;
            if (silent >= triggerFrames_ && !alarming_.load(std::memory_order_relaxed)) {
                alarming_.store(true, std::memory_order_release);
                declared = true;
            }
        } else {
            silent = 0;
            alarming_.store(false, std::memory_order_release);
        }
    }
    silentFrames_.store(silent, std::memory_order_release);
    return declared;
}

double DeadAirDetector::silentSeconds() const noexcept {
    return static_cast<double>(silentFrames_.load(std::memory_order_acquire)) / sampleRate_;
}

} // namespace cw::engine
