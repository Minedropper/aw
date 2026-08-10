// CarrierWave Core - AES-256-GCM authenticated encryption
//
// Stream credentials, API tokens and any other secret a station stores must be
// encrypted at rest, and that must work in every build configuration - including
// builds without OpenSSL. An optional dependency is not an acceptable place for
// the code that protects a broadcaster's stream passwords, so AES-GCM lives
// here alongside PBKDF2.
//
// Verified against the NIST SP 800-38D test vectors in tests/test_system.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cw::core {

/// AES-256 block cipher. Encryption direction only - GCM never decrypts blocks.
class Aes256 {
public:
    static constexpr std::size_t kBlockSize = 16;
    static constexpr std::size_t kKeySize   = 32;

    explicit Aes256(const std::vector<std::uint8_t>& key);

    void encryptBlock(const std::uint8_t in[kBlockSize], std::uint8_t out[kBlockSize]) const;

private:
    std::array<std::uint8_t, 240> roundKeys_{};   // 15 round keys x 16 bytes
};

/// Result of an AEAD encryption: nonce, ciphertext and authentication tag.
struct SealedBox {
    std::vector<std::uint8_t> nonce;        ///< 12 bytes, unique per encryption
    std::vector<std::uint8_t> ciphertext;
    std::vector<std::uint8_t> tag;          ///< 16 bytes
};

/// Encrypts `plaintext` under `key` with a freshly generated random nonce.
/// `associatedData` is authenticated but not encrypted - pass the setting key so
/// a ciphertext cannot be moved from one setting to another.
[[nodiscard]] SealedBox aesGcmSeal(const std::vector<std::uint8_t>& key,
                                   std::string_view plaintext,
                                   std::string_view associatedData = {});

/// Encrypts with a caller-supplied nonce. Only for reproducing test vectors:
/// reusing a nonce with the same key destroys the security of GCM entirely.
[[nodiscard]] SealedBox aesGcmSealWithNonce(const std::vector<std::uint8_t>& key,
                                            const std::vector<std::uint8_t>& nonce,
                                            const std::vector<std::uint8_t>& plaintext,
                                            const std::vector<std::uint8_t>& associatedData);

/// Decrypts and verifies. Returns nullopt when the tag does not match, which
/// means the ciphertext was corrupted or tampered with - callers must treat that
/// as a hard failure and never fall back to using the raw bytes.
[[nodiscard]] std::optional<std::string> aesGcmOpen(const std::vector<std::uint8_t>& key,
                                                    const SealedBox& box,
                                                    std::string_view associatedData = {});

/// Derives a 256-bit data key from a passphrase and salt via PBKDF2-HMAC-SHA256.
[[nodiscard]] std::vector<std::uint8_t> deriveKey(std::string_view passphrase,
                                                  const std::vector<std::uint8_t>& salt,
                                                  int iterations = 210000);

} // namespace cw::core
