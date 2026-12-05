// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

#include <twink/math/time.hpp>

namespace twink::evaluation {

enum class Direction { Forward, Reverse };
enum class PlaybackPhase { Delayed, Active, Completed };

struct OncePlayback {
    Duration duration = Duration::zero();
    Duration initial_delay = Duration::zero();

    Result<Duration> span() const noexcept { return checked_add(initial_delay, duration); }
};

struct MappedTime {
    Time local_time = Time::zero();
    std::uint64_t iteration = 0;
    Direction direction = Direction::Forward;
    PlaybackPhase phase = PlaybackPhase::Active;
    double progress = 0.0;
};

// Zero is the traversal origin, before any initial delay. Use the math scaling
// helper to advance the coordinate. Positive travel adds to it and negative
// travel subtracts from it. Orientation selects the local endpoint at the
// origin and direction selects which boundary can complete. During the delay
// the map holds that initial endpoint.
// Raw progress uses the whole local timestamp. Boundaries compare the exact
// coordinate, including its fractional remainder.
Result<MappedTime> map_once(OncePlayback policy, ScaledCoordinate coordinate,
                           Direction orientation, Direction direction) noexcept;

} // namespace twink::evaluation
