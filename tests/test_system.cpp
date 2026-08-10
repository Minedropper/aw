// CarrierWave - core, persistence, scheduling and end-to-end integration tests

#include "cw_test.hpp"

#include "cw/core/Application.hpp"
#include "cw/core/Crypto.hpp"
#include "cw/core/EventBus.hpp"
#include "cw/core/RingBuffer.hpp"
#include "cw/core/ServiceContainer.hpp"
#include "cw/core/Aead.hpp"
#include "cw/db/CredentialStore.hpp"
#include "cw/db/Repositories.hpp"
#include "cw/engine/Automation.hpp"
#include "cw/engine/PluginHost.hpp"
#include "cw/sched/Scheduler.hpp"

#include <atomic>
#include <cmath>
#include <filesystem>
#if defined(_WIN32)
#  include <process.h>
#  define cw_getpid _getpid
#else
#  include <unistd.h>
#  define cw_getpid getpid
#endif
#include <string>
#include <thread>
#include <vector>

#ifndef CW_PLUGIN_TEST_DIR
#  define CW_PLUGIN_TEST_DIR "plugins"
#endif

using namespace cw;

namespace {

std::filesystem::path scratchDirectory() {
    static const auto root = std::filesystem::temp_directory_path() /
        ("carrierwave-tests-" + std::to_string(cw_getpid()));
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    return root;
}

std::unique_ptr<db::Database> makeDatabase(const std::string& name) {
    const auto path = scratchDirectory() / (name + ".db");
    std::error_code ec;
    std::filesystem::remove(path, ec);
    auto database = std::make_unique<db::Database>(path);
    database->migrate();
    return database;
}

/// Writes a short test tone so the engine has something real to play.
std::filesystem::path writeTone(const std::string& name, double seconds, double frequency,
                                double levelDb = -18.0) {
    const auto path = scratchDirectory() / (name + ".wav");
    const auto frames = static_cast<core::FrameCount>(48000.0 * seconds);
    dsp::AudioBuffer buffer(2, frames);
    const double amplitude = core::dbToGain(levelDb);
    for (core::FrameCount i = 0; i < frames; ++i) {
        const auto value = static_cast<float>(
            amplitude * std::sin(2.0 * core::kPi * frequency * i / 48000.0));
        buffer.channel(0)[i] = value;
        buffer.channel(1)[i] = value;
    }
    engine::WavFileSource::write(path, buffer, 48000.0, 16);
    return path;
}

} // namespace

// ----------------------------------------------------------------------- core

CW_TEST(event_bus_delivers_to_subscribers) {
    struct Ping { int value; };
    core::EventBus bus;

    int received = 0;
    auto subscription = bus.subscribe<Ping>([&](const Ping& ping) { received += ping.value; });

    bus.publish(Ping{ 5 });
    bus.publish(Ping{ 7 });
    CW_CHECK_EQ(received, 12);

    subscription.reset();
    bus.publish(Ping{ 100 });
    CW_CHECK_EQ(received, 12);
}

CW_TEST(event_bus_defers_posted_events_until_pump) {
    struct Tick { int n; };
    core::EventBus bus;
    int seen = 0;
    auto subscription = bus.subscribe<Tick>([&](const Tick& t) { seen += t.n; });

    bus.post(Tick{ 3 });
    bus.post(Tick{ 4 });
    CW_CHECK_EQ(seen, 0);
    CW_CHECK_EQ(bus.pending(), static_cast<std::size_t>(2));

    CW_CHECK_EQ(bus.pump(), static_cast<std::size_t>(2));
    CW_CHECK_EQ(seen, 7);
}

CW_TEST(event_bus_is_thread_safe) {
    struct Load { int n; };
    core::EventBus bus;
    std::atomic<int> total{0};
    auto subscription = bus.subscribe<Load>([&](const Load& l) { total += l.n; });

    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&] { for (int i = 0; i < 250; ++i) bus.publish(Load{ 1 }); });
    for (auto& thread : threads) thread.join();

    CW_CHECK_EQ(total.load(), 1000);
}

CW_TEST(service_container_resolves_singletons_and_transients) {
    struct Counter { int id; };
    core::ServiceContainer container;

    container.addSingleton<Counter>(std::make_shared<Counter>(Counter{ 1 }));
    CW_CHECK_EQ(container.resolve<Counter>().get(), container.resolve<Counter>().get());

    struct Transient { int id; };
    int next = 0;
    container.addTransient<Transient>([&](core::ServiceContainer&) {
        return std::make_shared<Transient>(Transient{ ++next });
    });
    CW_CHECK_EQ(container.resolve<Transient>()->id, 1);
    CW_CHECK_EQ(container.resolve<Transient>()->id, 2);

    struct Missing {};
    CW_CHECK(container.tryResolve<Missing>() == nullptr);
}

