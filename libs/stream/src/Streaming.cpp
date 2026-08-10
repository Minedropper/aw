#include "cw/stream/Streaming.hpp"

#include "cw/core/Crypto.hpp"
#include "cw/core/Logger.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <format>

#if defined(_WIN32)
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  pragma comment(lib, "Ws2_32.lib")
using socket_t = SOCKET;
#  define CW_INVALID_SOCKET INVALID_SOCKET
#  define CW_CLOSE_SOCKET closesocket
#else
#  include <arpa/inet.h>
#  include <fcntl.h>
#  include <netdb.h>
#  include <netinet/in.h>
#  include <netinet/tcp.h>
#  include <sys/select.h>
#  include <sys/socket.h>
#  include <unistd.h>
using socket_t = int;
#  define CW_INVALID_SOCKET (-1)
#  define CW_CLOSE_SOCKET ::close
#endif

namespace cw::stream {
namespace {

struct SocketLibrary {
    SocketLibrary() {
#if defined(_WIN32)
        WSADATA data{};
        WSAStartup(MAKEWORD(2, 2), &data);
#endif
    }
    ~SocketLibrary() {
#if defined(_WIN32)
        WSACleanup();
#endif
    }
};

void ensureSocketLibrary() { static SocketLibrary library; }

} // namespace

std::string_view toString(StreamState state) {
    switch (state) {
    case StreamState::Idle:         return "idle";
    case StreamState::Connecting:   return "connecting";
    case StreamState::Connected:    return "connected";
    case StreamState::Reconnecting: return "reconnecting";
    case StreamState::Failed:       return "failed";
    case StreamState::Stopped:      break;
    }
    return "stopped";
}

// ------------------------------------------------------------------- TcpSocket

TcpSocket::~TcpSocket() { close(); }

TcpSocket::TcpSocket(TcpSocket&& other) noexcept
    : fd_(other.fd_), lastError_(std::move(other.lastError_)) {
    other.fd_ = -1;
}

bool TcpSocket::connect(const std::string& host, int port, int timeoutMs) {
    ensureSocketLibrary();
    close();

    addrinfo hints{};
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* results = nullptr;
    const auto service = std::to_string(port);
    if (getaddrinfo(host.c_str(), service.c_str(), &hints, &results) != 0 || results == nullptr) {
        lastError_ = "cannot resolve host " + host;
        return false;
    }

    for (addrinfo* address = results; address != nullptr; address = address->ai_next) {
        const auto handle = ::socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        if (handle == CW_INVALID_SOCKET) continue;

        // Non-blocking connect so a dead server cannot hang the target thread.
#if defined(_WIN32)
        u_long nonBlocking = 1;
        ioctlsocket(handle, FIONBIO, &nonBlocking);
#else
        const int flags = fcntl(handle, F_GETFL, 0);
        fcntl(handle, F_SETFL, flags | O_NONBLOCK);
#endif
        ::connect(handle, address->ai_addr, static_cast<int>(address->ai_addrlen));

        fd_set writeSet;
        FD_ZERO(&writeSet);
        FD_SET(handle, &writeSet);
        timeval timeout{ timeoutMs / 1000, (timeoutMs % 1000) * 1000 };

        if (select(static_cast<int>(handle) + 1, nullptr, &writeSet, nullptr, &timeout) > 0) {
            int error = 0;
            socklen_t length = sizeof(error);
            getsockopt(handle, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length);
            if (error == 0) {
#if defined(_WIN32)
                u_long blocking = 0;
                ioctlsocket(handle, FIONBIO, &blocking);
#else
                fcntl(handle, F_SETFL, flags);
#endif
                const int one = 1;
                setsockopt(handle, IPPROTO_TCP, TCP_NODELAY,
                           reinterpret_cast<const char*>(&one), sizeof(one));
                fd_ = static_cast<int>(handle);
                freeaddrinfo(results);
                return true;
            }
        }
        CW_CLOSE_SOCKET(handle);
    }
    freeaddrinfo(results);
    lastError_ = "connection to " + host + ":" + std::to_string(port) + " failed";
    return false;
}

void TcpSocket::close() {
    if (fd_ >= 0) {
        CW_CLOSE_SOCKET(static_cast<socket_t>(fd_));
        fd_ = -1;
    }
}

std::int64_t TcpSocket::writeAll(const void* data, std::size_t size) {
    if (fd_ < 0) return -1;
    const auto* bytes = static_cast<const char*>(data);
    std::size_t sent = 0;
    while (sent < size) {
        const auto written = ::send(static_cast<socket_t>(fd_), bytes + sent,
                                    static_cast<int>(size - sent), 0);
        if (written <= 0) {
            lastError_ = "socket write failed";
            return -1;
        }
        sent += static_cast<std::size_t>(written);
    }
    return static_cast<std::int64_t>(sent);
}

std::int64_t TcpSocket::read(void* data, std::size_t size, int timeoutMs) {
    if (fd_ < 0) return -1;
    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(static_cast<socket_t>(fd_), &readSet);
    timeval timeout{ timeoutMs / 1000, (timeoutMs % 1000) * 1000 };

    const int ready = select(fd_ + 1, &readSet, nullptr, nullptr, &timeout);
    if (ready == 0) return 0;
    if (ready < 0)  return -1;

    const auto got = ::recv(static_cast<socket_t>(fd_), static_cast<char*>(data),
                            static_cast<int>(size), 0);
    return static_cast<std::int64_t>(got);
}

bool TcpSocket::writeLine(const std::string& line) {
    const std::string payload = line + "\r\n";
    return writeAll(payload.data(), payload.size()) > 0;
}

std::string TcpSocket::readResponse(int timeoutMs) {
    std::string response;
    char buffer[1024];
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    while (std::chrono::steady_clock::now() < deadline) {
        const auto got = read(buffer, sizeof(buffer), 200);
        if (got > 0) {
            response.append(buffer, static_cast<std::size_t>(got));
            if (response.find("\r\n\r\n") != std::string::npos ||
                response.find("\n\n") != std::string::npos) break;
        } else if (got < 0) {
            break;
        } else if (!response.empty()) {
            break;
        }
    }
    return response;
}

// ------------------------------------------------------------------ PcmEncoder

bool PcmEncoder::open(const EncoderSettings& settings, std::string& error) {
    if (settings.channels < 1 || settings.channels > 8) {
        error = "PCM encoder supports 1 to 8 channels";
        return false;
    }
    settings_ = settings;
    return true;
}

bool PcmEncoder::encode(const dsp::AudioBufferView& input, std::vector<std::uint8_t>& out) {
    const auto channels = std::min<core::ChannelIndex>(
        input.channels(), static_cast<core::ChannelIndex>(settings_.channels));
    out.reserve(out.size() + static_cast<std::size_t>(input.frames()) * channels * 2);

    for (core::FrameCount i = 0; i < input.frames(); ++i) {
        for (core::ChannelIndex c = 0; c < channels; ++c) {
            // TPDF dither at the 16-bit LSB keeps quiet passages clean.
            ditherState_ = ditherState_ * 1664525u + 1013904223u;
            const double noise = (static_cast<double>(ditherState_ >> 16 & 0xffff) / 65535.0 - 0.5);
            const double sample = std::clamp(static_cast<double>(input.channel(c)[i]), -1.0, 1.0);
            const auto value = static_cast<std::int16_t>(
                std::clamp(std::lround(sample * 32767.0 + noise), -32768L, 32767L));
            out.push_back(static_cast<std::uint8_t>(value & 0xff));
            out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xff));
        }
    }
    return true;
}

