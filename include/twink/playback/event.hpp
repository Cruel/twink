// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>

#include <twink/evaluation/playback_traversal.hpp>
#include <twink/math/error.hpp>

namespace twink {

enum class EventKind { Started, Updated, Paused, Resumed, Reversed, Completed, Cancelled, Repeated, Marker };
enum class CompletionReason { None, Natural, Forced };

struct Event {
    EventKind kind = EventKind::Started;
    evaluation::MappedTime position{};
    CompletionReason completion = CompletionReason::None;
    // Non-null only for Marker Events. Borrowed from the retained definition.
    const Marker* marker = nullptr;
    // Exact signed transport coordinate of the observation. Boundary/Marker
    // events occur at canonical whole ticks; lifecycle events retain carry.
    ScaledCoordinate coordinate{};
};

// Caller-owned writable storage. Only the first EventBatch::size() entries are
// part of the successful batch. On error every entry is left as it was.
struct EventBuffer {
    Event* data = nullptr;
    std::size_t capacity = 0;
};

class EventBatch {
public:
    explicit operator bool() const noexcept { return error_.ok(); }
    std::size_t size() const noexcept { return error_.ok() ? count_ : 0; }
    const Error& error() const noexcept { return error_; }
    // Populated on success and on EventCapacityExceeded.
    std::size_t required_capacity() const noexcept { return count_; }

private:
    template <typename> friend class Player;
    friend class Manager;

    explicit EventBatch(std::size_t count, Error error = {}) noexcept
        : count_(count), error_(error) {}

    std::size_t count_;
    Error error_;
};

} // namespace twink
