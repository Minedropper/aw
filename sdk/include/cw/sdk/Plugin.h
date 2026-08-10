// CarrierWave Plugin SDK
//
// Plugins are shared libraries that export a single C entry point. The ABI is
// deliberately C so that plugins built with a different compiler or standard
// library still load safely; the C++ helpers below are header-only sugar on top.
//
//   extern "C" CW_PLUGIN_EXPORT const CwPluginDescriptor* cwPluginEntry(void);
//
#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#  define CW_PLUGIN_EXPORT __declspec(dllexport)
#  define CW_PLUGIN_CALL   __cdecl
#else
#  define CW_PLUGIN_EXPORT __attribute__((visibility("default")))
#  define CW_PLUGIN_CALL
#endif

#define CW_PLUGIN_ABI_VERSION 1

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CwPluginKind {
    CwPluginKind_Dsp        = 0,   /* audio processing module            */
    CwPluginKind_Source     = 1,   /* input device or network receiver   */
    CwPluginKind_Encoder    = 2,   /* streaming codec / delivery target  */
    CwPluginKind_Metadata   = 3,   /* now-playing exporters, RDS, HD     */
    CwPluginKind_Controller = 4,   /* hardware surfaces, MIDI, Stream Deck */
    CwPluginKind_Automation = 5,   /* scheduling and selection strategies */
    CwPluginKind_Theme      = 6    /* UI theme package                   */
} CwPluginKind;

typedef struct CwAudioBlock {
    float**       channels;      /* planar, channelCount pointers        */
    std::uint32_t channelCount;
    std::uint32_t frameCount;
    double        sampleRate;
    std::uint64_t streamPosition;
} CwAudioBlock;

typedef struct CwParameterInfo {
    const char* identifier;
    const char* displayName;
    const char* unit;
    double      minimum;
    double      maximum;
    double      defaultValue;
    std::int32_t stepped;        /* non-zero for discrete parameters     */
} CwParameterInfo;

/* Services the host offers to plugins. Never call these from the audio thread
 * unless the comment says otherwise. */
typedef struct CwHostServices {
    void  (CW_PLUGIN_CALL *log)(void* host, std::int32_t level, const char* channel, const char* message);
    void  (CW_PLUGIN_CALL *publishEvent)(void* host, const char* topic, const char* jsonPayload);
    const char* (CW_PLUGIN_CALL *readSetting)(void* host, const char* key);
    void  (CW_PLUGIN_CALL *writeSetting)(void* host, const char* key, const char* value);
    /* Audio-thread safe: reports processing latency so the host can compensate. */
    void  (CW_PLUGIN_CALL *reportLatency)(void* host, std::uint32_t frames);
    void* host;
} CwHostServices;

typedef struct CwPluginInstance {
    void* self;

    void (CW_PLUGIN_CALL *prepare)(void* self, double sampleRate, std::uint32_t channels,
                                   std::uint32_t maxFrames);
    void (CW_PLUGIN_CALL *reset)(void* self);
    void (CW_PLUGIN_CALL *process)(void* self, CwAudioBlock* block);
    void (CW_PLUGIN_CALL *destroy)(void* self);

    std::uint32_t (CW_PLUGIN_CALL *parameterCount)(void* self);
    const CwParameterInfo* (CW_PLUGIN_CALL *parameterInfo)(void* self, std::uint32_t index);
    double (CW_PLUGIN_CALL *getParameter)(void* self, std::uint32_t index);
    void   (CW_PLUGIN_CALL *setParameter)(void* self, std::uint32_t index, double value);

    /* Opaque state blob for presets and session restore. */
    std::size_t (CW_PLUGIN_CALL *saveState)(void* self, void* buffer, std::size_t capacity);
    void        (CW_PLUGIN_CALL *loadState)(void* self, const void* buffer, std::size_t size);
} CwPluginInstance;

typedef struct CwPluginDescriptor {
    std::int32_t abiVersion;      /* must equal CW_PLUGIN_ABI_VERSION    */
    CwPluginKind kind;
    const char*  identifier;      /* reverse-DNS, e.g. "com.acme.tilt-eq" */
    const char*  displayName;
    const char*  vendor;
    const char*  version;
    const char*  description;
    std::uint32_t latencyFrames;

    CwPluginInstance* (CW_PLUGIN_CALL *createInstance)(const CwHostServices* services);
} CwPluginDescriptor;

