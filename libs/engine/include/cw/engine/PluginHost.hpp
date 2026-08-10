// CarrierWave Engine - plugin discovery, loading and hosting
#pragma once

#include "cw/core/EventBus.hpp"
#include "cw/dsp/DspChain.hpp"
#include "cw/sdk/Plugin.h"

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cw::engine {

/// Metadata about a plugin that has been discovered on disk.
struct PluginInfo {
    std::filesystem::path path;
    CwPluginKind kind{CwPluginKind_Dsp};
    std::string  identifier;
    std::string  displayName;
    std::string  vendor;
    std::string  version;
    std::string  description;
    std::uint32_t latencyFrames{0};
    bool         loaded{false};
    std::string  error;
};

/// A live plugin instance wrapped as a DSP chain module, so a third-party
/// plugin sits in the air chain exactly like a built-in processor.
class PluginModule final : public dsp::IDspModule {
public:
    PluginModule(CwPluginInstance* instance, PluginInfo info);
    ~PluginModule() override;

    PluginModule(const PluginModule&)            = delete;
    PluginModule& operator=(const PluginModule&) = delete;

    void prepare(const dsp::ProcessContext& context) override;
    void reset() override;
    void process(dsp::AudioBufferView& buffer) override;

    [[nodiscard]] std::string identifier() const override { return info_.identifier; }
    [[nodiscard]] std::string displayName() const override { return info_.displayName; }
    [[nodiscard]] core::FrameCount latencyFrames() const override { return latency_; }

    [[nodiscard]] const PluginInfo& info() const noexcept { return info_; }

    [[nodiscard]] std::vector<CwParameterInfo> parameters() const;
    [[nodiscard]] double parameter(std::uint32_t index) const;
    void setParameter(std::uint32_t index, double value);

    [[nodiscard]] std::string saveState() const;
    void loadState(const std::string& state);

private:
    CwPluginInstance*   instance_{nullptr};
    PluginInfo          info_;
    core::FrameCount    latency_{0};
    std::vector<float*> channelPointers_;
    std::uint64_t       streamPosition_{0};
};

/// Loads plugins from a directory and hands out instances.
///
/// Plugins are third-party native code loaded into a process that must stay on
/// air, so the host is defensive: the ABI version is checked before anything
/// else, a descriptor missing required fields is rejected, and a library that
/// fails to load is recorded with its error rather than aborting the scan.
class PluginHost {
public:
    explicit PluginHost(core::EventBus& bus);
    ~PluginHost();

    PluginHost(const PluginHost&)            = delete;
    PluginHost& operator=(const PluginHost&) = delete;

    /// Scans a directory for plugin libraries. Returns the number loaded.
    /// Never throws: a broken plugin must not stop the others from loading.
    std::size_t scan(const std::filesystem::path& directory);

    /// Default search locations for the current platform.
    [[nodiscard]] static std::vector<std::filesystem::path> defaultSearchPaths();

    [[nodiscard]] std::vector<PluginInfo> available() const;
    [[nodiscard]] std::optional<PluginInfo> find(const std::string& identifier) const;

    /// Instantiates a plugin by identifier. Returns nullptr when unknown.
    [[nodiscard]] std::unique_ptr<PluginModule> instantiate(const std::string& identifier);

    void unloadAll();

    /// File extension the host looks for on this platform.
    [[nodiscard]] static const char* pluginExtension();

private:
    struct Library;

    core::EventBus&                       bus_;
    mutable std::mutex                    mutex_;
    std::vector<std::unique_ptr<Library>> libraries_;
    CwHostServices                        services_{};
};

} // namespace cw::engine