CW_TEST(ring_buffer_is_lossless_across_threads) {
    core::RingBuffer<float> ring(4096);
    constexpr std::size_t kTotal = 200000;

    std::thread producer([&] {
        std::vector<float> chunk(128);
        std::size_t written = 0;
        float next = 0.0f;
        while (written < kTotal) {
            for (auto& sample : chunk) sample = next++;
            std::size_t offset = 0;
            while (offset < chunk.size()) {
                const auto n = ring.write(chunk.data() + offset, chunk.size() - offset);
                offset += n;
                if (n == 0) std::this_thread::yield();
            }
            written += chunk.size();
        }
    });

    std::vector<float> out(64);
    std::size_t read = 0;
    float expected = 0.0f;
    bool ordered = true;
    while (read < kTotal) {
        // Ask for exactly the outstanding number of samples on the final pass so
        // the consumer stops on the boundary rather than overshooting it.
        const auto want = std::min(out.size(), kTotal - read);
        const auto n = ring.read(out.data(), want);
        for (std::size_t i = 0; i < n; ++i) {
            if (out[i] != expected) ordered = false;
            expected += 1.0f;
        }
        read += n;
        if (n == 0) std::this_thread::yield();
    }
    producer.join();

    CW_CHECK_MSG(ordered, "ring buffer reordered or dropped samples");
    CW_CHECK_EQ(read, kTotal);
}