std::vector<std::string> availableCodecs() {
    std::vector<std::string> codecs{ "pcm" };
#if defined(CW_HAVE_FFMPEG)
    codecs.insert(codecs.end(), { "mp3", "aac", "opus", "flac" });
#endif
    return codecs;
}

std::unique_ptr<IAudioEncoder> makeEncoder(const std::string& codec, std::string& error) {
    if (codec == "pcm" || codec == "l16" || codec.empty())
        return std::make_unique<PcmEncoder>();

#if defined(CW_HAVE_FFMPEG)
    if (auto encoder = makeFfmpegEncoder(codec, error)) return encoder;
#else
    error = std::format(
        "codec '{}' requires the FFmpeg backend, which was not available when this build was "
        "configured. Rebuild with -DCW_WITH_FFMPEG=ON and FFmpeg development packages installed, "
        "or select the 'pcm' codec.", codec);
#endif
    return nullptr;
}

// --------------------------------------------------------- IcecastSourceClient

IcecastSourceClient::IcecastSourceClient(db::StreamTarget target, std::string password)
    : target_(std::move(target)), password_(std::move(password)) {}

IcecastSourceClient::~IcecastSourceClient() { stop(); }

void IcecastSourceClient::start(const core::AudioFormat& format) {
    if (running_.load()) return;
    format_ = format;

    // Roughly eight seconds of buffer: enough to ride out a network hiccup,
    // small enough that recovery does not sound like a time machine.
    const auto capacity = static_cast<std::size_t>(format.sampleRate * format.channels * 8);
    ring_ = std::make_unique<core::RingBuffer<float>>(capacity);

    running_.store(true);
    state_.store(StreamState::Connecting);
    worker_ = std::thread([this] { run(); });
}

