// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>

#include <twink/evaluation.hpp>

namespace twink_test {

constexpr twink::Time ns(std::int64_t count) noexcept {
    return twink::Time::from_nanoseconds(count);
}

inline twink::Duration duration_ns(std::int64_t count) noexcept {
    return twink::Duration::from_nanoseconds(count).value();
}

struct OnceMappingCase {
    std::int64_t duration;
    std::int64_t coordinate;
    twink::evaluation::Direction direction;
    std::int64_t local_time;
    double progress;
    twink::evaluation::PlaybackPhase phase;
    std::int64_t initial_delay = 0;
};

using twink::evaluation::Direction;
using twink::evaluation::PlaybackPhase;

// Fresh, constant-rate traversals. The Player starts with the given direction
// and advances by the magnitude of the signed coordinate in these cases.
constexpr OnceMappingCase once_mapping_cases[] = {
    {8, 0, Direction::Forward, 0, 0.0, PlaybackPhase::Active},
    {8, 5, Direction::Forward, 5, 0.625, PlaybackPhase::Active},
    {8, 7, Direction::Forward, 7, 0.875, PlaybackPhase::Active},
    {8, 8, Direction::Forward, 8, 1.0, PlaybackPhase::Completed},
    {8, 9, Direction::Forward, 8, 1.0, PlaybackPhase::Completed},
    {8, 0, Direction::Reverse, 8, 1.0, PlaybackPhase::Active},
    {8, -1, Direction::Reverse, 7, 0.875, PlaybackPhase::Active},
    {8, -7, Direction::Reverse, 1, 0.125, PlaybackPhase::Active},
    {8, -8, Direction::Reverse, 0, 0.0, PlaybackPhase::Completed},
    {8, -9, Direction::Reverse, 0, 0.0, PlaybackPhase::Completed},
    {0, 0, Direction::Forward, 0, 1.0, PlaybackPhase::Completed},
    {8, 2, Direction::Forward, 0, 0.0, PlaybackPhase::Delayed, 3},
    {8, 3, Direction::Forward, 0, 0.0, PlaybackPhase::Active, 3},
    {8, 11, Direction::Forward, 8, 1.0, PlaybackPhase::Completed, 3},
    {8, -2, Direction::Reverse, 8, 1.0, PlaybackPhase::Delayed, 3},
    {8, -3, Direction::Reverse, 8, 1.0, PlaybackPhase::Active, 3},
    {8, -11, Direction::Reverse, 0, 0.0, PlaybackPhase::Completed, 3},
    {0, 0, Direction::Forward, 0, 0.0, PlaybackPhase::Delayed, 3},
    {0, 3, Direction::Forward, 0, 1.0, PlaybackPhase::Completed, 3},
};

} // namespace twink_test
