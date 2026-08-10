#include "cw/engine/PluginHost.hpp"

#include "cw/core/Application.hpp"
#include "cw/core/Logger.hpp"
#include "cw/core/Version.hpp"

#include <algorithm>
#include <cstring>

#if defined(_WIN32)
#  include <windows.h>
using LibraryHandle = HMODULE;
#else
#  include <dlfcn.h>
using LibraryHandle = void*;
#endif

namespace cw::engine {
namespace {

LibraryHandle openLibrary(const std::filesystem::path& path, std::string& error) {
#if defined(_WIN32)
    const auto handle = LoadLibraryW(path.wstring().c_str());
    if (handle == nullptr) error = "LoadLibrary failed with code " + std::to_string(GetLastError());
    return handle;
#else
    // RTLD_LOCAL keeps plugin symbols from colliding with each other or with the
    // host, which matters when two plugins statically link different versions of
    // the same DSP library.
    auto* handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        const char* message = dlerror();
        error = message != nullptr ? message : "dlopen failed";
    }
    return handle;
#endif
}

void closeLibrary(LibraryHandle handle) {
    if (handle == nullptr) return;
#if defined(_WIN32)
    FreeLibrary(handle);
#else
    dlclose(handle);
#endif
}

void* resolveSymbol(LibraryHandle handle, const char* name) {
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(handle, name));
#else
    return dlsym(handle, name);
#endif
}

void CW_PLUGIN_CALL hostLog(void*, std::int32_t level, const char* channel, const char* message) {
    const auto mapped = level <= 0 ? core::LogLevel::Debug
                      : level == 1 ? core::LogLevel::Info
                      : level == 2 ? core::LogLevel::Warn
                                   : core::LogLevel::Error;
    core::Logger::instance().log(mapped, channel != nullptr ? channel : "plugin",
                                 message != nullptr ? message : "");
}

void CW_PLUGIN_CALL hostReportLatency(void*, std::uint32_t) {
    // Latency is read back through PluginModule::latencyFrames(); this hook
    // exists so a plugin can report a change after prepare().
}

const char* CW_PLUGIN_CALL hostReadSetting(void*, const char*) { return nullptr; }
void CW_PLUGIN_CALL hostWriteSetting(void*, const char*, const char*) {}
void CW_PLUGIN_CALL hostPublishEvent(void*, const char*, const char*) {}

std::string safeString(const char* text) { return text != nullptr ? std::string(text) : std::string(); }

} // namespace

struct PluginHost::Library {
    LibraryHandle             handle{nullptr};
    const CwPluginDescriptor* descriptor{nullptr};
    PluginInfo                info;

    ~Library() { closeLibrary(handle); }
};

// ------------------------------------------------------------- PluginModule

PluginModule::PluginModule(CwPluginInstance* instance, PluginInfo info)
    : instance_(instance), info_(std::move(info)) {}

PluginModule::~PluginModule() {
    if (instance_ != nullptr) {
        if (instance_->destroy != nullptr) instance_->destroy(instance_->self);
        delete instance_;
    }
}

void PluginModule::prepare(const dsp::ProcessContext& context) {
    latency_ = info_.latencyFrames;
    channelPointers_.assign(context.channels, nullptr);
    streamPosition_ = 0;
    if (instance_ != nullptr && instance_->prepare != nullptr)
        instance_->prepare(instance_->self, context.sampleRate,
                           static_cast<std::uint32_t>(context.channels),
                           static_cast<std::uint32_t>(context.maxBlockFrames));
}

void PluginModule::reset() {
    streamPosition_ = 0;
    if (instance_ != nullptr && instance_->reset != nullptr) instance_->reset(instance_->self);
}

void PluginModule::process(dsp::AudioBufferView& buffer) {
    if (instance_ == nullptr || instance_->process == nullptr) return;

    if (channelPointers_.size() < buffer.channels()) channelPointers_.resize(buffer.channels());
    for (core::ChannelIndex c = 0; c < buffer.channels(); ++c)
        channelPointers_[c] = buffer.channel(c);

    CwAudioBlock block{};
    block.channels       = channelPointers_.data();
    block.channelCount   = static_cast<std::uint32_t>(buffer.channels());
    block.frameCount     = static_cast<std::uint32_t>(buffer.frames());
    block.sampleRate     = 0.0;   // set by prepare(); plugins that need it cache it there
    block.streamPosition = streamPosition_;

    instance_->process(instance_->self, &block);
    streamPosition_ += buffer.frames();
}

std::vector<CwParameterInfo> PluginModule::parameters() const {
    std::vector<CwParameterInfo> out;
    if (instance_ == nullptr || instance_->parameterCount == nullptr ||
        instance_->parameterInfo == nullptr)
        return out;

    const auto count = instance_->parameterCount(instance_->self);
    for (std::uint32_t i = 0; i < count; ++i)
        if (const auto* info = instance_->parameterInfo(instance_->self, i)) out.push_back(*info);
    return out;
}

double PluginModule::parameter(std::uint32_t index) const {
    if (instance_ == nullptr || instance_->getParameter == nullptr) return 0.0;
    return instance_->getParameter(instance_->self, index);
}

void PluginModule::setParameter(std::uint32_t index, double value) {
    if (instance_ != nullptr && instance_->setParameter != nullptr)
        instance_->setParameter(instance_->self, index, value);
}

std::string PluginModule::saveState() const {
    if (instance_ == nullptr || instance_->saveState == nullptr) return {};
    const auto size = instance_->saveState(instance_->self, nullptr, 0);
    if (size == 0) return {};
    std::string state(size, '\0');
    instance_->saveState(instance_->self, state.data(), state.size());
    return state;
}

