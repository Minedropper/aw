// CarrierWave Database - encrypted credential store
#pragma once

#include "cw/db/Database.hpp"

#include <optional>
#include <string>
#include <vector>

namespace cw::db {

/// Stores stream passwords, API tokens and other secrets encrypted at rest.
///
/// The master key is derived from a passphrase with PBKDF2 and never written to
/// disk; only the salt is stored. Each secret is sealed with AES-256-GCM under
/// its own random nonce, and the setting key is authenticated as associated
/// data so a ciphertext cannot be moved from one setting to another.
///
/// In an unattended deployment the passphrase comes from the environment
/// (CW_MASTER_PASSPHRASE) or from a file readable only by the service account.
/// That is a deliberate trade-off: a daemon that must come back on air after a
/// power cut without human intervention cannot demand an interactive password,
/// so the security boundary is filesystem permissions on that one file.
class CredentialStore {
public:
    CredentialStore(Database& db, std::string_view passphrase);

    /// Encrypts and stores a secret under `key`, replacing any previous value.
    void store(const std::string& key, std::string_view secret);

    /// Retrieves and decrypts. Returns nullopt when the key is absent; throws
    /// DatabaseError when the record exists but fails authentication, because
    /// that means tampering or the wrong passphrase and must never be silent.
    [[nodiscard]] std::optional<std::string> retrieve(const std::string& key);

    void remove(const std::string& key);
    [[nodiscard]] std::vector<std::string> keys();
    [[nodiscard]] bool contains(const std::string& key);

    /// Verifies the passphrase against the stored check value. Call once at
    /// start-up so a mistyped passphrase fails loudly instead of surfacing as a
    /// stream that will not connect.
    [[nodiscard]] bool verifyPassphrase();

    /// Re-encrypts every secret under a new passphrase.
    void rotatePassphrase(std::string_view newPassphrase);

    /// Reads the deployment passphrase from CW_MASTER_PASSPHRASE, or from the
    /// file named by CW_MASTER_PASSPHRASE_FILE. Returns nullopt when neither is
    /// set, which callers should treat as "credentials unavailable".
    [[nodiscard]] static std::optional<std::string> passphraseFromEnvironment();

private:
    void ensureSalt();

    Database&                 db_;
    std::vector<std::uint8_t> key_;
    std::vector<std::uint8_t> salt_;
};

} // namespace cw::db
