// CarrierWave Streaming - encoders, source clients and the multi-target manager
#pragma once

#include "cw/core/RingBuffer.hpp"
#include "cw/core/Types.hpp"
#include "cw/db/Models.hpp"
#include "cw/dsp/AudioBuffer.hpp"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cw::stream {

/// Blocking TCP client socket. Thin on purpose: the streaming protocols we speak
/// are simple enough that a dependency-free socket keeps the deployment small,
/// and Boost.Asio is used only for the optional SRT/RTMP transports.
class TcpSocket {
public:
    TcpSocket() = default;
    ~TcpSocket();

    TcpSocket(const TcpSocket&)            = delete;
    TcpSocket& operator=(const TcpSocket&) = delete;
    TcpSocket(TcpSocket&& other) noexcept;

    bool connect(const std::string& host, int port, int timeoutMs = 5000);
    void close();
    [[nodiscard]] bool connected() const noexcept { return fd_ >= 0; }

    /// Returns bytes written, or -1 on error. Writes are retried until complete.
    std::int64_t writeAll(const void* data, std::size_t size);
    /// Returns bytes read, 0 on timeout, -1 on error.
    std::int64_t read(void* data, std::size_t size, int timeoutMs = 1000);

    bool writeLine(const std::string& line);
    [[nodiscard]] std::string readResponse(int timeoutMs = 5000);

    [[nodiscard]] const std::string& lastError() const noexcept { return lastError_; }

private:
    int         fd_{-1};
    std::string lastError_;
};

struct EncoderSettings {
    std::string      codec{"pcm"};       ///< pcm | mp3 | aac | opus | flac
    int              bitrateKbps{128};
    core::SampleRate sampleRate{44100.0};
    int              channels{2};
    bool             variableBitrate{false};
    int              quality{4};
};

/// Turns float audio into an encoded byte stream for a delivery target.
class IAudioEncoder {
public:
    virtual ~IAudioEncoder() = default;

    [[nodiscard]] virtual std::string codecName() const = 0;
    /// MIME type announced to the streaming server.
    [[nodiscard]] virtual std::string contentType() const = 0;

    virtual bool open(const EncoderSettings& settings, std::string& error) = 0;
    virtual void close() = 0;

    /// Encodes one block, appending to `out`. Returns false on a fatal error.
    virtual bool encode(const dsp::AudioBufferView& input, std::vector<std::uint8_t>& out) = 0;
    /// Flushes any encoder delay at end of stream.
    virtual bool flush(std::vector<std::uint8_t>& out) = 0;

    [[nodiscard]] virtual core::FrameCount preferredBlockFrames() const { return 1152; }
};

/// Linear PCM (16-bit little-endian) encoder.
///
/// Used for local archive recording, for the loopback monitor and for servers
/// configured to accept audio/L16. It is always available, which guarantees the
/// archive and aircheck features work in every build.
class PcmEncoder final : public IAudioEncoder {
public:
    [[nodiscard]] std::string codecName() const override { return "pcm"; }
    [[nodiscard]] std::string contentType() const override { return "audio/L16"; }

    bool open(const EncoderSettings& settings, std::string& error) override;
    void close() override {}
    bool encode(const dsp::AudioBufferView& input, std::vector<std::uint8_t>& out) override;
    bool flush(std::vector<std::uint8_t>&) override { return true; }

private:
    EncoderSettings settings_{};
    std::uint32_t   ditherState_{0x1234567u};
};

/// Encoder factory. Codecs beyond PCM are provided by the FFmpeg backend, which
/// is compiled in when FFmpeg is available at configure time. `error` explains
/// precisely what is missing when a codec cannot be provided, so an operator is
/// never left with a silently dead stream.
[[nodiscard]] std::unique_ptr<IAudioEncoder> makeEncoder(const std::string& codec, std::string& error);
[[nodiscard]] std::vector<std::string> availableCodecs();

enum class StreamState : std::uint8_t { Idle, Connecting, Connected, Reconnecting, Failed, Stopped };

[[nodiscard]] std::string_view toString(StreamState state);

struct StreamStatistics {
    StreamState   state{StreamState::Idle};
    std::uint64_t bytesSent{0};
    std::uint64_t blocksSent{0};
    std::uint64_t dropped{0};
    std::uint32_t reconnects{0};
    double        bufferFillPercent{0.0};
    std::string   detail;
};

/// Icecast 2 / Shoutcast v1+v2 source client.
///
/// Handles the handshake, ICY metadata updates and automatic reconnection with
/// exponential backoff. The audio thread only ever writes into a lock-free ring;
/// all network I/O happens on the target thread, so a stalled server can never
/// stall the mixer.
class IcecastSourceClient {
public:
    IcecastSourceClient(db::StreamTarget target, std::string password);
    ~IcecastSourceClient();

    void start(const core::AudioFormat& format);
    void stop();

    /// Audio thread safe: never blocks, never allocates.
    void submit(const dsp::AudioBufferView& buffer) noexcept;

    /// Updates the now-playing metadata on the server.
    void setMetadata(const std::string& title, const std::string& artist);

    [[nodiscard]] StreamStatistics statistics() const;
    [[nodiscard]] const db::StreamTarget& target() const noexcept { return target_; }

private:
    void run();
    bool connectAndHandshake(TcpSocket& socket, std::string& error);
    void pushMetadata();

    db::StreamTarget          target_;
    std::string               password_;
    core::AudioFormat         format_{};

    std::unique_ptr<core::RingBuffer<float>> ring_;
    std::unique_ptr<IAudioEncoder>           encoder_;

    std::thread               worker_;
    std::atomic<bool>         running_{false};
    std::atomic<StreamState>  state_{StreamState::Idle};
    std::atomic<std::uint64_t> bytesSent_{0};
    std::atomic<std::uint64_t> blocksSent_{0};
    std::atomic<std::uint64_t> dropped_{0};
    std::atomic<std::uint32_t> reconnects_{0};

    mutable std::mutex        metaMutex_;
    std::string               pendingMetadata_;
    std::atomic<bool>         metadataDirty_{false};
    std::string               detail_;
    mutable std::mutex        detailMutex_;
};

/// Fans the programme bus out to every configured target. Targets are fully
/// independent: one failing server never affects another, and there is no fixed
/// limit on how many run at once.
class StreamManager {
public:
    ~StreamManager();

    void prepare(const core::AudioFormat& format);

    /// Adds a target. `password` is supplied by the secure credential store.
    void addTarget(const db::StreamTarget& target, const std::string& password);
    void removeTarget(db::EntityId targetId);
    void startAll();
    void stopAll();

    /// Audio thread safe.
    void submit(const dsp::AudioBufferView& buffer) noexcept;
    void setMetadata(const std::string& title, const std::string& artist);

    [[nodiscard]] std::vector<std::pair<db::EntityId, StreamStatistics>> statistics() const;
    [[nodiscard]] std::size_t targetCount() const;

private:
    mutable std::mutex mutex_;
    std::vector<std::pair<db::EntityId, std::unique_ptr<IcecastSourceClient>>> clients_;
    core::AudioFormat format_{};
};

} // namespace cw::stream