void IcecastSourceClient::stop() {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) worker_.join();
    state_.store(StreamState::Stopped);
}

void IcecastSourceClient::submit(const dsp::AudioBufferView& buffer) noexcept {
    if (!ring_ || buffer.empty()) return;

    std::array<float, 1024> interleaved{};
    std::size_t fill = 0;
    for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
        for (core::ChannelIndex c = 0; c < buffer.channels(); ++c) {
            interleaved[fill++] = buffer.channel(c)[i];
            if (fill == interleaved.size()) {
                if (ring_->write(interleaved.data(), fill) < fill)
                    dropped_.fetch_add(1, std::memory_order_relaxed);
                fill = 0;
            }
        }
    }
    if (fill > 0 && ring_->write(interleaved.data(), fill) < fill)
        dropped_.fetch_add(1, std::memory_order_relaxed);
}

void IcecastSourceClient::setMetadata(const std::string& title, const std::string& artist) {
    std::lock_guard lock(metaMutex_);
    pendingMetadata_ = artist.empty() ? title : artist + " - " + title;
    metadataDirty_.store(true, std::memory_order_release);
}

bool IcecastSourceClient::connectAndHandshake(TcpSocket& socket, std::string& error) {
    if (!socket.connect(target_.host, target_.port, 5000)) {
        error = socket.lastError();
        return false;
    }

    const std::string contentType = encoder_ ? encoder_->contentType() : "audio/mpeg";

    if (target_.protocol == "shoutcast") {
        // Shoutcast v1: password first on the source port (base port + 1).
        socket.writeLine(password_);
        socket.writeLine(std::format("icy-name:{}", target_.name));
        socket.writeLine(std::format("icy-genre:{}", target_.genre));
        socket.writeLine(std::format("icy-pub:{}", target_.publicListing ? 1 : 0));
        socket.writeLine(std::format("icy-br:{}", target_.bitrateKbps));
        socket.writeLine(std::format("icy-url:{}", target_.website));
        socket.writeLine("content-type:" + contentType);
        socket.writeLine("");

        const auto response = socket.readResponse(5000);
        if (response.find("OK") == std::string::npos) {
            error = "Shoutcast server rejected the source connection: " + response;
            return false;
        }
        return true;
    }

    // Icecast 2: HTTP PUT with basic authentication.
    const auto credentials = core::base64Encode(target_.username + ":" + password_);
    socket.writeLine(std::format("PUT {} HTTP/1.1", target_.mount));
    socket.writeLine(std::format("Host: {}:{}", target_.host, target_.port));
    socket.writeLine(std::format("Authorization: Basic {}", credentials));
    socket.writeLine("User-Agent: CarrierWave/1.0");
    socket.writeLine("Content-Type: " + contentType);
    socket.writeLine(std::format("Ice-Public: {}", target_.publicListing ? 1 : 0));
    socket.writeLine(std::format("Ice-Name: {}", target_.name));
    socket.writeLine(std::format("Ice-Genre: {}", target_.genre));
    socket.writeLine(std::format("Ice-URL: {}", target_.website));
    socket.writeLine(std::format("Ice-Bitrate: {}", target_.bitrateKbps));
    socket.writeLine("Ice-Audio-Info: channels=" + std::to_string(target_.channels) +
                     ";samplerate=" + std::to_string(target_.sampleRate) +
                     ";bitrate=" + std::to_string(target_.bitrateKbps));
    socket.writeLine("Expect: 100-continue");
    socket.writeLine("");

    const auto response = socket.readResponse(5000);
    if (response.find("100") == std::string::npos && response.find("200") == std::string::npos) {
        error = "Icecast rejected the source connection: " +
                response.substr(0, std::min<std::size_t>(response.size(), 120));
        return false;
    }
    return true;
}

