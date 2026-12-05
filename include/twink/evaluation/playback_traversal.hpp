// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#pragma once

#include <cstddef>
#include <twink/evaluation/marker.hpp>
#include <twink/evaluation/playback_time.hpp>

namespace twink::evaluation {

struct TraversalQuery {
    ScaledCoordinate from{};
    ScaledCoordinate to{};
    Direction orientation = Direction::Forward;
    // Include the exact departure coordinate explicitly (e.g. initial
    // activation at zero delay). Normal traversal excludes departure.
    // This coordinate-only query does not identify a selected iteration side:
    // equal coordinates are empty unless include_departure is requested.
    bool include_departure = false;
};

struct MarkerCrossing {
    // Borrowed from the immutable MarkerTrack; keep the track or definition alive.
    const Marker* marker = nullptr;
    MappedTime position{};
    Time transport_time = Time::zero();
};

struct MarkerCrossingBuffer {
    MarkerCrossing* data = nullptr;
    std::size_t capacity = 0;
};

class CrossingBatch {
public:
    explicit operator bool() const noexcept { return error_.ok(); }
    std::size_t size() const noexcept { return error_.ok() ? required_ : 0; }
    std::size_t required_capacity() const noexcept { return required_; }
    const Error& error() const noexcept { return error_; }

private:
    friend CrossingBatch playback_crossings(const MarkerTrack&, PlaybackPolicy, TraversalQuery,
                                            MarkerCrossingBuffer) noexcept;
    CrossingBatch(std::size_t required, Error error = {}) noexcept : required_(required), error_(error) {}
    std::size_t required_;
    Error error_;
};

// Query scaled transport crossings without a Player or callbacks. Coordinates
// saturate to the finite schedule. Output is untouched on every error; the
// required count is exact on capacity failure. Equal-time authored order is
// preserved in either direction, and delayed holds never recross a Marker.
CrossingBatch playback_crossings(const MarkerTrack& track, PlaybackPolicy policy,
                                 TraversalQuery query, MarkerCrossingBuffer output) noexcept;

} // namespace twink::evaluation
