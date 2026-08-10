// CarrierWave CLI - station administration and offline tooling
//
// Everything the studio UI can do to the station database is reachable here, so
// installations can be scripted, tested and monitored without a desktop session.

#include "cw/core/Application.hpp"
#include "cw/core/Crypto.hpp"
#include "cw/core/Logger.hpp"
#include "cw/core/Version.hpp"
#include "cw/db/CredentialStore.hpp"
#include "cw/db/Repositories.hpp"
#include "cw/dsp/DspChain.hpp"
#include "cw/engine/AudioEngine.hpp"
#include "cw/engine/PluginHost.hpp"
#include "cw/sched/Scheduler.hpp"
#include "cw/stream/Streaming.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

using namespace cw;

namespace {

struct Options {
    std::string command;
    std::vector<std::string> positional;
    std::map<std::string, std::string> flags;

    [[nodiscard]] std::string flag(const std::string& name, const std::string& fallback = {}) const {
        const auto it = flags.find(name);
        return it != flags.end() ? it->second : fallback;
    }
    [[nodiscard]] bool has(const std::string& name) const { return flags.contains(name); }
};

Options parseArguments(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        std::string argument = argv[i];
        if (argument.starts_with("--")) {
            const auto equals = argument.find('=');
            if (equals != std::string::npos)
                options.flags[argument.substr(2, equals - 2)] = argument.substr(equals + 1);
            else if (i + 1 < argc && argv[i + 1][0] != '-')
                options.flags[argument.substr(2)] = argv[++i];
            else
                options.flags[argument.substr(2)] = "1";
        } else if (options.command.empty()) {
            options.command = argument;
        } else {
            options.positional.push_back(argument);
        }
    }
    return options;
}

void printUsage() {
    std::cout <<
        "CarrierWave CLI " << core::kVersionString << "\n\n"
        "Usage: cw-cli <command> [options]\n\n"
        "Station\n"
        "  init            --station NAME [--preset fm|dab|stream|podcast]\n"
        "  stations        list configured stations\n"
        "  status          --station NAME\n\n"
        "Library\n"
        "  scan            --station NAME --path DIR [--category CODE]\n"
        "  analyse         --station NAME [--limit N]      measure loudness and cue points\n"
        "  search          --station NAME --query TEXT\n\n"
        "Scheduling\n"
        "  clock-create    --station NAME --name NAME --pattern CODE,CODE,...\n"
        "  clock-assign    --station NAME --clock NAME --days 0-6 --hours 0-23\n"
        "  build-log       --station NAME [--hours 24]\n"
        "  log             --station NAME [--hours 4]\n\n"
        "Streaming\n"
        "  stream-add      --station NAME --name NAME --host HOST --password SECRET\n"
        "                  [--protocol icecast|shoutcast] [--port 8000] [--mount /stream]\n"
        "                  [--codec pcm] [--bitrate 128]\n"
        "  stream-list     --station NAME\n\n"
        "Security\n"
        "  user-add        --user NAME --password SECRET [--role administrator]\n"
        "  user-list\n"
        "  audit           [--limit 50]\n"
        "  credentials     [--set KEY --value SECRET | --delete KEY | --rotate NEW]\n"
        "                  requires CW_MASTER_PASSPHRASE or CW_MASTER_PASSPHRASE_FILE\n\n"
        "Diagnostics\n"
        "  measure         --file FILE.wav                 EBU R128 analysis\n"
        "  process         --in FILE.wav --out FILE.wav [--preset fm]\n"
        "  selftest        run the built-in engine self test\n"
        "  plugins         [--path DIR] [--verbose]        list discovered plugins\n";
}

db::EntityId requireStation(db::StationRepository& stations, const Options& options) {
    const auto name = options.flag("station");
    if (name.empty()) {
        std::cerr << "error: --station is required\n";
        return db::kNoEntity;
    }
    const auto station = stations.byName(name);
    if (!station) {
        std::cerr << "error: station '" << name << "' does not exist\n";
        return db::kNoEntity;
    }
    return station->id;
}

dsp::BroadcastProcessorPreset presetByName(const std::string& name) {
    if (name == "fm")      return dsp::BroadcastProcessorPreset::fmProcessing();
    if (name == "dab")     return dsp::BroadcastProcessorPreset::dabProcessing();
    if (name == "podcast") return dsp::BroadcastProcessorPreset::podcastProcessing();
    if (name == "flat")    return dsp::BroadcastProcessorPreset::transparent();
    return dsp::BroadcastProcessorPreset::streamingProcessing();
}