typedef const CwPluginDescriptor* (CW_PLUGIN_CALL *CwPluginEntryFn)(void);

#ifdef __cplusplus
} /* extern "C" */

#include <string>
#include <vector>

namespace cw::sdk {

/// Base class that hides the C ABI. Derive, implement, and register with
/// CW_REGISTER_PLUGIN; the macro generates the exported entry point.
class PluginBase {
public:
    virtual ~PluginBase() = default;

    virtual void prepare(double sampleRate, std::uint32_t channels, std::uint32_t maxFrames) = 0;
    virtual void reset() {}
    virtual void process(CwAudioBlock& block) = 0;

    [[nodiscard]] virtual std::vector<CwParameterInfo> parameters() const { return {}; }
    [[nodiscard]] virtual double parameter(std::uint32_t) const { return 0.0; }
    virtual void setParameter(std::uint32_t, double) {}

    [[nodiscard]] virtual std::string saveState() const { return {}; }
    virtual void loadState(const std::string&) {}

    void setHost(const CwHostServices* services) { host_ = services; }

protected:
    void log(int level, const char* channel, const std::string& message) const {
        if (host_ != nullptr && host_->log != nullptr)
            host_->log(host_->host, level, channel, message.c_str());
    }
    const CwHostServices* host_{nullptr};
};

namespace detail {

template <typename T>
CwPluginInstance* makeInstance(const CwHostServices* services) {
    auto* plugin   = new T();
    plugin->setHost(services);
    auto* instance = new CwPluginInstance{};
    instance->self = plugin;

    instance->prepare = [](void* self, double sr, std::uint32_t ch, std::uint32_t frames) {
        static_cast<T*>(self)->prepare(sr, ch, frames);
    };
    instance->reset   = [](void* self) { static_cast<T*>(self)->reset(); };
    instance->process = [](void* self, CwAudioBlock* block) {
        if (block != nullptr) static_cast<T*>(self)->process(*block);
    };
    instance->destroy = [](void* self) { delete static_cast<T*>(self); };

    instance->parameterCount = [](void* self) -> std::uint32_t {
        return static_cast<std::uint32_t>(static_cast<T*>(self)->parameters().size());
    };
    instance->parameterInfo = [](void* self, std::uint32_t index) -> const CwParameterInfo* {
        static thread_local std::vector<CwParameterInfo> cache;
        cache = static_cast<T*>(self)->parameters();
        return index < cache.size() ? &cache[index] : nullptr;
    };
    instance->getParameter = [](void* self, std::uint32_t index) {
        return static_cast<T*>(self)->parameter(index);
    };
    instance->setParameter = [](void* self, std::uint32_t index, double value) {
        static_cast<T*>(self)->setParameter(index, value);
    };
    instance->saveState = [](void* self, void* buffer, std::size_t capacity) -> std::size_t {
        const auto state = static_cast<T*>(self)->saveState();
        if (buffer != nullptr && capacity >= state.size())
            std::copy(state.begin(), state.end(), static_cast<char*>(buffer));
        return state.size();
    };
    instance->loadState = [](void* self, const void* buffer, std::size_t size) {
        static_cast<T*>(self)->loadState(std::string(static_cast<const char*>(buffer), size));
    };
    return instance;
}

} // namespace detail
} // namespace cw::sdk

/// Generates the exported plugin entry point.
#define CW_REGISTER_PLUGIN(Type, KindValue, Identifier, DisplayName, Vendor, Version, Description) \
    extern "C" CW_PLUGIN_EXPORT const CwPluginDescriptor* CW_PLUGIN_CALL cwPluginEntry(void) {     \
        static const CwPluginDescriptor descriptor{                                               \
            CW_PLUGIN_ABI_VERSION, KindValue, Identifier, DisplayName, Vendor, Version,           \
            Description, 0, &::cw::sdk::detail::makeInstance<Type> };                             \
        return &descriptor;                                                                       \
    }

#endif /* __cplusplus */