void IcecastSourceClient::pushMetadata() {
    if (!metadataDirty_.exchange(false, std::memory_order_acq_rel)) return;

    std::string title;
    { std::lock_guard lock(metaMutex_); title = pendingMetadata_; }

    // Metadata goes over a separate short-lived admin request so it can never
    // interrupt the audio connection.
    TcpSocket admin;
    if (!admin.connect(target_.host, target_.port, 3000)) return;

    std::string escaped;
    for (char c : title) {
        if (std::isalnum(static_cast<unsigned char>(c))) escaped.push_back(c);
        else escaped += std::format("%{:02X}", static_cast<unsigned char>(c));
    }

    const auto credentials = core::base64Encode(target_.username + ":" + password_);
    admin.writeLine(std::format("GET /admin/metadata?mount={}&mode=updinfo&song={} HTTP/1.0",
                                target_.mount, escaped));
    admin.writeLine(std::format("Host: {}:{}", target_.host, target_.port));
    admin.writeLine(std::format("Authorization: Basic {}", credentials));
    admin.writeLine("User-Agent: CarrierWave/1.0");
    admin.writeLine("");
    (void)admin.readResponse(2000);
}

void IcecastSourceClient::run() {
    std::string error;
    encoder_ = makeEncoder(target_.codec, error);
    if (!encoder_) {
        CW_LOG_ERROR("stream", "target {}: {}", target_.name, error);
        { std::lock_guard lock(detailMutex_); detail_ = error; }
        state_.store(StreamState::Failed);
        return;
    }

    EncoderSettings settings;
    settings.codec       = target_.codec;
    settings.bitrateKbps = target_.bitrateKbps;
    settings.sampleRate  = target_.sampleRate;
    settings.channels    = target_.channels;
    if (!encoder_->open(settings, error)) {
        CW_LOG_ERROR("stream", "target {}: encoder open failed: {}", target_.name, error);
        { std::lock_guard lock(detailMutex_); detail_ = error; }
        state_.store(StreamState::Failed);
        return;
    }

    int backoffMs = target_.reconnectMs > 0 ? target_.reconnectMs : 5000;

    while (running_.load(std::memory_order_acquire)) {
        TcpSocket socket;
        state_.store(StreamState::Connecting);

        if (!connectAndHandshake(socket, error)) {
            { std::lock_guard lock(detailMutex_); detail_ = error; }
            CW_LOG_WARN("stream", "target {} connect failed: {} (retry in {} ms)",
                        target_.name, error, backoffMs);
            state_.store(StreamState::Reconnecting);
            reconnects_.fetch_add(1, std::memory_order_relaxed);

            for (int waited = 0; waited < backoffMs && running_.load(); waited += 100)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));

            backoffMs = std::min(backoffMs * 2, 60000);   // exponential backoff, capped
            continue;
        }

        CW_LOG_INFO("stream", "target {} connected to {}:{}{}", target_.name, target_.host,
                    target_.port, target_.mount);
        state_.store(StreamState::Connected);
        backoffMs = target_.reconnectMs > 0 ? target_.reconnectMs : 5000;
        { std::lock_guard lock(detailMutex_); detail_ = "connected"; }

        const auto blockFrames = encoder_->preferredBlockFrames();
        const std::size_t samplesPerBlock =
            static_cast<std::size_t>(blockFrames) * static_cast<std::size_t>(target_.channels);
        std::vector<float>        interleaved(samplesPerBlock);
        std::vector<std::uint8_t> encoded;
        dsp::AudioBuffer          planar(static_cast<core::ChannelIndex>(target_.channels), blockFrames);

        while (running_.load(std::memory_order_acquire) && socket.connected()) {
            if (!ring_ || ring_->sizeApprox() < samplesPerBlock) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                pushMetadata();
                continue;
            }

            ring_->read(interleaved.data(), samplesPerBlock);
            for (core::FrameCount i = 0; i < blockFrames; ++i)
                for (int c = 0; c < target_.channels; ++c)
                    planar.channel(static_cast<core::ChannelIndex>(c))[i] =
                        interleaved[static_cast<std::size_t>(i) * target_.channels + c];

            encoded.clear();
            auto view = planar.view();
            if (!encoder_->encode(view, encoded)) {
                { std::lock_guard lock(detailMutex_); detail_ = "encoder failure"; }
                break;
            }
            if (encoded.empty()) continue;

            if (socket.writeAll(encoded.data(), encoded.size()) < 0) {
                { std::lock_guard lock(detailMutex_); detail_ = "connection lost"; }
                CW_LOG_WARN("stream", "target {} lost its connection", target_.name);
                break;
            }
            bytesSent_.fetch_add(encoded.size(), std::memory_order_relaxed);
            blocksSent_.fetch_add(1, std::memory_order_relaxed);
            pushMetadata();
        }

        socket.close();
        if (running_.load()) state_.store(StreamState::Reconnecting);
    }

    std::vector<std::uint8_t> tail;
    encoder_->flush(tail);
    encoder_->close();
    state_.store(StreamState::Stopped);
}

