// CarrierWave Broadcast Suite - Type-safe application event bus
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cw::core {

/// RAII handle returned by EventBus::subscribe(). Unsubscribes on destruction.
class Subscription {
public:
    Subscription() = default;
    Subscription(std::weak_ptr<void> owner, std::function<void()> cancel)
        : owner_(std::move(owner)), cancel_(std::move(cancel)) {}

    Subscription(const Subscription&)            = delete;
    Subscription& operator=(const Subscription&) = delete;

    Subscription(Subscription&& other) noexcept { moveFrom(std::move(other)); }
    Subscription& operator=(Subscription&& other) noexcept {
        if (this != &other) { reset(); moveFrom(std::move(other)); }
        return *this;
    }
    ~Subscription() { reset(); }

    void reset() noexcept {
        if (cancel_ && !owner_.expired()) {
            try { cancel_(); } catch (...) { /* teardown must never throw */ }
        }
        cancel_ = nullptr;
        owner_.reset();
    }

    [[nodiscard]] bool active() const noexcept { return static_cast<bool>(cancel_); }

private:
    void moveFrom(Subscription&& o) noexcept {
        owner_  = std::move(o.owner_);
        cancel_ = std::move(o.cancel_);
        o.cancel_ = nullptr;
    }
    std::weak_ptr<void>   owner_;
    std::function<void()> cancel_;
};

/// Thread-safe publish/subscribe bus.
///
/// Two delivery modes:
///  * publish()  - synchronous, on the calling thread. Never call from the audio thread.
///  * post()     - enqueues a copy; delivered when pump() runs on the UI/worker thread.
///                 post() takes no locks beyond a single mutex acquisition and allocates,
///                 so it is safe for I/O threads but still not for the audio callback.
///                 The audio thread communicates via lock-free SPSC rings (see RingBuffer).
class EventBus {
public:
    EventBus() : life_(std::make_shared<int>(0)) {}
    ~EventBus() = default;

    EventBus(const EventBus&)            = delete;
    EventBus& operator=(const EventBus&) = delete;

    template <typename Event, typename Handler>
    [[nodiscard]] Subscription subscribe(Handler&& handler) {
        static_assert(std::is_invocable_v<Handler, const Event&>,
                      "Handler must be callable as void(const Event&)");
        const auto key = std::type_index(typeid(Event));
        const auto id  = nextId_.fetch_add(1, std::memory_order_relaxed);

        auto slot = std::make_shared<Slot>();
        slot->id = id;
        slot->fn = [h = std::forward<Handler>(handler)](const void* payload) {
            h(*static_cast<const Event*>(payload));
        };

        {
            std::unique_lock lock(mutex_);
            channels_[key].push_back(std::move(slot));
        }
        return Subscription(life_, [this, key, id] { unsubscribe(key, id); });
    }

    template <typename Event>
    void publish(const Event& event) const {
        const auto key = std::type_index(typeid(Event));
        std::vector<std::shared_ptr<Slot>> snapshot;
        {
            std::shared_lock lock(mutex_);
            auto it = channels_.find(key);
            if (it == channels_.end()) return;
            snapshot = it->second;
        }
        for (const auto& slot : snapshot) {
            if (slot->alive.load(std::memory_order_acquire)) slot->fn(&event);
        }
    }

    template <typename Event>
    void post(Event event) {
        auto boxed = std::make_shared<Event>(std::move(event));
        std::lock_guard lock(queueMutex_);
        queue_.emplace_back([this, boxed] { publish(*boxed); });
    }

    /// Drains queued events. Returns the number dispatched.
    std::size_t pump(std::size_t maxEvents = 0) {
        std::deque<std::function<void()>> batch;
        {
            std::lock_guard lock(queueMutex_);
            if (maxEvents == 0 || queue_.size() <= maxEvents) {
                batch.swap(queue_);
            } else {
                for (std::size_t i = 0; i < maxEvents; ++i) {
                    batch.push_back(std::move(queue_.front()));
                    queue_.pop_front();
                }
            }
        }
        for (auto& fn : batch) fn();
        return batch.size();
    }

    [[nodiscard]] std::size_t pending() const {
        std::lock_guard lock(queueMutex_);
        return queue_.size();
    }

    [[nodiscard]] std::size_t subscriberCount() const {
        std::shared_lock lock(mutex_);
        std::size_t n = 0;
        for (const auto& [key, slots] : channels_) n += slots.size();
        return n;
    }

private:
    struct Slot {
        std::uint64_t                      id{};
        std::atomic<bool>                  alive{true};
        std::function<void(const void*)>   fn;
    };

    void unsubscribe(std::type_index key, std::uint64_t id) {
        std::unique_lock lock(mutex_);
        auto it = channels_.find(key);
        if (it == channels_.end()) return;
        auto& slots = it->second;
        auto  pos   = std::find_if(slots.begin(), slots.end(),
                                   [id](const auto& s) { return s->id == id; });
        if (pos != slots.end()) {
            (*pos)->alive.store(false, std::memory_order_release);
            slots.erase(pos);
        }
        if (slots.empty()) channels_.erase(it);
    }

    mutable std::shared_mutex mutex_;
    mutable std::mutex        queueMutex_;
    std::unordered_map<std::type_index, std::vector<std::shared_ptr<Slot>>> channels_;
    std::deque<std::function<void()>> queue_;
    std::atomic<std::uint64_t>        nextId_{1};
    std::shared_ptr<int>              life_;
};

} // namespace cw::core
