// CarrierWave Broadcast Suite - Dependency injection container
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <utility>

namespace cw::core {

class ServiceResolutionError : public std::runtime_error {
public:
    explicit ServiceResolutionError(const std::string& what) : std::runtime_error(what) {}
};

/// Minimal, thread-safe DI container supporting singleton and transient lifetimes.
/// Interfaces are registered by their abstract type; construction order is resolved
/// lazily so wiring code can be declared in any order.
class ServiceContainer {
public:
    ServiceContainer() = default;
    ServiceContainer(const ServiceContainer&)            = delete;
    ServiceContainer& operator=(const ServiceContainer&) = delete;

    /// Register an already-constructed singleton instance.
    template <typename Interface>
    void addSingleton(std::shared_ptr<Interface> instance) {
        std::lock_guard lock(mutex_);
        registry_[std::type_index(typeid(Interface))] =
            Entry{ .instance = std::static_pointer_cast<void>(std::move(instance)),
                   .factory  = nullptr,
                   .singleton = true };
    }

    /// Register a lazily-constructed singleton.
    template <typename Interface, typename Factory>
    void addSingletonFactory(Factory&& factory) {
        std::lock_guard lock(mutex_);
        registry_[std::type_index(typeid(Interface))] =
            Entry{ .instance = nullptr,
                   .factory  = [f = std::forward<Factory>(factory)](ServiceContainer& c) {
                       return std::static_pointer_cast<void>(f(c));
                   },
                   .singleton = true };
    }

    /// Register a transient: a fresh instance per resolve().
    template <typename Interface, typename Factory>
    void addTransient(Factory&& factory) {
        std::lock_guard lock(mutex_);
        registry_[std::type_index(typeid(Interface))] =
            Entry{ .instance = nullptr,
                   .factory  = [f = std::forward<Factory>(factory)](ServiceContainer& c) {
                       return std::static_pointer_cast<void>(f(c));
                   },
                   .singleton = false };
    }

    template <typename Interface>
    [[nodiscard]] std::shared_ptr<Interface> tryResolve() {
        std::unique_lock lock(mutex_);
        auto it = registry_.find(std::type_index(typeid(Interface)));
        if (it == registry_.end()) return nullptr;

        Entry& entry = it->second;
        if (entry.singleton && entry.instance)
            return std::static_pointer_cast<Interface>(entry.instance);

        if (!entry.factory) return nullptr;

        auto factory   = entry.factory;
        bool singleton = entry.singleton;
        lock.unlock();                        // factories may resolve dependencies
        auto produced = factory(*this);
        lock.lock();

        if (singleton) {
            auto& slot = registry_[std::type_index(typeid(Interface))];
            if (!slot.instance) slot.instance = produced;
            return std::static_pointer_cast<Interface>(slot.instance);
        }
        return std::static_pointer_cast<Interface>(produced);
    }

    template <typename Interface>
    [[nodiscard]] std::shared_ptr<Interface> resolve() {
        if (auto ptr = tryResolve<Interface>()) return ptr;
        throw ServiceResolutionError(std::string("unresolved service: ") + typeid(Interface).name());
    }

    template <typename Interface>
    [[nodiscard]] bool contains() const {
        std::lock_guard lock(mutex_);
        return registry_.contains(std::type_index(typeid(Interface)));
    }

    void clear() {
        std::lock_guard lock(mutex_);
        registry_.clear();
    }

private:
    struct Entry {
        std::shared_ptr<void>                                          instance;
        std::function<std::shared_ptr<void>(ServiceContainer&)>        factory;
        bool                                                           singleton{true};
    };

    mutable std::recursive_mutex mutex_;
    std::unordered_map<std::type_index, Entry> registry_;
};

} // namespace cw::core
