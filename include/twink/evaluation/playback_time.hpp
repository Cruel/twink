// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

#include <twink/math/time.hpp>

namespace twink::evaluation {

enum class Direction { Forward, Reverse };
enum class PlaybackPhase { Delayed, Active, Completed };
enum class LoopMode { Repeat, PingPong };

constexpr Direction opposite(Direction direction) noexcept {
    return direction == Direction::Forward ? Direction::Reverse : Direction::Forward;
}

struct OncePlayback {
    Duration duration = Duration::zero();
    Duration initial_delay = Duration::zero();

    Result<Duration> span() const noexcept { return checked_add(initial_delay, duration); }
};

// Inclusive definition-local range. iterations counts the initial traversal;
// zero denotes infinite playback. Delays are in scaled transport time.
struct PlaybackPolicy {
    Time start = Time::zero();
    Time end = Time::zero();
    Duration initial_delay = Duration::zero();
    Duration repeat_delay = Duration::zero();
    std::uint64_t iterations = 1;
    LoopMode loop = LoopMode::Repeat;

    Result<void> validate() const noexcept;
    // Infinite policies have no finite span.
    Result<Duration> span() const noexcept;
};

struct MappedTime {
    Time local_time = Time::zero();
    std::uint64_t iteration = 0;
    Direction direction = Direction::Forward;
    PlaybackPhase phase = PlaybackPhase::Active;
    double progress = 0.0;
};

// Zero is the origin, before initial delay. Coordinates are signed: initial
// forward travel increases them, initial reverse travel decreases them.
// direction is the sign of current/remembered rate, not the reflected local
// direction returned in MappedTime. Rate is applied only by the scaling helper.
// Mapping is constant-time, including for very large iteration indices.
Result<MappedTime> map_playback(PlaybackPolicy policy, ScaledCoordinate coordinate,
                               Direction orientation, Direction direction) noexcept;

// Inverse of an active iteration's local position (no delay). At a zero-delay
// wrap the departing end and arriving start share a coordinate.
Result<ScaledCoordinate> coordinate_at(PlaybackPolicy policy, Time local_time,
                                       std::uint64_t iteration, Direction orientation) noexcept;

// Convenience once mapper retained for the simple full-range case.
Result<MappedTime> map_once(OncePlayback policy, ScaledCoordinate coordinate,
                           Direction orientation, Direction direction) noexcept;

} // namespace twink::evaluation
