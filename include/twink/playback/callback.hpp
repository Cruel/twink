// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include <twink/playback/event.hpp>

namespace twink {
namespace detail {

using EventCallback = std::function<void(const Event&)>;

struct CallbackSlot {
    std::uint64_t serial;
    std::optional<EventKind> kind;
    bool once;
    std::shared_ptr<EventCallback> callback;
};

struct CallbackState {
    std::vector<std::shared_ptr<CallbackSlot>> slots;
    std::uint64_t last_serial = 0;
    bool alive = true;
    bool delivering = false;

    void prune() noexcept {
        slots.erase(std::remove_if(slots.begin(), slots.end(),
            [](const auto& slot) { return !slot->callback; }), slots.end());
    }

    void deliver(const Event& event, std::uint64_t cutoff) noexcept {
        delivering = true;
        for (std::size_t i = 0; alive && i < slots.size(); ++i) {
            auto slot = slots[i];
            if (slot->serial > cutoff) break;
            if (!slot->callback || (slot->kind && *slot->kind != event.kind)) continue;
            // Keep the currently executing callable alive across unsubscribe,
            // one-off consumption, or destruction of its publisher.
            auto callback = slot->callback;
            if (slot->once) slot->callback.reset();
            (*callback)(event);
        }
        delivering = false;
        prune();
    }
};

class CallbackSource;

} // namespace detail

// Move-only RAII connection. It never owns the publisher or the callback.
// Destruction/disconnect suppresses future invocations, even during delivery.
class Subscription {
public:
    Subscription() = default;
    Subscription(const Subscription&) = delete;
    Subscription& operator=(const Subscription&) = delete;
    Subscription(Subscription&& other) noexcept : slot_(std::move(other.slot_)) {}
    Subscription& operator=(Subscription&& other) noexcept {
        if (this != &other) {
            disconnect();
            slot_ = std::move(other.slot_);
        }
        return *this;
    }
    ~Subscription() { disconnect(); }

    bool connected() const noexcept {
        const auto slot = slot_.lock();
        return slot && static_cast<bool>(slot->callback);
    }

    void disconnect() noexcept {
        if (const auto slot = slot_.lock()) slot->callback.reset();
        slot_.reset();
    }

private:
    friend class detail::CallbackSource;
    explicit Subscription(const std::shared_ptr<detail::CallbackSlot>& slot) noexcept : slot_(slot) {}
    std::weak_ptr<detail::CallbackSlot> slot_;
};

namespace detail {

// Owned by one playback instance. Registration identity follows Player moves
// and Manager Retarget, but not independent Players sharing a definition.
class CallbackSource {
public:
    CallbackSource() = default;
    CallbackSource(const CallbackSource&) = delete;
    CallbackSource& operator=(const CallbackSource&) = delete;
    CallbackSource(CallbackSource&& other) noexcept : state_(std::move(other.state_)) {}
    CallbackSource& operator=(CallbackSource&& other) noexcept {
        if (this != &other) {
            close();
            state_ = std::move(other.state_);
        }
        return *this;
    }
    ~CallbackSource() { close(); }

    template <typename Fn>
    Result<Subscription> subscribe(std::optional<EventKind> kind, Fn fn) {
        auto added = add(kind, false, std::move(fn));
        if (!added) return Result<Subscription>::err(added.error());
        return Result<Subscription>::ok(Subscription(added.value()));
    }

    template <typename Fn>
    Result<void> once(std::optional<EventKind> kind, Fn fn) {
        auto added = add(kind, true, std::move(fn));
        return added ? Result<void>::ok() : Result<void>::err(added.error());
    }

    const std::shared_ptr<CallbackState>& state() const noexcept { return state_; }

private:
    template <typename Fn>
    Result<std::shared_ptr<CallbackSlot>> add(std::optional<EventKind> kind, bool once, Fn fn) {
        using R = Result<std::shared_ptr<CallbackSlot>>;
        if constexpr (std::is_pointer_v<Fn> || std::is_member_pointer_v<Fn>) {
            if (!fn) return R::err(ErrorCode::InvalidArgument, "Empty callback.");
        } else if constexpr (std::is_same_v<Fn, EventCallback>) {
            if (!fn) return R::err(ErrorCode::InvalidArgument, "Empty callback.");
        }
        if (kind && (*kind < EventKind::Started || *kind > EventKind::Marker))
            return R::err(ErrorCode::InvalidArgument, "Unknown Event kind.");
        if (!state_) state_ = std::make_shared<CallbackState>();
        if (state_->last_serial == std::numeric_limits<std::uint64_t>::max())
            return R::err(ErrorCode::InvalidHandle, "Callback registration identity exhausted.");
        if (!state_->delivering) state_->prune();
        auto owned = std::make_shared<Fn>(std::move(fn));
        auto callable = std::make_shared<EventCallback>([owned = std::move(owned)](const Event& event) noexcept {
            if constexpr (std::is_invocable_v<Fn&, const Event&>) std::invoke(*owned, event);
            else std::invoke(*owned);
        });
        auto slot = std::make_shared<CallbackSlot>(CallbackSlot{++state_->last_serial, kind, once, std::move(callable)});
        state_->slots.push_back(slot);
        return R::ok(std::move(slot));
    }

