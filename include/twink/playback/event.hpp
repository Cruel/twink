// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <limits>

#include <twink/evaluation/playback_traversal.hpp>
#include <twink/math/error.hpp>

namespace twink {
namespace detail { class DispatchQueue; }

enum class EventKind { Started, Updated, Paused, Resumed, Reversed, Completed, Cancelled, Repeated, Marker };
enum class CompletionReason { None, Natural, Forced };
enum class EventDelivery { CollectOnly, Dispatch, DispatchOnly };

namespace detail {
inline bool valid_delivery(EventDelivery mode) noexcept {
    return mode == EventDelivery::CollectOnly || mode == EventDelivery::Dispatch ||
           mode == EventDelivery::DispatchOnly;
}
inline bool collects_events(EventDelivery mode) noexcept { return mode != EventDelivery::DispatchOnly; }
inline bool dispatches_events(EventDelivery mode) noexcept { return mode != EventDelivery::CollectOnly; }
template <typename Buffer>
Error validate_event_output(Buffer output) noexcept {
    if (!valid_delivery(output.delivery))
        return {ErrorCode::InvalidArgument, "Invalid Event delivery mode."};
    if (!collects_events(output.delivery) && (output.data || output.capacity))
        return {ErrorCode::InvalidArgument, "Dispatch-only mode requires no collection storage."};
    if (output.capacity && !output.data)
        return {ErrorCode::InvalidArgument, "Event storage must hold the supplied capacity."};
    return {};
}
template <typename Buffer>
std::size_t collection_capacity(Buffer output) noexcept {
    return collects_events(output.delivery) ? output.capacity : std::numeric_limits<std::size_t>::max();
}
} // namespace detail

struct Event {
    EventKind kind = EventKind::Started;
    evaluation::MappedTime position{};
    CompletionReason completion = CompletionReason::None;
    // Non-null only for Marker Events. Owned by the retained Marker snapshot.
    const Marker* marker = nullptr;
    // Exact signed transport coordinate of the observation. Boundary/Marker
    // events occur at canonical whole ticks; lifecycle events retain carry.
    ScaledCoordinate coordinate{};
    // Keep the immutable Marker/payload alive even if a callback releases its Player.
    MarkerTrack marker_owner{};
};

// Caller-owned writable storage (except in dispatch-only mode). Only the first
// EventBatch::size() entries are valid on success. On error every entry is unchanged.
struct EventBuffer {
    Event* data = nullptr;
    std::size_t capacity = 0;
    EventDelivery delivery = EventDelivery::CollectOnly;
    static EventBuffer dispatch_only() noexcept { return {nullptr, 0, EventDelivery::DispatchOnly}; }
};

class EventBatch {
public:
    explicit operator bool() const noexcept { return error_.ok(); }
    // Number of committed Events, including in dispatch-only mode.
    std::size_t size() const noexcept { return error_.ok() ? count_ : 0; }
    const Error& error() const noexcept { return error_; }
    // Populated on success and on EventCapacityExceeded.
    std::size_t required_capacity() const noexcept { return count_; }

private:
    template <typename> friend class Player;
    friend class Manager;
    friend class detail::DispatchQueue;

    explicit EventBatch(std::size_t count, Error error = {}) noexcept
        : count_(count), error_(error) {}

    std::size_t count_;
    Error error_;
};

} // namespace twink