int commandInit(db::Database& database, const Options& options) {
    db::StationRepository stations(database);
    db::CategoryRepository categories(database);

    const auto name = options.flag("station");
    if (name.empty()) { std::cerr << "error: --station is required\n"; return 2; }
    if (stations.byName(name)) { std::cerr << "station already exists\n"; return 1; }

    const auto preset = presetByName(options.flag("preset", "stream"));

    db::Station station;
    station.name            = name;
    station.slogan          = options.flag("slogan");
    station.targetLufs      = preset.targetLufs;
    station.ceilingDbtp     = preset.ceilingDbtp;
    station.processorPreset = preset.name;
    const auto id = stations.upsert(station);

    // A station is useless without a category structure, so create the standard
    // broadcast set. These are the categories every clockwheel refers to.
    struct Seed { const char* code; const char* name; db::CategoryKind kind; int rest; };
    static const Seed seeds[] = {
        { "A",   "Power Currents",   db::CategoryKind::Music,      150 },
        { "B",   "Secondary Currents", db::CategoryKind::Music,    210 },
        { "C",   "Recurrents",       db::CategoryKind::Music,      360 },
        { "G",   "Gold",             db::CategoryKind::Music,      600 },
        { "JIN", "Jingles",          db::CategoryKind::Jingle,      15 },
        { "SWP", "Sweepers",         db::CategoryKind::Sweeper,     20 },
        { "COM", "Commercials",      db::CategoryKind::Commercial,  30 },
        { "NWS", "News",             db::CategoryKind::News,         0 },
        { "PRO", "Promos",           db::CategoryKind::Promo,       45 },
    };
    for (const auto& seed : seeds) {
        db::Category category;
        category.stationId            = id;
        category.code                 = seed.code;
        category.name                 = seed.name;
        category.kind                 = seed.kind;
        category.minRestMinutes       = seed.rest;
        category.minArtistRestMinutes = seed.kind == db::CategoryKind::Music ? 45 : 0;
        category.minTitleRestMinutes  = seed.rest * 2;
        categories.upsert(category);
    }

    std::cout << "created station '" << name << "' (id " << id << ") with "
              << std::size(seeds) << " categories, processing preset '"
              << preset.name << "'\n";
    return 0;
}

int commandScan(db::Database& database, const Options& options) {
    db::StationRepository stations(database);
    db::CategoryRepository categories(database);
    db::MediaRepository media(database);

    const auto stationId = requireStation(stations, options);
    if (stationId == db::kNoEntity) return 2;

    const std::filesystem::path root = options.flag("path");
    if (root.empty() || !std::filesystem::exists(root)) {
        std::cerr << "error: --path must point at an existing directory\n";
        return 2;
    }

    db::EntityId categoryId = db::kNoEntity;
    if (const auto code = options.flag("category"); !code.empty()) {
        if (const auto category = categories.byCode(stationId, code)) categoryId = category->id;
        else { std::cerr << "error: unknown category '" << code << "'\n"; return 2; }
    }

    std::size_t added = 0, skipped = 0;
    database.transaction([&] {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
            if (!entry.is_regular_file()) continue;
            auto extension = entry.path().extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (extension != ".wav" && extension != ".wave") { ++skipped; continue; }

            engine::WavFileSource source(entry.path());
            if (!source.valid()) { ++skipped; continue; }

            db::MediaItem item;
            item.stationId  = stationId;
            item.categoryId = categoryId;
            item.path       = entry.path().string();
            item.title      = entry.path().stem().string();
            item.durationMs = static_cast<std::int64_t>(
                1000.0 * static_cast<double>(source.lengthFrames()) / source.sampleRate());
            item.sampleRate = static_cast<int>(source.sampleRate());
            item.channels   = static_cast<int>(source.channels());
            media.upsert(item);
            ++added;
        }
    });

    std::cout << "scanned " << root << ": " << added << " playable, " << skipped << " skipped\n";
    if (skipped > 0)
        std::cout << "note: compressed formats require a build with FFmpeg enabled\n";
    return 0;
}

