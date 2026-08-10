#include "cw/db/CredentialStore.hpp"

#include "cw/core/Aead.hpp"
#include "cw/core/Crypto.hpp"
#include "cw/core/Logger.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace cw::db {
namespace {

constexpr const char* kSaltKey  = "__master_salt";
constexpr const char* kCheckKey = "__passphrase_check";
constexpr const char* kCheckValue = "carrierwave-credential-store-v1";

} // namespace

CredentialStore::CredentialStore(Database& db, std::string_view passphrase) : db_(db) {
    ensureSalt();
    key_ = core::deriveKey(passphrase, salt_);

    // Establish the check value on first use so later start-ups can verify.
    if (!contains(kCheckKey)) store(kCheckKey, kCheckValue);
}

void CredentialStore::ensureSalt() {
    auto stmt = db_.prepare("SELECT nonce FROM secure_setting WHERE key=?");
    stmt.bind(1, kSaltKey);
    if (stmt.step()) {
        const auto hex = stmt.columnText(0);
        salt_ = core::fromHex(hex);
        if (salt_.size() == 16) return;
    }

    salt_ = core::randomBytes(16);
    auto insert = db_.prepare(
        "INSERT INTO secure_setting (key,nonce,ciphertext,tag) VALUES (?,?,'','') "
        "ON CONFLICT(key) DO UPDATE SET nonce=excluded.nonce");
    insert.bind(1, kSaltKey).bind(2, core::toHex(salt_));
    insert.execute();
}

void CredentialStore::store(const std::string& key, std::string_view secret) {
    const auto box = core::aesGcmSeal(key_, secret, key);

    auto stmt = db_.prepare(
        "INSERT INTO secure_setting (key,nonce,ciphertext,tag,updated_utc) "
        "VALUES (?,?,?,?,datetime('now')) "
        "ON CONFLICT(key) DO UPDATE SET nonce=excluded.nonce, "
        "ciphertext=excluded.ciphertext, tag=excluded.tag, updated_utc=excluded.updated_utc");
    stmt.bind(1, key)
        .bind(2, core::toHex(box.nonce))
        .bind(3, core::toHex(box.ciphertext))
        .bind(4, core::toHex(box.tag));
    stmt.execute();
}

std::optional<std::string> CredentialStore::retrieve(const std::string& key) {
    auto stmt = db_.prepare("SELECT nonce,ciphertext,tag FROM secure_setting WHERE key=?");
    stmt.bind(1, key);
    if (!stmt.step()) return std::nullopt;

    core::SealedBox box;
    box.nonce      = core::fromHex(stmt.columnText(0));
    box.ciphertext = core::fromHex(stmt.columnText(1));
    box.tag        = core::fromHex(stmt.columnText(2));

    auto plaintext = core::aesGcmOpen(key_, box, key);
    if (!plaintext) {
        // Fail loudly. A silent empty string here would surface much later as a
        // stream that will not authenticate, with no indication why.
        CW_LOG_CRIT("credentials", "secret '{}' failed authentication - wrong passphrase "
                                   "or the record has been tampered with", key);
        throw DatabaseError("credential '" + key + "' failed authentication", 0);
    }
    return plaintext;
}

void CredentialStore::remove(const std::string& key) {
    auto stmt = db_.prepare("DELETE FROM secure_setting WHERE key=?");
    stmt.bind(1, key);
    stmt.execute();
}

bool CredentialStore::contains(const std::string& key) {
    auto stmt = db_.prepare("SELECT 1 FROM secure_setting WHERE key=?");
    stmt.bind(1, key);
    return stmt.step();
}

std::vector<std::string> CredentialStore::keys() {
    auto stmt = db_.prepare("SELECT key FROM secure_setting WHERE key NOT LIKE '\\_\\_%' "
                            "ESCAPE '\\' ORDER BY key");
    std::vector<std::string> out;
    while (stmt.step()) out.push_back(stmt.columnText(0));
    return out;
}

bool CredentialStore::verifyPassphrase() {
    try {
        const auto value = retrieve(kCheckKey);
        return value && *value == kCheckValue;
    } catch (const DatabaseError&) {
        return false;
    }
}

void CredentialStore::rotatePassphrase(std::string_view newPassphrase) {
    // Decrypt everything under the old key first: if any secret fails, the
    // rotation is abandoned before a single record has been rewritten.
    std::vector<std::pair<std::string, std::string>> secrets;
    for (const auto& key : keys()) {
        if (const auto value = retrieve(key)) secrets.emplace_back(key, *value);
    }
    const auto checkValue = retrieve(kCheckKey);
    if (!checkValue) throw DatabaseError("credential store is not initialised", 0);

    const auto newSalt = core::randomBytes(16);
    const auto newKey  = core::deriveKey(newPassphrase, newSalt);

    db_.transaction([&] {
        salt_ = newSalt;
        key_  = newKey;

        auto saltStmt = db_.prepare("UPDATE secure_setting SET nonce=? WHERE key=?");
        saltStmt.bind(1, core::toHex(salt_)).bind(2, kSaltKey);
        saltStmt.execute();

        store(kCheckKey, kCheckValue);
        for (const auto& [key, value] : secrets) store(key, value);
    });

    CW_LOG_INFO("credentials", "rotated master passphrase, {} secrets re-encrypted",
                secrets.size());
}

std::optional<std::string> CredentialStore::passphraseFromEnvironment() {
    if (const char* direct = std::getenv("CW_MASTER_PASSPHRASE"); direct != nullptr && *direct != 0)
        return std::string(direct);

    if (const char* file = std::getenv("CW_MASTER_PASSPHRASE_FILE"); file != nullptr && *file != 0) {
        std::ifstream stream(file);
        if (!stream) {
            CW_LOG_ERROR("credentials", "cannot read passphrase file {}", file);
            return std::nullopt;
        }
        std::string line;
        std::getline(stream, line);
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (!line.empty()) return line;
    }
    return std::nullopt;
}

} // namespace cw::db
