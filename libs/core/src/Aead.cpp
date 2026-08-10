#include "cw/core/Aead.hpp"

#include "cw/core/Crypto.hpp"

#include <algorithm>
#include <cstring>

namespace cw::core {
namespace {

// ---------------------------------------------------------------- AES tables

constexpr std::uint8_t kSbox[256] = {
0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16 };

constexpr std::uint8_t kRcon[11] = {
    0x00,0x01,0x02,0x04,0x08,0x10,0x20,0x40,0x80,0x1b,0x36 };

constexpr std::uint8_t xtime(std::uint8_t x) {
    return static_cast<std::uint8_t>((x << 1) ^ ((x & 0x80) != 0 ? 0x1b : 0x00));
}

std::uint8_t multiply(std::uint8_t a, std::uint8_t b) {
    std::uint8_t result = 0;
    while (b != 0) {
        if ((b & 1) != 0) result ^= a;
        a = xtime(a);
        b >>= 1;
    }
    return result;
}

} // namespace

Aes256::Aes256(const std::vector<std::uint8_t>& key) {
    // AES-256: Nk = 8, Nr = 14, so 15 round keys of 16 bytes each.
    constexpr int kNk = 8;
    constexpr int kNr = 14;

    std::vector<std::uint8_t> material = key;
    material.resize(kKeySize, 0);
    std::copy(material.begin(), material.end(), roundKeys_.begin());

    for (int i = kNk; i < 4 * (kNr + 1); ++i) {
        std::uint8_t temp[4];
        std::memcpy(temp, &roundKeys_[static_cast<std::size_t>(i - 1) * 4], 4);

        if (i % kNk == 0) {
            const std::uint8_t rotated = temp[0];
            temp[0] = static_cast<std::uint8_t>(kSbox[temp[1]] ^ kRcon[i / kNk]);
            temp[1] = kSbox[temp[2]];
            temp[2] = kSbox[temp[3]];
            temp[3] = kSbox[rotated];
        } else if (i % kNk == 4) {
            for (auto& byte : temp) byte = kSbox[byte];
        }

        for (int j = 0; j < 4; ++j)
            roundKeys_[static_cast<std::size_t>(i) * 4 + static_cast<std::size_t>(j)] =
                static_cast<std::uint8_t>(
                    roundKeys_[static_cast<std::size_t>(i - kNk) * 4 + static_cast<std::size_t>(j)]
                    ^ temp[j]);
    }
}

void Aes256::encryptBlock(const std::uint8_t in[kBlockSize], std::uint8_t out[kBlockSize]) const {
    constexpr int kNr = 14;
    std::uint8_t state[16];
    std::memcpy(state, in, 16);

    auto addRoundKey = [&](int round) {
        for (int i = 0; i < 16; ++i)
            state[i] ^= roundKeys_[static_cast<std::size_t>(round) * 16 + static_cast<std::size_t>(i)];
    };

    addRoundKey(0);

    for (int round = 1; round <= kNr; ++round) {
        for (auto& byte : state) byte = kSbox[byte];

        // ShiftRows, on the column-major AES state.
        std::uint8_t shifted[16];
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                shifted[static_cast<std::size_t>(c) * 4 + static_cast<std::size_t>(r)] =
                    state[static_cast<std::size_t>((c + r) % 4) * 4 + static_cast<std::size_t>(r)];
        std::memcpy(state, shifted, 16);

        if (round != kNr) {
            for (int c = 0; c < 4; ++c) {
                std::uint8_t* column = state + c * 4;
                const std::uint8_t a0 = column[0], a1 = column[1], a2 = column[2], a3 = column[3];
                column[0] = static_cast<std::uint8_t>(multiply(a0, 2) ^ multiply(a1, 3) ^ a2 ^ a3);
                column[1] = static_cast<std::uint8_t>(a0 ^ multiply(a1, 2) ^ multiply(a2, 3) ^ a3);
                column[2] = static_cast<std::uint8_t>(a0 ^ a1 ^ multiply(a2, 2) ^ multiply(a3, 3));
                column[3] = static_cast<std::uint8_t>(multiply(a0, 3) ^ a1 ^ a2 ^ multiply(a3, 2));
            }
        }
        addRoundKey(round);
    }
    std::memcpy(out, state, 16);
}

namespace {

using Block = std::array<std::uint8_t, 16>;

/// Multiplication in GF(2^128) as defined by GCM.
Block ghashMultiply(const Block& x, const Block& y) {
    Block z{};
    Block v = y;

    for (int i = 0; i < 128; ++i) {
        const int byteIndex = i / 8;
        const int bitIndex  = 7 - (i % 8);
        if (((x[static_cast<std::size_t>(byteIndex)] >> bitIndex) & 1) != 0)
            for (std::size_t j = 0; j < 16; ++j) z[j] ^= v[j];

        const bool lsb = (v[15] & 1) != 0;
        for (int j = 15; j > 0; --j)
            v[static_cast<std::size_t>(j)] = static_cast<std::uint8_t>(
                (v[static_cast<std::size_t>(j)] >> 1) |
                ((v[static_cast<std::size_t>(j - 1)] & 1) << 7));
        v[0] = static_cast<std::uint8_t>(v[0] >> 1);
        if (lsb) v[0] ^= 0xe1;
    }
    return z;
}

void ghashUpdate(Block& accumulator, const Block& hashKey,
                 const std::uint8_t* data, std::size_t length) {
    for (std::size_t offset = 0; offset < length; offset += 16) {
        Block block{};
        const auto take = std::min<std::size_t>(16, length - offset);
        std::memcpy(block.data(), data + offset, take);
        for (std::size_t i = 0; i < 16; ++i) accumulator[i] ^= block[i];
        accumulator = ghashMultiply(accumulator, hashKey);
    }
}

void incrementCounter(Block& counter) {
    for (int i = 15; i >= 12; --i)
        if (++counter[static_cast<std::size_t>(i)] != 0) break;
}

/// Derives the GCM hash subkey and the initial counter block for a nonce.
void gcmSetup(const Aes256& cipher, const std::vector<std::uint8_t>& nonce,
              Block& hashKey, Block& counter) {
    const Block zero{};
    cipher.encryptBlock(zero.data(), hashKey.data());

    counter = Block{};
    if (nonce.size() == 12) {
        // 96-bit nonces use the counter block directly, which is the
        // recommended and by far the most common case.
        std::memcpy(counter.data(), nonce.data(), 12);
        counter[15] = 1;
    } else {
        Block lengths{};
        const std::uint64_t bits = static_cast<std::uint64_t>(nonce.size()) * 8;
        for (int i = 0; i < 8; ++i)
            lengths[15 - static_cast<std::size_t>(i)] =
                static_cast<std::uint8_t>((bits >> (8 * i)) & 0xff);
        ghashUpdate(counter, hashKey, nonce.data(), nonce.size());
        for (std::size_t i = 0; i < 16; ++i) counter[i] ^= lengths[i];
        counter = ghashMultiply(counter, hashKey);
    }
}

/// GCM is a stream cipher: the same routine both encrypts and decrypts.
std::vector<std::uint8_t> gcmCrypt(const Aes256& cipher, Block counter,
                                   const std::uint8_t* input, std::size_t length) {
    std::vector<std::uint8_t> output(length);
    Block keystream{};
    for (std::size_t offset = 0; offset < length; offset += 16) {
        incrementCounter(counter);
        cipher.encryptBlock(counter.data(), keystream.data());
        const auto take = std::min<std::size_t>(16, length - offset);
        for (std::size_t i = 0; i < take; ++i)
            output[offset + i] = static_cast<std::uint8_t>(input[offset + i] ^ keystream[i]);
    }
    return output;
}

/// Computes the authentication tag over the associated data and the ciphertext.
/// The tag is always taken over the ciphertext, in both directions.
std::vector<std::uint8_t> gcmTag(const Aes256& cipher, const Block& hashKey,
                                 const Block& firstCounter,
                                 const std::uint8_t* ciphertext, std::size_t ciphertextLength,
                                 const std::uint8_t* aad, std::size_t aadLength) {
    Block authentication{};
    if (aadLength > 0)          ghashUpdate(authentication, hashKey, aad, aadLength);
    if (ciphertextLength > 0)   ghashUpdate(authentication, hashKey, ciphertext, ciphertextLength);

    Block lengths{};
    const std::uint64_t aadBits  = static_cast<std::uint64_t>(aadLength) * 8;
    const std::uint64_t textBits = static_cast<std::uint64_t>(ciphertextLength) * 8;
    for (int i = 0; i < 8; ++i) {
        lengths[7 - static_cast<std::size_t>(i)]  =
            static_cast<std::uint8_t>((aadBits >> (8 * i)) & 0xff);
        lengths[15 - static_cast<std::size_t>(i)] =
            static_cast<std::uint8_t>((textBits >> (8 * i)) & 0xff);
    }
    for (std::size_t i = 0; i < 16; ++i) authentication[i] ^= lengths[i];
    authentication = ghashMultiply(authentication, hashKey);

    Block mask{};
    cipher.encryptBlock(firstCounter.data(), mask.data());
    for (std::size_t i = 0; i < 16; ++i) authentication[i] ^= mask[i];

    return std::vector<std::uint8_t>(authentication.begin(), authentication.end());
}

} // namespace

SealedBox aesGcmSealWithNonce(const std::vector<std::uint8_t>& key,
                              const std::vector<std::uint8_t>& nonce,
                              const std::vector<std::uint8_t>& plaintext,
                              const std::vector<std::uint8_t>& associatedData) {
    const Aes256 cipher(key);

    Block hashKey{}, counter{};
    gcmSetup(cipher, nonce, hashKey, counter);
    const Block firstCounter = counter;

    SealedBox box;
    box.nonce      = nonce;
    box.ciphertext = gcmCrypt(cipher, counter, plaintext.data(), plaintext.size());
    box.tag        = gcmTag(cipher, hashKey, firstCounter,
                            box.ciphertext.data(), box.ciphertext.size(),
                            associatedData.data(), associatedData.size());
    return box;
}

SealedBox aesGcmSeal(const std::vector<std::uint8_t>& key, std::string_view plaintext,
                     std::string_view associatedData) {
    const std::vector<std::uint8_t> text(plaintext.begin(), plaintext.end());
    const std::vector<std::uint8_t> aad(associatedData.begin(), associatedData.end());
    return aesGcmSealWithNonce(key, randomBytes(12), text, aad);
}

std::optional<std::string> aesGcmOpen(const std::vector<std::uint8_t>& key, const SealedBox& box,
                                      std::string_view associatedData) {
    if (box.tag.size() != 16 || box.nonce.empty()) return std::nullopt;

    const Aes256 cipher(key);
    const std::vector<std::uint8_t> aad(associatedData.begin(), associatedData.end());

    Block hashKey{}, counter{};
    gcmSetup(cipher, box.nonce, hashKey, counter);
    const Block firstCounter = counter;

    // Verify before decrypting. A failed tag means the ciphertext was corrupted
    // or tampered with, and the caller must never see the raw bytes.
    const auto expected = gcmTag(cipher, hashKey, firstCounter,
                                 box.ciphertext.data(), box.ciphertext.size(),
                                 aad.data(), aad.size());
    if (!constantTimeEquals(expected, box.tag)) return std::nullopt;

    const auto plaintext = gcmCrypt(cipher, counter, box.ciphertext.data(), box.ciphertext.size());
    return std::string(plaintext.begin(), plaintext.end());
}

std::vector<std::uint8_t> deriveKey(std::string_view passphrase,
                                    const std::vector<std::uint8_t>& salt, int iterations) {
    return pbkdf2Sha256(passphrase, salt, iterations, Aes256::kKeySize);
}

} // namespace cw::core