int commandAnalyse(db::Database& database, const Options& options) {
    db::StationRepository stations(database);
    db::MediaRepository media(database);

    const auto stationId = requireStation(stations, options);
    if (stationId == db::kNoEntity) return 2;

    const auto limit = static_cast<std::size_t>(std::stoul(options.flag("limit", "50")));
    const auto pending = media.pendingAnalysis(stationId, limit);
    if (pending.empty()) { std::cout << "nothing to analyse\n"; return 0; }

    db::StationRepository stationRepo(database);
    const auto station = stationRepo.byId(stationId);
    const double target = station ? station->targetLufs : -16.0;

    for (const auto& item : pending) {
        engine::WavFileSource source(item.path);
        if (!source.valid()) {
            std::cout << "  skip " << item.path << " (" << source.error() << ")\n";
            continue;
        }

        dsp::LoudnessMeter meter;
        dsp::TruePeakMeter truePeak;
        meter.prepare(source.sampleRate(), source.channels());
        truePeak.prepare(source.sampleRate(), source.channels());

        dsp::AudioBuffer block(source.channels(), 4096);
        std::int64_t firstAudibleFrame = -1, lastAudibleFrame = 0, frame = 0;

        while (true) {
            auto view = block.view();
            const auto got = source.read(view);
            if (got == 0) break;
            auto used = block.view(got);
            meter.process(used);
            truePeak.process(used);

            // Cue detection: the first and last frames above -40 dBFS become the
            // cue-in and cue-out points, which removes leading and trailing silence.
            for (core::FrameCount i = 0; i < got; ++i, ++frame) {
                double peak = 0.0;
                for (core::ChannelIndex c = 0; c < used.channels(); ++c)
                    peak = std::max(peak, std::fabs(static_cast<double>(used.channel(c)[i])));
                if (peak > 0.01) {
                    if (firstAudibleFrame < 0) firstAudibleFrame = frame;
                    lastAudibleFrame = frame;
                }
            }
        }

        const auto snapshot = meter.snapshot();
        const dsp::LoudnessNormalizer normalizer(target);
        const double gain = normalizer.gainDbFor(snapshot.integratedLufs, truePeak.maxDbtp(),
                                                 station ? station->ceilingDbtp : -1.0);

        media.updateLoudness(item.id, snapshot.integratedLufs, truePeak.maxDbtp(), gain);
        if (firstAudibleFrame >= 0) {
            const double sr = source.sampleRate();
            media.updateCuePoints(item.id,
                                  static_cast<std::int64_t>(firstAudibleFrame * 1000.0 / sr),
                                  static_cast<std::int64_t>(lastAudibleFrame * 1000.0 / sr),
                                  item.introMs, item.outroMs);
        }

        std::cout << std::format("  {:<48} {:7.2f} LUFS  {:6.2f} dBTP  gain {:+.2f} dB\n",
                                 std::filesystem::path(item.path).filename().string(),
                                 snapshot.integratedLufs, truePeak.maxDbtp(), gain);
    }
    return 0;
}

int commandMeasure(const Options& options) {
    const auto path = options.flag("file");
    if (path.empty()) { std::cerr << "error: --file is required\n"; return 2; }

    engine::WavFileSource source(path);
    if (!source.valid()) { std::cerr << "error: " << source.error() << "\n"; return 1; }

    dsp::LoudnessMeter meter;
    dsp::TruePeakMeter truePeak;
    meter.prepare(source.sampleRate(), source.channels());
    truePeak.prepare(source.sampleRate(), source.channels());

    dsp::AudioBuffer block(source.channels(), 4096);
    while (true) {
        auto view = block.view();
        const auto got = source.read(view);
        if (got == 0) break;
        auto used = block.view(got);
        meter.process(used);
        truePeak.process(used);
    }

    const auto snapshot = meter.snapshot();
    std::cout << std::format(
        "{}\n"
        "  sample rate      {:.0f} Hz, {} channel(s)\n"
        "  duration         {:.2f} s\n"
        "  integrated       {:.2f} LUFS\n"
        "  loudness range   {:.2f} LU\n"
        "  short term (end) {:.2f} LUFS\n"
        "  true peak        {:.2f} dBTP\n"
        "  sample peak      {:.2f} dBFS\n",
        path, source.sampleRate(), source.channels(),
        static_cast<double>(source.lengthFrames()) / source.sampleRate(),
        snapshot.integratedLufs, snapshot.loudnessRangeLu, snapshot.shortTermLufs,
        truePeak.maxDbtp(), snapshot.samplePeakDbfs);
    return 0;
}

