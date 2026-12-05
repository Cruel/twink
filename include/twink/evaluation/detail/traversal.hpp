// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#pragma once

#include <optional>
#include <twink/evaluation/detail/playback_schedule.hpp>
#include <twink/evaluation/playback_traversal.hpp>

namespace twink::evaluation::detail {

enum class TraversalKind { Marker, Repeated, Turn };
struct TraversalObservation {
    TraversalKind kind;
    MarkerCrossing crossing;
};

// Selected logical iterations supplement a coordinate query for stateful
// transport. Coordinate-only callers leave this absent.
struct TraversalSides {
    std::uint64_t from;
    std::uint64_t to;
};

// Shared allocation-free preflight and emission for coordinate-only and
// side-aware traversal. A selected departure side excludes only observations
// already visited; a selected destination side bounds the arriving iteration.
class TraversalPlan {
public:
    static Result<TraversalPlan> prepare(const MarkerTrack&, PlaybackPolicy, TraversalQuery,
        bool lifecycle, std::optional<TraversalSides> sides = {}) noexcept;

    std::size_t count() const noexcept { return count_; }
    using Sink = void (*)(void*, const TraversalObservation&) noexcept;
    void emit(void* context, Sink sink) const noexcept;

private:
    // A stream consists of a fixed offset in every eligible iteration (or
    // every other iteration for ping-pong). Count by division, never by walking.
    bool add_stream(std::uint64_t offset, std::uint64_t first, std::uint64_t last,
                    unsigned stride, unsigned parity, std::size_t multiplicity = 1) noexcept;
    bool add_count(std::uint64_t iterations, std::size_t markers_per_iteration,
                   std::uint64_t first, std::uint64_t last) noexcept;
    bool add_regular_markers(std::size_t begin, std::size_t end,
                             unsigned stride, unsigned parity) noexcept;
    bool contains(std::uint64_t at) const noexcept { return at >= low_ && at <= high_; }

    PlaybackSchedule schedule_{};
    const std::vector<Marker>* markers_ = nullptr;
    std::size_t marker_first_ = 0, marker_last_ = 0;
    Direction orientation_ = Direction::Forward;
    bool advancing_ = true, lifecycle_ = false;
    std::uint64_t low_ = 1, high_ = 0, min_iteration_ = 0, max_iteration_ = 0;
    std::uint64_t first_ = std::numeric_limits<std::uint64_t>::max(), last_ = 0;
    std::size_t count_ = 0;
};

} // namespace twink::evaluation::detail