StreamStatistics IcecastSourceClient::statistics() const {
    StreamStatistics stats;
    stats.state      = state_.load(std::memory_order_acquire);
    stats.bytesSent  = bytesSent_.load(std::memory_order_relaxed);
    stats.blocksSent = blocksSent_.load(std::memory_order_relaxed);
    stats.dropped    = dropped_.load(std::memory_order_relaxed);
    stats.reconnects = reconnects_.load(std::memory_order_relaxed);
    if (ring_ && ring_->capacity() > 0)
        stats.bufferFillPercent =
            100.0 * static_cast<double>(ring_->sizeApprox()) / static_cast<double>(ring_->capacity());
    { std::lock_guard lock(detailMutex_); stats.detail = detail_; }
    return stats;
}

// ---------------------------------------------------------------- StreamManager

StreamManager::~StreamManager() { stopAll(); }

void StreamManager::prepare(const core::AudioFormat& format) { format_ = format; }

void StreamManager::addTarget(const db::StreamTarget& target, const std::string& password) {
    std::lock_guard lock(mutex_);
    clients_.emplace_back(target.id,
                          std::make_unique<IcecastSourceClient>(target, password));
}

void StreamManager::removeTarget(db::EntityId targetId) {
    std::lock_guard lock(mutex_);
    std::erase_if(clients_, [targetId](const auto& entry) {
        if (entry.first != targetId) return false;
        entry.second->stop();
        return true;
    });
}

void StreamManager::startAll() {
    std::lock_guard lock(mutex_);
    for (auto& [id, client] : clients_) client->start(format_);
}

void StreamManager::stopAll() {
    std::lock_guard lock(mutex_);
    for (auto& [id, client] : clients_) client->stop();
}

void StreamManager::submit(const dsp::AudioBufferView& buffer) noexcept {
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) return;   // never block the audio thread on bookkeeping
    for (auto& [id, client] : clients_) client->submit(buffer);
}

void StreamManager::setMetadata(const std::string& title, const std::string& artist) {
    std::lock_guard lock(mutex_);
    for (auto& [id, client] : clients_) client->setMetadata(title, artist);
}

std::vector<std::pair<db::EntityId, StreamStatistics>> StreamManager::statistics() const {
    std::lock_guard lock(mutex_);
    std::vector<std::pair<db::EntityId, StreamStatistics>> out;
    out.reserve(clients_.size());
    for (const auto& [id, client] : clients_) out.emplace_back(id, client->statistics());
    return out;
}

std::size_t StreamManager::targetCount() const {
    std::lock_guard lock(mutex_);
    return clients_.size();
}

} // namespace cw::stream