int commandProcess(const Options& options) {
    const auto inPath  = options.flag("in");
    const auto outPath = options.flag("out");
    if (inPath.empty() || outPath.empty()) {
        std::cerr << "error: --in and --out are required\n";
        return 2;
    }

    engine::WavFileSource source(inPath);
    if (!source.valid()) { std::cerr << "error: " << source.error() << "\n"; return 1; }

    dsp::BroadcastProcessor processor;
    processor.prepare(dsp::ProcessContext{ source.sampleRate(), source.channels(), 1024, 0 });
    processor.applyPreset(presetByName(options.flag("preset", "stream")));

    dsp::AudioBuffer output(source.channels(),
                            static_cast<core::FrameCount>(source.lengthFrames()));
    dsp::AudioBuffer block(source.channels(), 1024);

    core::FrameCount written = 0;
    while (written < output.frames()) {
        auto view = block.view();
        const auto got = source.read(view);
        if (got == 0) break;
        auto used = block.view(got);
        processor.process(used);
        for (core::ChannelIndex c = 0; c < output.channels(); ++c)
            std::copy(used.channel(c), used.channel(c) + got, output.channel(c) + written);
        written += got;
    }

    if (!engine::WavFileSource::write(outPath, output, source.sampleRate(), 24)) {
        std::cerr << "error: cannot write " << outPath << "\n";
        return 1;
    }

    const auto loudness = processor.loudness();
    std::cout << std::format("processed {} -> {}\n  output {:.2f} LUFS, true peak {:.2f} dBTP\n",
                             inPath, outPath, loudness.integratedLufs, loudness.truePeakDbtp);
    return 0;
}

int commandBuildLog(db::Database& database, const Options& options) {
    db::StationRepository stations(database);
    db::MediaRepository media(database);
    db::CategoryRepository categories(database);
    db::ClockwheelRepository clocks(database);
    db::ScheduleRepository schedule(database);
    db::HistoryRepository history(database);

    const auto stationId = requireStation(stations, options);
    if (stationId == db::kNoEntity) return 2;

    sched::RotationEngine rotation(media, history);
    sched::LogBuilder builder(media, categories, clocks, schedule, rotation);

    const int hours = std::stoi(options.flag("hours", "24"));
    const auto results = builder.buildAndStore(stationId, std::chrono::system_clock::now(), hours);

    std::size_t items = 0, warnings = 0;
    for (const auto& hour : results) {
        items += hour.entries.size();
        warnings += hour.warnings.size();
        for (const auto& warning : hour.warnings) std::cout << "  warning: " << warning << "\n";
    }
    std::cout << "built " << results.size() << " hours, " << items << " items, "
              << warnings << " warnings\n";
    return warnings == 0 ? 0 : 1;
}