    void close() noexcept {
        if (state_) {
            auto state = std::move(state_);
            state->alive = false;
            auto slots = std::move(state->slots);
            state->slots.clear();
            for (auto& slot : slots) slot->callback.reset();
        }
    }

    std::shared_ptr<CallbackState> state_;
};

// A bounded FIFO of copied committed Events. Its capacity is a budget for
// the entire dispatch cascade, not just undelivered entries; consumed slots
// aren't reused until the outer dispatch returns. No recursion or unbounded
// callback-driven Event generation. Entries borrow weak publisher identity.
class DispatchQueue {
public:
    DispatchQueue() = default;
    DispatchQueue(const DispatchQueue&) = delete;
    DispatchQueue& operator=(const DispatchQueue&) = delete;
    DispatchQueue(DispatchQueue&& other) noexcept { *this = std::move(other); }
    DispatchQueue& operator=(DispatchQueue&& other) noexcept {
        if (this != &other) {
            pending_ = std::move(other.pending_);
            capacity_ = std::exchange(other.capacity_, 0);
            active_ = std::exchange(other.active_, false);
            protected_begin_ = std::exchange(other.protected_begin_, nullptr);
            protected_end_ = std::exchange(other.protected_end_, nullptr);
        }
        return *this;
    }
    bool active() const noexcept { return active_; }

    Result<void> reserve(std::size_t capacity) {
        if (active_) return Result<void>::err(ErrorCode::InvalidArgument, "Cannot resize active dispatch storage.");
        if (capacity > pending_.max_size())
            return Result<void>::err(ErrorCode::EventCountOverflow, "Dispatch capacity is unrepresentable.");
        pending_.reserve(capacity);
        capacity_ = capacity;
        return Result<void>::ok();
    }

    EventBatch check(std::size_t count) const noexcept {
        if (count > std::numeric_limits<std::size_t>::max() - pending_.size())
            return EventBatch(0, {ErrorCode::EventCountOverflow, "Dispatch Event count overflow."});
        const auto required = pending_.size() + count;
        if (required > capacity_)
            return EventBatch(required, {ErrorCode::EventCapacityExceeded, "Dispatch storage is too small."});
        return EventBatch(count);
    }

    void append(const Event& event, const CallbackSource& source) noexcept {
        const auto& state = source.state();
        pending_.push_back({event, state, state ? state->last_serial : 0});
    }

    // The outer operation's already published batch cannot be overwritten
    // by a nested command. Use separate storage or dispatch-only commands.
    template <typename Buffer>
    Error validate_collection(Buffer output) const noexcept {
        if (!active_ || !protected_begin_ || !output.data || !output.capacity) return {};
        const std::less<const void*> before;
        if (before(output.data, protected_end_) && before(protected_begin_, output.data + output.capacity))
            return {ErrorCode::InvalidArgument, "Collection storage overlaps the active dispatch batch."};
        return {};
    }

    template <typename Buffer>
    void drain(Buffer output, std::size_t count) noexcept {
        if (active_ || pending_.empty()) return;
        if (output.data && count) {
            protected_begin_ = output.data;
            protected_end_ = output.data + count;
        }
        active_ = true;
        for (std::size_t i = 0; i < pending_.size(); ++i) {
            // Callback commands may append, unsubscribe, or destroy publishers.
            const auto item = pending_[i];
            if (auto state = item.source.lock(); state && state->alive)
                state->deliver(item.event, item.cutoff);
        }
        pending_.clear();
        protected_begin_ = protected_end_ = nullptr;
        active_ = false;
    }

private:
    struct Pending {
        Event event;
        std::weak_ptr<CallbackState> source;
        std::uint64_t cutoff;
    };
    std::vector<Pending> pending_;
    std::size_t capacity_ = 0;
    bool active_ = false;
    const void* protected_begin_ = nullptr;
    const void* protected_end_ = nullptr;
};

inline Error callback_busy_error() noexcept {
    return {ErrorCode::InvalidArgument, "Playback mutation during evaluation, Binding application or recursive dispatch."};
}

class PlaybackMutationGuard {
public:
    explicit PlaybackMutationGuard(bool& busy) noexcept : busy_(busy) { busy_ = true; }
    ~PlaybackMutationGuard() { release(); }
    PlaybackMutationGuard(const PlaybackMutationGuard&) = delete;
    PlaybackMutationGuard& operator=(const PlaybackMutationGuard&) = delete;
    void release() noexcept {
        if (held_) { busy_ = false; held_ = false; }
    }
private:
    bool& busy_;
    bool held_ = true;
};

} // namespace detail
} // namespace twink