void PluginModule::loadState(const std::string& state) {
    if (instance_ != nullptr && instance_->loadState != nullptr)
        instance_->loadState(instance_->self, state.data(), state.size());
}

// --------------------------------------------------------------- PluginHost

PluginHost::PluginHost(core::EventBus& bus) : bus_(bus) {
    services_.log           = &hostLog;
    services_.publishEvent  = &hostPublishEvent;
    services_.readSetting   = &hostReadSetting;
    services_.writeSetting  = &hostWriteSetting;
    services_.reportLatency = &hostReportLatency;
    services_.host          = this;
}

PluginHost::~PluginHost() { unloadAll(); }

const char* PluginHost::pluginExtension() {
#if defined(_WIN32)
    return ".cwplugin";
#elif defined(__APPLE__)
    return ".cwplugin";
#else
    return ".cwplugin";
#endif
}

std::vector<std::filesystem::path> PluginHost::defaultSearchPaths() {
    const auto paths = core::ApplicationPaths::defaults();
    std::vector<std::filesystem::path> out{ paths.dataDir / "plugins" };

#if defined(_WIN32)
    if (const char* programFiles = std::getenv("ProgramFiles"))
        out.emplace_back(std::filesystem::path(programFiles) / "CarrierWave" / "plugins");
#elif defined(__APPLE__)
    out.emplace_back("/Library/Application Support/CarrierWave/plugins");
#else
    out.emplace_back("/usr/lib/carrierwave/plugins");
    out.emplace_back("/usr/local/lib/carrierwave/plugins");
#endif
    return out;
}

std::size_t PluginHost::scan(const std::filesystem::path& directory) {
    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec)) return 0;

    std::size_t loaded = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory, ec)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() != pluginExtension()) continue;

        auto library  = std::make_unique<Library>();
        library->info.path = entry.path();

        std::string error;
        library->handle = openLibrary(entry.path(), error);
        if (library->handle == nullptr) {
            library->info.error = error;
            CW_LOG_WARN("plugins", "cannot load {}: {}", entry.path().string(), error);
            std::lock_guard lock(mutex_);
            libraries_.push_back(std::move(library));
            continue;
        }

        auto* entryPoint = reinterpret_cast<CwPluginEntryFn>(
            resolveSymbol(library->handle, "cwPluginEntry"));
        if (entryPoint == nullptr) {
            library->info.error = "no cwPluginEntry symbol";
            CW_LOG_WARN("plugins", "{} is not a CarrierWave plugin", entry.path().string());
            std::lock_guard lock(mutex_);
            libraries_.push_back(std::move(library));
            continue;
        }

        const auto* descriptor = entryPoint();
        if (descriptor == nullptr) {
            library->info.error = "entry point returned no descriptor";
            std::lock_guard lock(mutex_);
            libraries_.push_back(std::move(library));
            continue;
        }

        // The ABI check comes before anything else touches the descriptor: a
        // mismatched layout means every field read after this point is garbage.
        if (descriptor->abiVersion != CW_PLUGIN_ABI_VERSION) {
            library->info.error = "ABI version " + std::to_string(descriptor->abiVersion) +
                                  ", host expects " + std::to_string(CW_PLUGIN_ABI_VERSION);
            CW_LOG_WARN("plugins", "{}: {}", entry.path().filename().string(),
                        library->info.error);
            std::lock_guard lock(mutex_);
            libraries_.push_back(std::move(library));
            continue;
        }

        if (descriptor->identifier == nullptr || descriptor->createInstance == nullptr) {
            library->info.error = "descriptor is missing an identifier or factory";
            std::lock_guard lock(mutex_);
            libraries_.push_back(std::move(library));
            continue;
        }

        library->descriptor          = descriptor;
        library->info.kind           = descriptor->kind;
        library->info.identifier     = safeString(descriptor->identifier);
        library->info.displayName    = safeString(descriptor->displayName);
        library->info.vendor         = safeString(descriptor->vendor);
        library->info.version        = safeString(descriptor->version);
        library->info.description    = safeString(descriptor->description);
        library->info.latencyFrames  = descriptor->latencyFrames;
        library->info.loaded         = true;

        if (library->info.displayName.empty()) library->info.displayName = library->info.identifier;

        CW_LOG_INFO("plugins", "loaded {} {} by {} ({})", library->info.displayName,
                    library->info.version, library->info.vendor, library->info.identifier);

        std::lock_guard lock(mutex_);
        libraries_.push_back(std::move(library));
        ++loaded;
    }
    return loaded;
}

std::vector<PluginInfo> PluginHost::available() const {
    std::lock_guard lock(mutex_);
    std::vector<PluginInfo> out;
    out.reserve(libraries_.size());
    for (const auto& library : libraries_) out.push_back(library->info);
    return out;
}

std::optional<PluginInfo> PluginHost::find(const std::string& identifier) const {
    std::lock_guard lock(mutex_);
    for (const auto& library : libraries_)
        if (library->info.loaded && library->info.identifier == identifier) return library->info;
    return std::nullopt;
}

std::unique_ptr<PluginModule> PluginHost::instantiate(const std::string& identifier) {
    std::lock_guard lock(mutex_);
    for (const auto& library : libraries_) {
        if (!library->info.loaded || library->info.identifier != identifier) continue;

        auto* instance = library->descriptor->createInstance(&services_);
        if (instance == nullptr) {
            CW_LOG_ERROR("plugins", "{} failed to create an instance", identifier);
            return nullptr;
        }
        return std::make_unique<PluginModule>(instance, library->info);
    }
    CW_LOG_WARN("plugins", "no plugin with identifier '{}'", identifier);
    return nullptr;
}

void PluginHost::unloadAll() {
    std::lock_guard lock(mutex_);
    libraries_.clear();
}

} // namespace cw::engine
