#include "cw/core/Crypto.hpp"

#include <algorithm>
#include <cstring>
#include <random>

namespace cw::core {
namespace {

constexpr std::array<std::uint32_t, 64> kRoundConstants = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};

constexpr std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

} // namespace

void Sha256::reset() {
    state_ = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
               0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };
    bitLength_    = 0;
    bufferLength_ = 0;
}

void Sha256::transform(const std::uint8_t* block) {
    std::array<std::uint32_t, 64> w{};
    for (int i = 0; i < 16; ++i)
        w[static_cast<std::size_t>(i)] =
            (static_cast<std::uint32_t>(block[i * 4]) << 24) |
            (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
            (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
            (static_cast<std::uint32_t>(block[i * 4 + 3]));

    for (std::size_t i = 16; i < 64; ++i) {
        const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
    std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];

    for (std::size_t i = 0; i < 64; ++i) {
        const std::uint32_t s1    = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        const std::uint32_t ch    = (e & f) ^ (~e & g);
        const std::uint32_t temp1 = h + s1 + ch + kRoundConstants[i] + w[i];
        const std::uint32_t s0    = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        const std::uint32_t maj   = (a & b) ^ (a & c) ^ (b & c);
        const std::uint32_t temp2 = s0 + maj;

        h = g; g = f; f = e; e = d + temp1;
        d = c; c = b; b = a; a = temp1 + temp2;
    }

    state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
    state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
}

void Sha256::update(const std::uint8_t* data, std::size_t length) {
    bitLength_ += static_cast<std::uint64_t>(length) * 8;
    while (length > 0) {
        const std::size_t take = std::min(length, buffer_.size() - bufferLength_);
        std::memcpy(buffer_.data() + bufferLength_, data, take);
        bufferLength_ += take;
        data          += take;
        length        -= take;
        if (bufferLength_ == buffer_.size()) {
            transform(buffer_.data());
            bufferLength_ = 0;
        }
    }
}

Sha256::Digest Sha256::finish() {
    buffer_[bufferLength_++] = 0x80;
    if (bufferLength_ > 56) {
        std::fill(buffer_.begin() + static_cast<std::ptrdiff_t>(bufferLength_), buffer_.end(), 0);
        transform(buffer_.data());
        bufferLength_ = 0;
    }
    std::fill(buffer_.begin() + static_cast<std::ptrdiff_t>(bufferLength_), buffer_.end(), 0);
    for (int i = 0; i < 8; ++i)
        buffer_[63 - static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>((bitLength_ >> (8 * i)) & 0xff);
    transform(buffer_.data());

    Digest digest{};
    for (std::size_t i = 0; i < 8; ++i) {
        digest[i * 4]     = static_cast<std::uint8_t>((state_[i] >> 24) & 0xff);
        digest[i * 4 + 1] = static_cast<std::uint8_t>((state_[i] >> 16) & 0xff);
        digest[i * 4 + 2] = static_cast<std::uint8_t>((state_[i] >> 8) & 0xff);
        digest[i * 4 + 3] = static_cast<std::uint8_t>(state_[i] & 0xff);
    }
    reset();
    return digest;
}

Sha256::Digest hmacSha256(const std::vector<std::uint8_t>& key,
                          const std::vector<std::uint8_t>& message) {
    constexpr std::size_t kBlockSize = 64;
    std::vector<std::uint8_t> normalisedKey = key;
    if (normalisedKey.size() > kBlockSize) {
        const auto digest = Sha256::hash(normalisedKey);
        normalisedKey.assign(digest.begin(), digest.end());
    }
    normalisedKey.resize(kBlockSize, 0);

    std::vector<std::uint8_t> inner(kBlockSize), outer(kBlockSize);
    for (std::size_t i = 0; i < kBlockSize; ++i) {
        inner[i] = static_cast<std::uint8_t>(normalisedKey[i] ^ 0x36);
        outer[i] = static_cast<std::uint8_t>(normalisedKey[i] ^ 0x5c);
    }

    Sha256 innerHash;
    innerHash.update(inner.data(), inner.size());
    innerHash.update(message.data(), message.size());
    const auto innerDigest = innerHash.finish();

    Sha256 outerHash;
    outerHash.update(outer.data(), outer.size());
    outerHash.update(innerDigest.data(), innerDigest.size());
    return outerHash.finish();
}

std::vector<std::uint8_t> pbkdf2Sha256(std::string_view password,
                                       const std::vector<std::uint8_t>& salt,
                                       int iterations, std::size_t outputBytes) {
    const std::vector<std::uint8_t> key(password.begin(), password.end());
    std::vector<std::uint8_t> output;
    output.reserve(outputBytes);

    std::uint32_t blockIndex = 1;
    while (output.size() < outputBytes) {
        std::vector<std::uint8_t> message = salt;
        message.push_back(static_cast<std::uint8_t>((blockIndex >> 24) & 0xff));
        message.push_back(static_cast<std::uint8_t>((blockIndex >> 16) & 0xff));
        message.push_back(static_cast<std::uint8_t>((blockIndex >> 8) & 0xff));
        message.push_back(static_cast<std::uint8_t>(blockIndex & 0xff));

        auto u = hmacSha256(key, message);
        auto accumulator = u;
        for (int i = 1; i < iterations; ++i) {
            u = hmacSha256(key, std::vector<std::uint8_t>(u.begin(), u.end()));
            for (std::size_t j = 0; j < accumulator.size(); ++j) accumulator[j] ^= u[j];
        }
        const auto take = std::min(accumulator.size(), outputBytes - output.size());
        output.insert(output.end(), accumulator.begin(),
                      accumulator.begin() + static_cast<std::ptrdiff_t>(take));
        ++blockIndex;
    }
    return output;
}

std::string toHex(const std::uint8_t* data, std::size_t length) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.resize(length * 2);
    for (std::size_t i = 0; i < length; ++i) {
        out[i * 2]     = kDigits[(data[i] >> 4) & 0x0f];
        out[i * 2 + 1] = kDigits[data[i] & 0x0f];
    }
    return out;
}

std::string toHex(const std::vector<std::uint8_t>& data) { return toHex(data.data(), data.size()); }
std::string toHex(const Sha256::Digest& digest) { return toHex(digest.data(), digest.size()); }

std::vector<std::uint8_t> fromHex(std::string_view hex) {
    auto value = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::vector<std::uint8_t> out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = value(hex[i]), lo = value(hex[i + 1]);
        if (hi < 0 || lo < 0) break;
        out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    }
    return out;
}

std::string base64Encode(const std::uint8_t* data, std::size_t length) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((length + 2) / 3) * 4);
    for (std::size_t i = 0; i < length; i += 3) {
        const std::uint32_t a = data[i];
        const std::uint32_t b = i + 1 < length ? data[i + 1] : 0;
        const std::uint32_t c = i + 2 < length ? data[i + 2] : 0;
        const std::uint32_t triple = (a << 16) | (b << 8) | c;
        out.push_back(kAlphabet[(triple >> 18) & 0x3f]);
        out.push_back(kAlphabet[(triple >> 12) & 0x3f]);
        out.push_back(i + 1 < length ? kAlphabet[(triple >> 6) & 0x3f] : '=');
        out.push_back(i + 2 < length ? kAlphabet[triple & 0x3f] : '=');
    }
    return out;
}

std::string base64Encode(std::string_view text) {
    return base64Encode(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
}

std::vector<std::uint8_t> base64Decode(std::string_view text) {
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<std::uint8_t> out;
    std::uint32_t buffer = 0;
    int bits = 0;
    for (char c : text) {
        const int v = value(c);
        if (v < 0) continue;
        buffer = (buffer << 6) | static_cast<std::uint32_t>(v);
        bits  += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xff));
        }
    }
    return out;
}

std::vector<std::uint8_t> randomBytes(std::size_t count) {
    std::random_device device;
    std::vector<std::uint8_t> out(count);
    for (auto& byte : out) byte = static_cast<std::uint8_t>(device() & 0xff);
    return out;
}

bool constantTimeEquals(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) {
    if (a.size() != b.size()) return false;
    std::uint8_t difference = 0;
    for (std::size_t i = 0; i < a.size(); ++i) difference |= static_cast<std::uint8_t>(a[i] ^ b[i]);
    return difference == 0;
}

} // namespace cw::core