/// Parses "0-6", "1,3,5" or "2" into a concrete list of indices.
std::vector<int> parseRange(const std::string& text, int lo, int hi) {
    std::vector<int> out;
    std::size_t start = 0;
    while (start <= text.size()) {
        const auto comma = text.find(',', start);
        const auto token = text.substr(start, comma == std::string::npos ? std::string::npos
                                                                         : comma - start);
        if (!token.empty()) {
            const auto dash = token.find('-');
            try {
                if (dash == std::string::npos) {
                    out.push_back(std::stoi(token));
                } else {
                    const int from = std::stoi(token.substr(0, dash));
                    const int to   = std::stoi(token.substr(dash + 1));
                    for (int i = std::min(from, to); i <= std::max(from, to); ++i) out.push_back(i);
                }
            } catch (const std::exception&) {
                // Ignore malformed tokens; the caller reports an empty result.
            }
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    std::erase_if(out, [lo, hi](int v) { return v < lo || v > hi; });
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

int commandClockCreate(db::Database& database, const Options& options) {
    db::StationRepository stations(database);
    db::CategoryRepository categories(database);
    db::ClockwheelRepository clocks(database);

    const auto stationId = requireStation(stations, options);
    if (stationId == db::kNoEntity) return 2;

    const auto name    = options.flag("name");
    const auto pattern = options.flag("pattern");
    if (name.empty() || pattern.empty()) {
        std::cerr << "error: --name and --pattern are required, e.g. --pattern JIN,A,A,B,COM,A\n";
        return 2;
    }

    db::Clockwheel wheel;
    wheel.stationId   = stationId;
    wheel.name        = name;
    wheel.description = options.flag("description");

    // Reuse an existing wheel of the same name so the command is repeatable.
    for (const auto& existing : clocks.forStation(stationId))
        if (existing.name == name) wheel.id = existing.id;

    std::size_t start = 0;
    while (start <= pattern.size()) {
        const auto comma = pattern.find(',', start);
        auto code = pattern.substr(start, comma == std::string::npos ? std::string::npos
                                                                     : comma - start);
        if (!code.empty()) {
            const auto category = categories.byCode(stationId, code);
            if (!category) {
                std::cerr << "error: unknown category code '" << code << "'\n";
                return 2;
            }
            db::ClockwheelSlot slot;
            slot.categoryId  = category->id;
            slot.elementType = category->kind == db::CategoryKind::Commercial
                                   ? db::ElementType::Commercial
                               : category->kind == db::CategoryKind::News
                                   ? db::ElementType::News
                               : category->kind == db::CategoryKind::Jingle
                                   ? db::ElementType::Jingle
                                   : db::ElementType::Category;
            // A duration hint keeps hour arithmetic sane before the log resolves
            // the actual items.
            slot.durationHintMs = category->kind == db::CategoryKind::Music ? 210000 : 20000;
            wheel.slots.push_back(slot);
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }

    if (wheel.slots.empty()) {
        std::cerr << "error: pattern resolved to no slots\n";
        return 2;
    }

    const auto id = clocks.upsert(wheel);
    std::cout << std::format("clockwheel '{}' (id {}) with {} slots, {:.1f} planned minutes\n",
                             name, id, wheel.slots.size(),
                             static_cast<double>(wheel.plannedDurationMs()) / 60000.0);
    return 0;
}

int commandClockAssign(db::Database& database, const Options& options) {
    db::StationRepository stations(database);
    db::ClockwheelRepository clocks(database);

    const auto stationId = requireStation(stations, options);
    if (stationId == db::kNoEntity) return 2;

    const auto clockName = options.flag("clock");
    db::EntityId clockId = db::kNoEntity;
    for (const auto& wheel : clocks.forStation(stationId))
        if (wheel.name == clockName) clockId = wheel.id;
    if (clockId == db::kNoEntity) {
        std::cerr << "error: clockwheel '" << clockName << "' does not exist\n";
        return 2;
    }

    const auto days  = parseRange(options.flag("days", "0-6"), 0, 6);
    const auto hours = parseRange(options.flag("hours", "0-23"), 0, 23);
    if (days.empty() || hours.empty()) {
        std::cerr << "error: --days and --hours must resolve to at least one slot\n";
        return 2;
    }

    database.transaction([&] {
        for (int day : days)
            for (int hour : hours)
                clocks.assign(stationId, clockId, day, hour);
    });

    std::cout << std::format("assigned '{}' to {} slots ({} days x {} hours)\n",
                             clockName, days.size() * hours.size(), days.size(), hours.size());
    return 0;
}

int commandLog(db::Database& database, const Options& options) {
    db::StationRepository stations(database);
    db::ScheduleRepository schedule(database);
    db::MediaRepository media(database);

    const auto stationId = requireStation(stations, options);
    if (stationId == db::kNoEntity) return 2;

    const int hours = std::stoi(options.flag("hours", "4"));
    const auto from = std::chrono::floor<std::chrono::hours>(std::chrono::system_clock::now());
    const auto entries = schedule.range(stationId, db::utcStringFrom(from),
                                        db::utcStringFrom(from + std::chrono::hours(hours)));

    if (entries.empty()) {
        std::cout << "no log entries in the requested window - run build-log first\n";
        return 0;
    }

    for (const auto& entry : entries) {
        std::string title = "(unresolved)", artist;
        if (entry.mediaId != db::kNoEntity) {
            if (const auto item = media.byId(entry.mediaId)) {
                title  = item->title;
                artist = item->artist;
            }
        }
        std::cout << std::format("{}  {:<11} {:<28} {:<24} {:>6.1f}s  {}{}\n",
                                 entry.scheduledUtc, db::toString(entry.elementType),
                                 title.substr(0, 27), artist.substr(0, 23),
                                 static_cast<double>(entry.durationMs) / 1000.0,
                                 entry.state, entry.hardTime ? "  [hard]" : "");
    }
    std::cout << entries.size() << " entries over " << hours << " hours\n";
    return 0;
}

int commandStatus(db::Database& database, const Options& options) {
    db::StationRepository stations(database);
    db::CategoryRepository categories(database);
    db::MediaRepository media(database);
    db::HistoryRepository history(database);
    db::ScheduleRepository schedule(database);
    db::StreamTargetRepository targets(database);

    const auto stationId = requireStation(stations, options);
    if (stationId == db::kNoEntity) return 2;
    const auto station = stations.byId(stationId);

    std::cout << std::format("{}\n  target {:.1f} LUFS, ceiling {:.1f} dBTP, preset {}\n",
                             station->name, station->targetLufs, station->ceilingDbtp,
                             station->processorPreset);

    std::cout << "\nlibrary\n";
    std::size_t unanalysed = media.pendingAnalysis(stationId, 100000).size();
    for (const auto& category : categories.forStation(stationId)) {
        const auto items = media.inCategory(category.id);
        if (items.empty()) continue;
        std::cout << std::format("  {:<5} {:<22} {:>5} items, rest {} min\n",
                                 category.code, category.name, items.size(),
                                 category.minRestMinutes);
    }
    std::cout << std::format("  total {} items, {} still awaiting loudness analysis\n",
                             media.countForStation(stationId), unanalysed);

    const auto pending = schedule.pending(stationId, 10000);
    std::cout << std::format("\nschedule\n  {} pending log entries\n", pending.size());
    if (!pending.empty())
        std::cout << "  next at " << pending.front().scheduledUtc << " UTC\n";

    std::cout << "\nrecent plays\n";
    for (const auto& play : history.recent(stationId, 5))
        std::cout << std::format("  {}  {} - {}\n", play.startedUtc, play.artist, play.title);

    std::cout << "\nstream targets\n";
    for (const auto& target : targets.forStation(stationId))
        std::cout << std::format("  {:<20} {}://{}:{}{}  {} {} kbps  {}\n", target.name,
                                 target.protocol, target.host, target.port, target.mount,
                                 target.codec, target.bitrateKbps,
                                 target.enabled ? "enabled" : "disabled");

    // Health events are what an operator actually wants first thing in the
    // morning, so they close the report.
    auto stmt = database.prepare("SELECT occurred_utc,severity,source,message FROM health_event "
                                 "WHERE station_id=? ORDER BY id DESC LIMIT 5");
    stmt.bind(1, stationId);
    bool any = false;
    while (stmt.step()) {
        if (!any) { std::cout << "\nrecent health events\n"; any = true; }
        std::cout << std::format("  {} [{}] {}: {}\n", stmt.columnText(0), stmt.columnText(1),
                                 stmt.columnText(2), stmt.columnText(3));
    }
    return 0;
}

int commandStreamAdd(db::Database& database, const Options& options) {
    db::StationRepository stations(database);
    db::StreamTargetRepository targets(database);

    const auto stationId = requireStation(stations, options);
    if (stationId == db::kNoEntity) return 2;

    const auto name = options.flag("name");
    const auto host = options.flag("host");
    if (name.empty() || host.empty()) {
        std::cerr << "error: --name and --host are required\n";
        return 2;
    }

    const auto password = options.flag("password");
    if (password.empty()) {
        std::cerr << "error: --password is required so the credential can be encrypted\n";
        return 2;
    }

    const auto passphrase = db::CredentialStore::passphraseFromEnvironment();
    if (!passphrase) {
        std::cerr << "error: set CW_MASTER_PASSPHRASE (or CW_MASTER_PASSPHRASE_FILE) so the "
                     "stream password can be encrypted at rest\n";
        return 2;
    }

    db::StreamTarget target;
    target.stationId     = stationId;
    target.name          = name;
    target.protocol      = options.flag("protocol", "icecast");
    target.host          = host;
    target.port          = std::stoi(options.flag("port", "8000"));
    target.mount         = options.flag("mount", "/stream");
    target.username      = options.flag("username", "source");
    target.credentialKey = "stream.password." + name;
    target.codec         = options.flag("codec", "pcm");
    target.bitrateKbps   = std::stoi(options.flag("bitrate", "128"));
    target.sampleRate    = std::stoi(options.flag("samplerate", "44100"));
    target.channels      = std::stoi(options.flag("channels", "2"));
    target.genre         = options.flag("genre");
    target.website       = options.flag("website");

    // Warn before the operator discovers it at three in the morning.
    const auto codecs = stream::availableCodecs();
    if (std::find(codecs.begin(), codecs.end(), target.codec) == codecs.end()) {
        std::cerr << "error: codec '" << target.codec << "' is not available in this build. "
                  << "Available:";
        for (const auto& codec : codecs) std::cerr << " " << codec;
        std::cerr << "\n";
        return 2;
    }

    db::EntityId id = db::kNoEntity;
    database.transaction([&] {
        id = targets.upsert(target);
        db::CredentialStore credentials(database, *passphrase);
        credentials.store(target.credentialKey, password);
    });

    std::cout << std::format("stream target '{}' (id {}) -> {}://{}:{}{} [{} {} kbps]\n",
                             name, id, target.protocol, target.host, target.port,
                             target.mount, target.codec, target.bitrateKbps);
    std::cout << "password stored encrypted under key '" << target.credentialKey << "'\n";
    return 0;
}

int commandStreamList(db::Database& database, const Options& options) {
    db::StationRepository stations(database);
    db::StreamTargetRepository targets(database);

    const auto stationId = requireStation(stations, options);
    if (stationId == db::kNoEntity) return 2;

    for (const auto& target : targets.forStation(stationId)) {
        std::cout << std::format("{:<4} {:<20} {}://{}:{}{}  {} {} kbps  {}\n",
                                 target.id, target.name, target.protocol, target.host,
                                 target.port, target.mount, target.codec, target.bitrateKbps,
                                 target.enabled ? "enabled" : "disabled");
    }
    std::cout << "\navailable codecs in this build:";
    for (const auto& codec : stream::availableCodecs()) std::cout << " " << codec;
    std::cout << "\n";
    return 0;
}

int commandCredentials(db::Database& database, const Options& options) {
    const auto passphrase = db::CredentialStore::passphraseFromEnvironment();
    if (!passphrase) {
        std::cerr << "error: set CW_MASTER_PASSPHRASE or CW_MASTER_PASSPHRASE_FILE\n";
        return 2;
    }

    db::CredentialStore credentials(database, *passphrase);
    if (!credentials.verifyPassphrase()) {
        std::cerr << "error: the master passphrase does not match this database\n";
        return 1;
    }

    if (options.has("rotate")) {
        const auto replacement = options.flag("rotate");
        if (replacement.size() < 12) {
            std::cerr << "error: the new passphrase must be at least 12 characters\n";
            return 2;
        }
        credentials.rotatePassphrase(replacement);
        std::cout << "master passphrase rotated; update CW_MASTER_PASSPHRASE before restarting\n";
        return 0;
    }

    if (const auto key = options.flag("set"); !key.empty()) {
        const auto value = options.flag("value");
        if (value.empty()) { std::cerr << "error: --value is required with --set\n"; return 2; }
        credentials.store(key, value);
        std::cout << "stored '" << key << "' encrypted\n";
        return 0;
    }

    if (const auto key = options.flag("delete"); !key.empty()) {
        credentials.remove(key);
        std::cout << "removed '" << key << "'\n";
        return 0;
    }

    // Listing never prints secrets, only which keys exist.
    const auto keys = credentials.keys();
    if (keys.empty()) std::cout << "no credentials stored\n";
    for (const auto& key : keys) std::cout << key << "\n";
    return 0;
}

int commandPlugins(const Options& options) {
    core::EventBus bus;
    engine::PluginHost host(bus);

    std::vector<std::filesystem::path> directories;
    if (const auto path = options.flag("path"); !path.empty()) directories.emplace_back(path);
    else directories = engine::PluginHost::defaultSearchPaths();

    for (const auto& directory : directories) host.scan(directory);

    const auto plugins = host.available();
    if (plugins.empty()) {
        std::cout << "no plugins found. Searched:\n";
        for (const auto& directory : directories) std::cout << "  " << directory.string() << "\n";
        return 0;
    }

    for (const auto& plugin : plugins) {
        if (plugin.loaded) {
            std::cout << std::format("{:<44} {:<10} {} by {}\n", plugin.identifier,
                                     plugin.version, plugin.displayName, plugin.vendor);
            if (options.has("verbose")) {
                std::cout << "    " << plugin.description << "\n";
                std::cout << "    " << plugin.path.string() << "\n";
                if (auto module = host.instantiate(plugin.identifier)) {
                    for (const auto& parameter : module->parameters())
                        std::cout << std::format("    parameter {:<12} {} [{} .. {}] default {}\n",
                                                 parameter.identifier, parameter.displayName,
                                                 parameter.minimum, parameter.maximum,
                                                 parameter.defaultValue);
                }
            }
        } else {
            // A rejected plugin is reported rather than hidden: silently
            // ignoring it is how an operator ends up debugging a missing
            // processor for an hour.
            std::cout << std::format("{:<44} REJECTED   {}\n",
                                     plugin.path.filename().string(), plugin.error);
        }
    }
    return 0;
}

int commandUserAdd(db::Database& database, const Options& options) {
    db::SecurityRepository security(database);
    const auto user     = options.flag("user");
    const auto password = options.flag("password");
    if (user.empty() || password.empty()) {
        std::cerr << "error: --user and --password are required\n";
        return 2;
    }
    if (password.size() < 10) {
        std::cerr << "error: password must be at least 10 characters\n";
        return 2;
    }
    const auto id = security.createUser(user, password, options.flag("display", user),
                                        options.flag("role", "presenter"));
    std::cout << "created user '" << user << "' (id " << id << ")\n";
    return 0;
}

int commandSelfTest() {
    // Exercises the whole audio path end to end without touching a sound card.
    core::EventBus bus;
    dsp::BroadcastProcessor processor;
    processor.prepare(dsp::ProcessContext{ 48000.0, 2, 512, 0 });
    processor.applyPreset(dsp::BroadcastProcessorPreset::fmProcessing());

    engine::DeadAirDetector detector;
    detector.prepare(48000.0, -50.0, 1.0);

    dsp::AudioBuffer buffer(2, 512);
    engine::ToneSource tone(48000.0, 2, 1000.0, -20.0);

    for (int block = 0; block < 200; ++block) {
        auto view = buffer.view();
        tone.read(view);
        processor.process(view);
        detector.process(view);
    }
    const auto loudness = processor.loudness();
    const bool loudnessOk = loudness.momentaryLufs > -30.0 && loudness.momentaryLufs < 0.0;
    const bool ceilingOk  = loudness.truePeakDbtp <= processor.preset().ceilingDbtp + 0.1;
    const bool deadAirOk  = !detector.alarming();

    std::cout << std::format("self test\n  loudness {:.2f} LUFS  [{}]\n"
                             "  true peak {:.2f} dBTP  [{}]\n  dead air detector [{}]\n",
                             loudness.momentaryLufs, loudnessOk ? "pass" : "FAIL",
                             loudness.truePeakDbtp, ceilingOk ? "pass" : "FAIL",
                             deadAirOk ? "pass" : "FAIL");
    return (loudnessOk && ceilingOk && deadAirOk) ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    const auto options = parseArguments(argc, argv);
    if (options.command.empty() || options.command == "help" || options.has("help")) {
        printUsage();
        return options.command.empty() ? 2 : 0;
    }

    core::Logger::instance().setLevel(
        options.has("verbose") ? core::LogLevel::Debug : core::LogLevel::Warn);
    core::Logger::instance().addSink(std::make_shared<core::ConsoleSink>());

    try {
        if (options.command == "measure")  return commandMeasure(options);
        if (options.command == "process")  return commandProcess(options);
        if (options.command == "selftest") return commandSelfTest();
        if (options.command == "plugins")  return commandPlugins(options);

        const auto paths = core::ApplicationPaths::defaults();
        paths.ensureExist();
        const auto databasePath = options.has("database")
            ? std::filesystem::path(options.flag("database"))
            : paths.dataDir / "carrierwave.db";

        db::Database database(databasePath);
        database.migrate();

        if (options.command == "init")      return commandInit(database, options);
        if (options.command == "scan")      return commandScan(database, options);
        if (options.command == "analyse" ||
            options.command == "analyze")   return commandAnalyse(database, options);
        if (options.command == "build-log") return commandBuildLog(database, options);
        if (options.command == "user-add")  return commandUserAdd(database, options);
        if (options.command == "clock-create") return commandClockCreate(database, options);
        if (options.command == "clock-assign") return commandClockAssign(database, options);
        if (options.command == "log")       return commandLog(database, options);
        if (options.command == "status")    return commandStatus(database, options);
        if (options.command == "stream-add")  return commandStreamAdd(database, options);
        if (options.command == "stream-list") return commandStreamList(database, options);
        if (options.command == "credentials") return commandCredentials(database, options);

        if (options.command == "stations") {
            db::StationRepository stations(database);
            for (const auto& station : stations.all())
                std::cout << std::format("{:<4} {:<28} target {:.1f} LUFS  preset {}\n",
                                         station.id, station.name, station.targetLufs,
                                         station.processorPreset);
            return 0;
        }
        if (options.command == "user-list") {
            db::SecurityRepository security(database);
            for (const auto& user : security.users())
                std::cout << std::format("{:<4} {:<20} {:<14} {}\n", user.id, user.username,
                                         user.role, user.enabled ? "enabled" : "disabled");
            return 0;
        }
        if (options.command == "audit") {
            db::SecurityRepository security(database);
            for (const auto& line :
                 security.recentAudit(static_cast<std::size_t>(std::stoul(options.flag("limit", "50")))))
                std::cout << line << "\n";
            return 0;
        }
        if (options.command == "search") {
            db::StationRepository stations(database);
            db::MediaRepository media(database);
            const auto stationId = requireStation(stations, options);
            if (stationId == db::kNoEntity) return 2;
            for (const auto& item : media.search(stationId, options.flag("query")))
                std::cout << std::format("{:<6} {:<30} {:<30} {:>8.1f}s\n", item.id,
                                         item.artist, item.title, item.durationMs / 1000.0);
            return 0;
        }

        std::cerr << "unknown command '" << options.command << "'\n\n";
        printUsage();
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }
}
