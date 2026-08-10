// CarrierWave Core - hashing primitives for credentials and fingerprints
//
// Implemented in-tree so that user authentication works identically on every
// platform and in every build configuration, including builds without OpenSSL.
// When OpenSSL is present it is still used for TLS and for encrypting stored
// stream credentials; password verification stays here.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cw::core {

class Sha256 {
public:
    static constexpr std::size_t kDigestSize = 32;
    using Digest = std::array<std::uint8_t, kDigestSize>;

    Sha256() { reset(); }

    void reset();
    void update(const std::uint8_t* data, std::size_t length);
    void update(std::string_view text) {
        update(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    }
    [[nodiscard]] Digest finish();

    [[nodiscard]] static Digest hash(std::string_view text) {
        Sha256 h; h.update(text); return h.finish();
    }
    [[nodiscard]] static Digest hash(const std::vector<std::uint8_t>& data) {
        Sha256 h; h.update(data.data(), data.size()); return h.finish();
    }

private:
    void transform(const std::uint8_t* block);

    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> buffer_{};
    std::uint64_t                bitLength_{0};
    std::size_t                  bufferLength_{0};
};

/// HMAC-SHA256 (RFC 2104).
[[nodiscard]] Sha256::Digest hmacSha256(const std::vector<std::uint8_t>& key,
                                        const std::vector<std::uint8_t>& message);

/// PBKDF2-HMAC-SHA256 (RFC 8018). Default cost follows current OWASP guidance.
[[nodiscard]] std::vector<std::uint8_t> pbkdf2Sha256(std::string_view password,
                                                     const std::vector<std::uint8_t>& salt,
                                                     int iterations = 210000,
                                                     std::size_t outputBytes = 32);

[[nodiscard]] std::string toHex(const std::uint8_t* data, std::size_t length);
[[nodiscard]] std::string toHex(const std::vector<std::uint8_t>& data);
[[nodiscard]] std::string toHex(const Sha256::Digest& digest);
[[nodiscard]] std::vector<std::uint8_t> fromHex(std::string_view hex);

[[nodiscard]] std::string base64Encode(const std::uint8_t* data, std::size_t length);
[[nodiscard]] std::string base64Encode(std::string_view text);
[[nodiscard]] std::vector<std::uint8_t> base64Decode(std::string_view text);

/// Cryptographically seeded random bytes.
[[nodiscard]] std::vector<std::uint8_t> randomBytes(std::size_t count);

/// Constant-time comparison, so password checks do not leak timing information.
[[nodiscard]] bool constantTimeEquals(const std::vector<std::uint8_t>& a,
                                      const std::vector<std::uint8_t>& b);

} // namespace cw::core