CW_TEST(sha256_matches_published_vectors) {
    CW_CHECK_EQ(core::toHex(core::Sha256::hash("")),
                std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    CW_CHECK_EQ(core::toHex(core::Sha256::hash("abc")),
                std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    CW_CHECK_EQ(core::toHex(core::Sha256::hash(
                    "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
                std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));
}

CW_TEST(pbkdf2_matches_rfc_vector) {
    // RFC 7914 section 11 / RFC 6070 style vector for PBKDF2-HMAC-SHA256.
    const std::vector<std::uint8_t> salt{ 's', 'a', 'l', 't' };
    const auto derived = core::pbkdf2Sha256("password", salt, 1, 32);
    CW_CHECK_EQ(core::toHex(derived),
                std::string("120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"));
}

CW_TEST(base64_round_trips) {
    const std::string source = "source:hunter2";
    const auto encoded = core::base64Encode(source);
    const auto decoded = core::base64Decode(encoded);
    CW_CHECK_EQ(std::string(decoded.begin(), decoded.end()), source);
    CW_CHECK_EQ(core::base64Encode("M"), std::string("TQ=="));
}

// ------------------------------------------------------------------- database

CW_TEST(database_migrates_and_is_idempotent) {
    auto database = makeDatabase("migrate");
    const auto version = database->schemaVersion();
    CW_CHECK(version > 0);
    database->migrate();
    CW_CHECK_EQ(database->schemaVersion(), version);
    CW_CHECK(database->integrityCheck());
}

CW_TEST(station_and_media_round_trip) {
    auto database = makeDatabase("media");
    db::StationRepository stations(*database);
    db::CategoryRepository categories(*database);
    db::MediaRepository media(*database);

    db::Station station;
    station.name       = "Test FM";
    station.targetLufs = -14.0;
    const auto stationId = stations.upsert(station);
    CW_CHECK(stationId > 0);

    db::Category category;
    category.stationId = stationId;
    category.code      = "A";
    category.name      = "Power";
    const auto categoryId = categories.upsert(category);

    db::MediaItem item;
    item.stationId  = stationId;
    item.categoryId = categoryId;
    item.path       = "/library/test.wav";
    item.title      = "Northern Lights";
    item.artist     = "Aurora Collective";
    item.durationMs = 214000;
    item.bpm        = 124.0;
    item.musicKey   = "8A";
    const auto mediaId = media.upsert(item);

    const auto loaded = media.byId(mediaId);
    CW_CHECK(loaded.has_value());
    CW_CHECK_EQ(loaded->title, std::string("Northern Lights"));
    CW_CHECK_NEAR(loaded->bpm, 124.0, 1e-9);

    // Upsert on the same path must update rather than duplicate.
    item.title = "Northern Lights (Radio Edit)";
    media.upsert(item);
    CW_CHECK_EQ(media.countForStation(stationId), static_cast<std::size_t>(1));
    CW_CHECK_EQ(media.byId(mediaId)->title, std::string("Northern Lights (Radio Edit)"));

    const auto found = media.search(stationId, "Aurora");
    CW_CHECK(!found.empty());
}

CW_TEST(rotation_query_honours_separation_rules) {
    auto database = makeDatabase("rotation");
    db::StationRepository stations(*database);
    db::CategoryRepository categories(*database);
    db::MediaRepository media(*database);
    db::HistoryRepository history(*database);

    db::Station station; station.name = "Rules FM";
    const auto stationId = stations.upsert(station);

    db::Category category;
    category.stationId            = stationId;
    category.code                 = "A";
    category.name                 = "Power";
    category.minRestMinutes       = 60;
    category.minArtistRestMinutes = 30;
    category.minTitleRestMinutes  = 120;
    const auto categoryId = categories.upsert(category);

    for (int i = 0; i < 4; ++i) {
        db::MediaItem item;
        item.stationId  = stationId;
        item.categoryId = categoryId;
        item.path       = "/library/track" + std::to_string(i) + ".wav";
        item.title      = "Track " + std::to_string(i);
        item.artist     = "Artist " + std::to_string(i);
        item.durationMs = 200000;
        media.upsert(item);
    }

    db::RotationQuery query;
    query.stationId            = stationId;
    query.categoryId           = categoryId;
    query.minRestMinutes       = category.minRestMinutes;
    query.minArtistRestMinutes = category.minArtistRestMinutes;
    query.minTitleRestMinutes  = category.minTitleRestMinutes;
    query.nowUtc               = db::nowUtcString();

    CW_CHECK_EQ(media.rotationCandidates(query).size(), static_cast<std::size_t>(4));

    // Play one item now: it must drop out of the candidate list.
    const auto all = media.rotationCandidates(query);
    const auto played = all.front();
    media.markPlayed(played.id, db::nowUtcString());

    db::PlayHistoryEntry entry;
    entry.stationId  = stationId;
    entry.mediaId    = played.id;
    entry.startedUtc = db::nowUtcString();
    entry.title      = played.title;
    entry.artist     = played.artist;
    history.record(entry);

    const auto remaining = media.rotationCandidates(query);
    CW_CHECK_EQ(remaining.size(), static_cast<std::size_t>(3));
    for (const auto& item : remaining) CW_CHECK(item.id != played.id);
}

CW_TEST(authentication_rejects_wrong_password) {
    auto database = makeDatabase("security");
    db::SecurityRepository security(*database);

    const auto userId = security.createUser("presenter", "correct horse battery", "Alex", "presenter");
    CW_CHECK(userId > 0);

    CW_CHECK(!security.authenticate("presenter", "wrong password").has_value());
    const auto session = security.authenticate("presenter", "correct horse battery");
    CW_CHECK(session.has_value());
    CW_CHECK_EQ(session->role, std::string("presenter"));

    CW_CHECK(!security.can(userId, db::kNoEntity, "playout.control"));
    security.grant(userId, db::kNoEntity, "playout.control");
    CW_CHECK(security.can(userId, db::kNoEntity, "playout.control"));

    const auto admin = security.createUser("chief", "another long secret", "Chief", "administrator");
    CW_CHECK(security.can(admin, db::kNoEntity, "anything.at.all"));

    security.setEnabled(userId, false);
    CW_CHECK(!security.authenticate("presenter", "correct horse battery").has_value());

    CW_CHECK(security.recentAudit(20).size() >= 4);
}

// ------------------------------------------------------------------ scheduler

CW_TEST(aes_gcm_matches_nist_vectors) {
    // NIST SP 800-38D, AES-256-GCM test cases 13, 14 and 16.
    const auto zeroKey = core::fromHex(
        "0000000000000000000000000000000000000000000000000000000000000000");
    const auto zeroNonce = core::fromHex("000000000000000000000000");

    const auto case13 = core::aesGcmSealWithNonce(zeroKey, zeroNonce, {}, {});
    CW_CHECK_EQ(core::toHex(case13.tag), std::string("530f8afbc74536b9a963b4f1c4cb738b"));

    const auto case14 = core::aesGcmSealWithNonce(
        zeroKey, zeroNonce, core::fromHex("00000000000000000000000000000000"), {});
    CW_CHECK_EQ(core::toHex(case14.ciphertext), std::string("cea7403d4d606b6e074ec5d3baf39d18"));
    CW_CHECK_EQ(core::toHex(case14.tag), std::string("d0d1c8a799996bf0265b98b5d48ab919"));

    const auto case16 = core::aesGcmSealWithNonce(
        core::fromHex("feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308"),
        core::fromHex("cafebabefacedbaddecaf888"),
        core::fromHex("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
                      "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39"),
        core::fromHex("feedfacedeadbeeffeedfacedeadbeefabaddad2"));
    CW_CHECK_EQ(core::toHex(case16.tag), std::string("76fc6ece0f4e1768cddf8853bb2d551b"));
}

CW_TEST(aes_gcm_rejects_tampering) {
    const auto key = core::deriveKey("station passphrase", core::fromHex("0102030405060708"), 1000);

    auto box = core::aesGcmSeal(key, "source-password", "stream.password.main");
    const auto opened = core::aesGcmOpen(key, box, "stream.password.main");
    CW_CHECK(opened.has_value());
    CW_CHECK_EQ(*opened, std::string("source-password"));

    // Associated data binds a ciphertext to its key: moving it must fail.
    CW_CHECK(!core::aesGcmOpen(key, box, "stream.password.backup").has_value());

    auto flipped = box;
    flipped.ciphertext[0] ^= 0x01;
    CW_CHECK(!core::aesGcmOpen(key, flipped, "stream.password.main").has_value());

    auto badTag = box;
    badTag.tag[0] ^= 0x01;
    CW_CHECK(!core::aesGcmOpen(key, badTag, "stream.password.main").has_value());

    const auto wrongKey = core::deriveKey("wrong", core::fromHex("0102030405060708"), 1000);
    CW_CHECK(!core::aesGcmOpen(wrongKey, box, "stream.password.main").has_value());
}

CW_TEST(binding_a_string_literal_stores_text_not_a_boolean) {
    // Regression: `const char*` reaches `bind(int, bool)` through the standard
    // pointer-to-bool conversion, which beats the user-defined conversion to
    // string_view. Every call site passing a literal silently stored the
    // integer 1 until an explicit `const char*` overload was added.
    auto database = makeDatabase("bindliteral");
    database->execute("CREATE TABLE probe (id INTEGER PRIMARY KEY, value TEXT)");

    auto insert = database->prepare("INSERT INTO probe (value) VALUES (?)");
    insert.bind(1, "a literal string");
    insert.execute();

    const std::string owned = "an owned string";
    auto second = database->prepare("INSERT INTO probe (value) VALUES (?)");
    second.bind(1, owned);
    second.execute();

    auto query = database->prepare("SELECT value FROM probe ORDER BY id");
    CW_CHECK(query.step());
    CW_CHECK_EQ(query.columnText(0), std::string("a literal string"));
    CW_CHECK(query.step());
    CW_CHECK_EQ(query.columnText(0), owned);

    // A null pointer must bind SQL NULL rather than dereferencing.
    auto third = database->prepare("INSERT INTO probe (value) VALUES (?)");
    third.bind(1, static_cast<const char*>(nullptr));
    third.execute();

    auto nulls = database->prepare("SELECT COUNT(*) FROM probe WHERE value IS NULL");
    CW_CHECK(nulls.step());
    CW_CHECK_EQ(nulls.columnInt(0), static_cast<std::int64_t>(1));
}

CW_TEST(credential_store_encrypts_at_rest) {
    auto database = makeDatabase("credentials");

    {
        db::CredentialStore store(*database, "correct horse battery staple");
        store.store("stream.main", "s3cr3t-source-password");
        store.store("api.token", "abcdef123456");

        CW_CHECK(store.verifyPassphrase());
        CW_CHECK_EQ(*store.retrieve("stream.main"), std::string("s3cr3t-source-password"));
        CW_CHECK_EQ(store.keys().size(), static_cast<std::size_t>(2));
        CW_CHECK(!store.retrieve("does.not.exist").has_value());
    }

    // The plaintext must not appear anywhere in the stored row.
    auto stmt = database->prepare("SELECT ciphertext FROM secure_setting WHERE key='stream.main'");
    CW_CHECK(stmt.step());
    const auto stored = stmt.columnText(0);
    CW_CHECK_MSG(stored.find("s3cr3t") == std::string::npos,
                 "the secret was written to the database in clear text");

    // A wrong passphrase must fail loudly rather than returning empty values.
    {
        db::CredentialStore store(*database, "wrong passphrase entirely");
        CW_CHECK_MSG(!store.verifyPassphrase(), "a wrong passphrase was accepted");
        bool threw = false;
        try { (void)store.retrieve("stream.main"); } catch (const db::DatabaseError&) { threw = true; }
        CW_CHECK_MSG(threw, "retrieving with the wrong passphrase returned silently");
    }

    // Rotation must preserve every secret.
    {
        db::CredentialStore store(*database, "correct horse battery staple");
        store.rotatePassphrase("a brand new passphrase");
        CW_CHECK_EQ(*store.retrieve("stream.main"), std::string("s3cr3t-source-password"));
    }
    {
        db::CredentialStore store(*database, "a brand new passphrase");
        CW_CHECK(store.verifyPassphrase());
        CW_CHECK_EQ(*store.retrieve("api.token"), std::string("abcdef123456"));
    }
}

CW_TEST(plugin_host_loads_and_processes_audio) {
    // The example plugin is built by the test target; skip cleanly if the
    // build did not produce it (for example a static-only configuration).
    const auto directory = std::filesystem::path(CW_PLUGIN_TEST_DIR);
    if (!std::filesystem::exists(directory)) {
        std::printf("         (no plugin directory at %s, skipping)\n", directory.c_str());
        return;
    }

    core::EventBus bus;
    engine::PluginHost host(bus);
    const auto loaded = host.scan(directory);
    CW_CHECK_MSG(loaded > 0, "the plugin host found no loadable plugins");

    const auto info = host.find("systems.carrierwave.example.tilt-eq");
    CW_CHECK_MSG(info.has_value(), "the example plugin was not discovered");
    CW_CHECK_EQ(info->displayName, std::string("Tilt EQ"));
    CW_CHECK(info->loaded);

    auto module = host.instantiate("systems.carrierwave.example.tilt-eq");
    CW_CHECK_MSG(module != nullptr, "the plugin could not be instantiated");

    CW_CHECK_EQ(module->parameters().size(), static_cast<std::size_t>(1));
    CW_CHECK_EQ(module->parameters().front().identifier, std::string("tilt"));

    module->prepare(dsp::ProcessContext{ 48000.0, 2, 512, 0 });

    // Tilt upwards: a 5 kHz tone must gain level, a 100 Hz tone must lose it.
    module->setParameter(0, 12.0);
    CW_CHECK_NEAR(module->parameter(0), 12.0, 1e-9);

    auto measure = [&](double frequency) {
        dsp::AudioBuffer buffer(2, 4096);
        for (core::FrameCount i = 0; i < buffer.frames(); ++i) {
            const auto value = static_cast<float>(
                0.25 * std::sin(2.0 * core::kPi * frequency * i / 48000.0));
            buffer.channel(0)[i] = value;
            buffer.channel(1)[i] = value;
        }
        module->reset();
        auto view = buffer.view();
        module->process(view);
        // Ignore the first 1000 frames so the filter has settled.
        double peak = 0.0;
        for (core::FrameCount i = 1000; i < buffer.frames(); ++i)
            peak = std::max(peak, std::fabs(static_cast<double>(buffer.channel(0)[i])));
        return peak;
    };

    const double high = measure(5000.0);
    const double low  = measure(100.0);
    CW_CHECK_MSG(high > low * 2.0, "the plugin did not tilt the spectrum as expected");

    // State save and restore must round-trip through the opaque blob.
    const auto state = module->saveState();
    module->setParameter(0, 0.0);
    module->loadState(state);
    CW_CHECK_NEAR(module->parameter(0), 12.0, 1e-6);

    // An unknown identifier must return null rather than throwing.
    CW_CHECK(host.instantiate("does.not.exist") == nullptr);
}

CW_TEST(camelot_distance_orders_harmonic_neighbours) {
    CW_CHECK_EQ(sched::RotationEngine::camelotDistance("8A", "8A"), 0);
    CW_CHECK_EQ(sched::RotationEngine::camelotDistance("8A", "8B"), 1);
    CW_CHECK_EQ(sched::RotationEngine::camelotDistance("8A", "9A"), 1);
    CW_CHECK(sched::RotationEngine::camelotDistance("8A", "2A") > 3);
}

CW_TEST(log_builder_fills_an_hour_from_a_clockwheel) {
    auto database = makeDatabase("schedule");
    db::StationRepository stations(*database);
    db::CategoryRepository categories(*database);
    db::MediaRepository media(*database);
    db::HistoryRepository history(*database);
    db::ClockwheelRepository clocks(*database);
    db::ScheduleRepository schedule(*database);

    db::Station station; station.name = "Clock FM";
    const auto stationId = stations.upsert(station);

    db::Category music;
    music.stationId            = stationId;
    music.code                 = "A";
    music.name                 = "Music";
    music.minRestMinutes       = 0;
    music.minArtistRestMinutes = 0;
    music.minTitleRestMinutes  = 0;
    const auto musicId = categories.upsert(music);

    db::Category jingles;
    jingles.stationId            = stationId;
    jingles.code                 = "JIN";
    jingles.name                 = "Jingles";
    jingles.kind                 = db::CategoryKind::Jingle;
    jingles.minRestMinutes       = 0;
    jingles.minArtistRestMinutes = 0;
    jingles.minTitleRestMinutes  = 0;
    const auto jingleId = categories.upsert(jingles);

    for (int i = 0; i < 20; ++i) {
        db::MediaItem item;
        item.stationId  = stationId;
        item.categoryId = musicId;
        item.path       = "/library/song" + std::to_string(i) + ".wav";
        item.title      = "Song " + std::to_string(i);
        item.artist     = "Artist " + std::to_string(i % 7);
        item.durationMs = 210000;
        item.bpm        = 100.0 + i;
        item.energy     = 0.4 + 0.02 * i;
        media.upsert(item);
    }
    for (int i = 0; i < 4; ++i) {
        db::MediaItem item;
        item.stationId  = stationId;
        item.categoryId = jingleId;
        item.path       = "/library/jingle" + std::to_string(i) + ".wav";
        item.title      = "Jingle " + std::to_string(i);
        item.durationMs = 6000;
        media.upsert(item);
    }

    db::Clockwheel wheel;
    wheel.stationId = stationId;
    wheel.name      = "Standard Hour";
    for (int i = 0; i < 16; ++i) {
        db::ClockwheelSlot slot;
        slot.elementType    = db::ElementType::Category;
        slot.categoryId     = (i % 5 == 0) ? jingleId : musicId;
        slot.durationHintMs = (i % 5 == 0) ? 6000 : 210000;
        wheel.slots.push_back(slot);
    }
    const auto wheelId = clocks.upsert(wheel);
    CW_CHECK(wheelId > 0);

    for (int weekday = 0; weekday < 7; ++weekday)
        for (int hour = 0; hour < 24; ++hour)
            clocks.assign(stationId, wheelId, weekday, hour);

    sched::RotationEngine rotation(media, history);
    rotation.setSeed(1234);
    sched::LogBuilder builder(media, categories, clocks, schedule, rotation);

    const auto start = std::chrono::floor<std::chrono::hours>(std::chrono::system_clock::now());
    const auto hour  = builder.buildHour(stationId, start);

    CW_CHECK_EQ(hour.entries.size(), static_cast<std::size_t>(16));
    for (const auto& entry : hour.entries) {
        CW_CHECK_MSG(entry.mediaId != db::kNoEntity, "log contains an unresolved element");
        CW_CHECK(entry.durationMs > 0);
    }

    // No title may appear twice inside the hour.
    std::vector<db::EntityId> ids;
    for (const auto& entry : hour.entries) ids.push_back(entry.mediaId);
    std::sort(ids.begin(), ids.end());
    CW_CHECK_MSG(std::adjacent_find(ids.begin(), ids.end()) == ids.end(),
                 "an item was scheduled twice within one hour");

    const auto built = builder.buildAndStore(stationId, start, 2);
    CW_CHECK_EQ(built.size(), static_cast<std::size_t>(2));
    CW_CHECK(!schedule.pending(stationId, 100).empty());
}

// ---------------------------------------------------------------- integration

CW_TEST(wav_round_trip_preserves_audio) {
    const auto path = writeTone("roundtrip", 0.5, 1000.0, -12.0);
    engine::WavFileSource source(path);
    CW_CHECK_MSG(source.valid(), source.error());
    CW_CHECK_NEAR(source.sampleRate(), 48000.0, 1e-9);
    CW_CHECK_EQ(source.channels(), static_cast<core::ChannelIndex>(2));
    CW_CHECK_EQ(source.lengthFrames(), static_cast<core::SampleIndex>(24000));

    dsp::AudioBuffer buffer(2, 24000);
    auto view = buffer.view();
    const auto got = source.read(view);
    CW_CHECK_EQ(got, static_cast<core::FrameCount>(24000));
    CW_CHECK_NEAR(core::gainToDb(buffer.view().peak()), -12.0, 0.1);

    CW_CHECK(source.seek(0));
    CW_CHECK_EQ(source.position(), static_cast<core::SampleIndex>(0));
}

CW_TEST(playout_deck_plays_and_reports_position) {
    const auto path = writeTone("deck", 1.0, 440.0, -14.0);
    core::EventBus bus;
    engine::PlayoutDeck deck(0, bus);
    deck.prepare(48000.0, 2, 512);

    auto source = std::make_shared<engine::WavFileSource>(path);
    CW_CHECK(source->valid());

    engine::DeckCue cue;
    cue.title    = "Deck test";
    cue.cueOutMs = 1000;
    deck.load(source, cue);
    CW_CHECK_EQ(static_cast<int>(deck.state()), static_cast<int>(core::TransportState::Cueing));

    deck.play();
    dsp::AudioBuffer buffer(2, 512);
    double peak = 0.0;
    for (int block = 0; block < 40; ++block) {
        auto view = buffer.view();
        deck.process(view, false);
        peak = std::max(peak, static_cast<double>(view.peak()));
    }
    CW_CHECK_NEAR(core::gainToDb(peak), -14.0, 0.5);
    CW_CHECK(deck.positionSeconds() > 0.3);
    CW_CHECK(deck.remainingSeconds() < 0.8);
}

CW_TEST(short_item_is_not_treated_as_already_ending) {
    // Regression: a 1.5 s stinger with no outro marker used to satisfy the
    // default two-second outro window immediately, so automation fired the next
    // item in the same tick and the two overlapped from the first sample.
    const auto path = writeTone("stinger", 1.5, 880.0, -16.0);
    core::EventBus bus;
    engine::PlayoutDeck deck(0, bus);
    deck.prepare(48000.0, 2, 512);

    auto source = std::make_shared<engine::WavFileSource>(path);
    engine::DeckCue cue;
    cue.title    = "Stinger";
    cue.cueOutMs = 1500;
    deck.load(source, cue);
    deck.play();

    CW_CHECK_MSG(!deck.inOutro(), "a freshly started short item reported that it was ending");

    dsp::AudioBuffer buffer(2, 512);
    // Render past the halfway point; only then may the outro window open.
    for (int block = 0; block < 80; ++block) {
        auto view = buffer.view();
        deck.process(view, false);
    }
    CW_CHECK_MSG(deck.inOutro(), "the outro window never opened near the end of the item");
}

CW_TEST(mixer_sums_channels_with_pan_and_mute) {
    core::EventBus bus;
    engine::Mixer mixer;
    mixer.prepare(48000.0, 2, 512);

    const int left  = mixer.addChannel({ .name = "left",  .gainDb = 0.0, .pan = -1.0 },
                                       std::make_shared<engine::ToneSource>(48000.0, 2, 200.0, -12.0));
    const int right = mixer.addChannel({ .name = "right", .gainDb = 0.0, .pan =  1.0 },
                                       std::make_shared<engine::ToneSource>(48000.0, 2, 300.0, -12.0));
    CW_CHECK_EQ(mixer.channelCount(), static_cast<std::size_t>(2));

    dsp::AudioBuffer programme(2, 512);
    auto view = programme.view();
    mixer.process(view);
    CW_CHECK(static_cast<double>(view.peak()) > 0.0);
    CW_CHECK(mixer.channelPeak(left) > 0.0);

    auto settings = mixer.channelSettings(right);
    settings.mute = true;
    mixer.setChannelSettings(right, settings);

    mixer.process(view);
    // Hard-panned left source: the right output must be near silent now.
    double rightPeak = 0.0;
    for (core::FrameCount i = 0; i < view.frames(); ++i)
        rightPeak = std::max(rightPeak, std::fabs(static_cast<double>(view.channel(1)[i])));
    CW_CHECK_MSG(core::gainToDb(rightPeak) < -40.0, "muted channel still reached the programme bus");
}

CW_TEST(routing_matrix_patches_and_isolates) {
    engine::RoutingMatrix matrix;
    matrix.resize(2, 2);
    matrix.setConnected(0, 0, true);
    CW_CHECK(matrix.connected(0, 0));
    CW_CHECK(!matrix.connected(0, 1));

    dsp::AudioBuffer sourceA(2, 256), sourceB(2, 256), destA(2, 256), destB(2, 256);
    for (core::FrameCount i = 0; i < 256; ++i) {
        sourceA.channel(0)[i] = 0.5f; sourceA.channel(1)[i] = 0.5f;
        sourceB.channel(0)[i] = 0.25f; sourceB.channel(1)[i] = 0.25f;
    }
    std::vector<dsp::AudioBufferView> sources{ sourceA.view(), sourceB.view() };
    std::vector<dsp::AudioBufferView> destinations{ destA.view(), destB.view() };

    for (int pass = 0; pass < 20; ++pass) matrix.process(sources, destinations);

    CW_CHECK(destA.channel(0)[200] > 0.4f);
    CW_CHECK_NEAR(destB.channel(0)[200], 0.0f, 1e-6);
}

CW_TEST(dead_air_detector_alarms_and_recovers) {
    engine::DeadAirDetector detector;
    detector.prepare(48000.0, -50.0, 0.5);

    dsp::AudioBuffer silence(2, 4800);
    bool declared = false;
    for (int block = 0; block < 10; ++block) {
        auto view = silence.view();
        declared |= detector.process(view);
    }
    CW_CHECK_MSG(declared, "dead air was never declared");
    CW_CHECK(detector.alarming());
    CW_CHECK(detector.silentSeconds() >= 0.5);

    dsp::AudioBuffer programme(2, 4800);
    for (core::FrameCount i = 0; i < programme.frames(); ++i) {
        programme.channel(0)[i] = 0.4f;
        programme.channel(1)[i] = 0.4f;
    }
    auto view = programme.view();
    detector.process(view);
    CW_CHECK_MSG(!detector.alarming(), "dead air alarm did not clear when audio returned");
}

CW_TEST(automation_plays_a_scheduled_log_end_to_end) {
    auto database = makeDatabase("integration");
    db::StationRepository stations(*database);
    db::CategoryRepository categories(*database);
    db::MediaRepository media(*database);
    db::HistoryRepository history(*database);
    db::ScheduleRepository schedule(*database);

    db::Station station;
    station.name = "Integration FM";
    const auto stationId = stations.upsert(station);

    db::Category category;
    category.stationId = stationId;
    category.code      = "A";
    category.name      = "Music";
    const auto categoryId = categories.upsert(category);

    std::vector<db::EntityId> mediaIds;
    for (int i = 0; i < 3; ++i) {
        const auto path = writeTone("integration" + std::to_string(i), 0.6, 300.0 + 100.0 * i, -16.0);
        db::MediaItem item;
        item.stationId  = stationId;
        item.categoryId = categoryId;
        item.path       = path.string();
        item.title      = "Item " + std::to_string(i);
        item.artist     = "Artist " + std::to_string(i);
        item.durationMs = 600;
        item.cueOutMs   = 600;
        mediaIds.push_back(media.upsert(item));
    }

    for (std::size_t i = 0; i < mediaIds.size(); ++i) {
        db::ScheduleEntry entry;
        entry.stationId    = stationId;
        entry.scheduledUtc = db::nowUtcString();
        entry.position     = static_cast<int>(i);
        entry.elementType  = db::ElementType::Category;
        entry.mediaId      = mediaIds[i];
        entry.durationMs   = 600;
        schedule.append(entry);
    }

    core::EventBus bus;
    engine::AutomationEngine automation(bus, schedule, media, history);
    automation.setStation(stationId);

    const core::AudioFormat format{ 48000.0, 2, 512 };
    engine::StationEngine engineHost(bus, automation);
    engineHost.prepare(format);

    automation.setMode(engine::AutomationMode::Automatic);
    automation.refillQueue();
    automation.start();

    dsp::AudioBuffer programme(2, format.blockFrames);
    double loudestBlock = 0.0;
    int    startedItems = 0;
    auto   subscription = bus.subscribe<engine::ItemStartedEvent>(
        [&](const engine::ItemStartedEvent&) { ++startedItems; });

    // Render two seconds: long enough for all three short items to run through
    // with transitions between them.
    for (int block = 0; block < 190; ++block) {
        auto view = programme.view();
        engineHost.processBlock(view);
        loudestBlock = std::max(loudestBlock, static_cast<double>(view.peak()));
        if (block % 10 == 0) { automation.tick(); bus.pump(); }
    }
    bus.pump();

    CW_CHECK_MSG(loudestBlock > 0.01, "automation produced no audio");
    CW_CHECK_MSG(startedItems >= 2, "automation did not advance through the log");

    const auto played = history.recent(stationId, 10);
    CW_CHECK_MSG(!played.empty(), "nothing was written to play history");

    const auto health = engineHost.health();
    CW_CHECK(health.blocksProcessed == 190);
    CW_CHECK_MSG(!health.deadAir, "dead air was declared while programme was playing");
    CW_CHECK_MSG(health.truePeakDbtp <= 0.0, "programme bus exceeded full scale");
}

CW_TEST(automation_keeps_the_next_item_preloaded) {
    // Regression: during a crossfade the outgoing deck is Ending, so the
    // look-ahead load was skipped and never retried, because the finished deck
    // still reported loaded(). The engine then ran with no item cued, which is
    // exactly the situation the two-deck design exists to prevent.
    auto database = makeDatabase("lookahead");
    db::StationRepository stations(*database);
    db::CategoryRepository categories(*database);
    db::MediaRepository media(*database);
    db::HistoryRepository history(*database);
    db::ScheduleRepository schedule(*database);

    db::Station station; station.name = "Lookahead FM";
    const auto stationId = stations.upsert(station);
    db::Category category;
    category.stationId = stationId; category.code = "A"; category.name = "Music";
    const auto categoryId = categories.upsert(category);

    for (int i = 0; i < 14; ++i) {
        const auto path = writeTone("lookahead" + std::to_string(i), 0.5, 300.0 + 50.0 * i, -18.0);
        db::MediaItem item;
        item.stationId  = stationId;
        item.categoryId = categoryId;
        item.path       = path.string();
        item.title      = "Track " + std::to_string(i);
        item.artist     = "Artist " + std::to_string(i);
        item.durationMs = 500;
        item.cueOutMs   = 500;
        const auto id = media.upsert(item);

        db::ScheduleEntry entry;
        entry.stationId    = stationId;
        entry.scheduledUtc = db::nowUtcString();
        entry.position     = i;
        entry.mediaId      = id;
        entry.durationMs   = 500;
        schedule.append(entry);
    }

    core::EventBus bus;
    engine::AutomationEngine automation(bus, schedule, media, history);
    automation.setStation(stationId);
    automation.prepare(48000.0, 2, 512);
    automation.setMode(engine::AutomationMode::Automatic);
    automation.refillQueue();
    automation.start();

    dsp::AudioBuffer programme(2, 512);
    int samplesWithoutNext = 0;
    int observations = 0;

    for (int block = 0; block < 200; ++block) {
        auto view = programme.view();
        automation.process(view);
        if (block % 5 == 0) {
            automation.tick();
            bus.pump();

            const auto status = automation.status();
            // Ignore the tail, where the queue legitimately runs out.
            if (status.queuedItems > 0) {
                ++observations;
                if (status.nextTitle.empty()) ++samplesWithoutNext;
            }
        }
    }

    CW_CHECK_MSG(observations > 5, "the test did not observe enough steady-state ticks");
    CW_CHECK_MSG(samplesWithoutNext == 0,
                 "automation ran with no next item cued while the log still had entries");
}

CW_TEST(automation_recovers_from_a_missing_file) {
    auto database = makeDatabase("recovery");
    db::StationRepository stations(*database);
    db::CategoryRepository categories(*database);
    db::MediaRepository media(*database);
    db::HistoryRepository history(*database);
    db::ScheduleRepository schedule(*database);

    db::Station station; station.name = "Recovery FM";
    const auto stationId = stations.upsert(station);
    db::Category category;
    category.stationId = stationId; category.code = "A"; category.name = "Music";
    const auto categoryId = categories.upsert(category);

    db::MediaItem broken;
    broken.stationId  = stationId;
    broken.categoryId = categoryId;
    broken.path       = (scratchDirectory() / "does-not-exist.wav").string();
    broken.title      = "Missing";
    broken.durationMs = 1000;
    const auto brokenId = media.upsert(broken);

    const auto goodPath = writeTone("recovery-good", 0.5, 500.0, -16.0);
    db::MediaItem good;
    good.stationId  = stationId;
    good.categoryId = categoryId;
    good.path       = goodPath.string();
    good.title      = "Playable";
    good.durationMs = 500;
    good.cueOutMs   = 500;
    const auto goodId = media.upsert(good);

    for (auto id : { brokenId, goodId }) {
        db::ScheduleEntry entry;
        entry.stationId    = stationId;
        entry.scheduledUtc = db::nowUtcString();
        entry.mediaId      = id;
        entry.durationMs   = 500;
        schedule.append(entry);
    }

    core::EventBus bus;
    engine::AutomationEngine automation(bus, schedule, media, history);
    automation.setStation(stationId);
    automation.prepare(48000.0, 2, 512);
    automation.setMode(engine::AutomationMode::Automatic);
    automation.refillQueue();

    int alerts = 0;
    auto subscription = bus.subscribe<core::HealthAlertEvent>(
        [&](const core::HealthAlertEvent&) { ++alerts; });

    automation.start();

    dsp::AudioBuffer programme(2, 512);
    double peak = 0.0;
    for (int block = 0; block < 60; ++block) {
        auto view = programme.view();
        automation.process(view);
        peak = std::max(peak, static_cast<double>(view.peak()));
        if (block % 10 == 0) { automation.tick(); bus.pump(); }
    }
    bus.pump();

    CW_CHECK_MSG(alerts > 0, "no health alert was raised for the unplayable item");
    CW_CHECK_MSG(peak > 0.01, "automation failed to skip past the broken item");
}

int main(int argc, char** argv) {
    std::printf("CarrierWave system test suite\n");
    const int result = cwtest::run(argc > 1 ? argv[1] : nullptr);
    std::error_code ec;
    std::filesystem::remove_all(scratchDirectory(), ec);
    return result;
}
