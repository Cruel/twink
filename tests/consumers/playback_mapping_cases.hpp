// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#pragma once

#include "once_mapping_cases.hpp"

namespace twink_test {
using twink::evaluation::LoopMode;
using twink::evaluation::PlaybackPolicy;

// All cases use the selected range [2,6], initial delay 3, repeat delay 2,
// three iterations and absolute rate 1/2. Delta is measured in unscaled ticks.
struct PlaybackMappingCase {
    LoopMode loop;
    Direction orientation;
    std::int64_t delta;
    std::int64_t local;
    std::uint64_t iteration;
    Direction direction;
    PlaybackPhase phase;
};

inline PlaybackPolicy repeated_policy(LoopMode mode) {
    return {ns(2), ns(6), duration_ns(3), duration_ns(2), 3, mode};
}

constexpr PlaybackMappingCase playback_mapping_cases[] = {
    {LoopMode::Repeat, Direction::Forward, 0, 2, 0, Direction::Forward, PlaybackPhase::Delayed},
    {LoopMode::Repeat, Direction::Forward, 5, 2, 0, Direction::Forward, PlaybackPhase::Delayed},
    {LoopMode::Repeat, Direction::Forward, 6, 2, 0, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::Repeat, Direction::Forward, 13, 5, 0, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::Repeat, Direction::Forward, 14, 6, 0, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::Repeat, Direction::Forward, 15, 6, 0, Direction::Forward, PlaybackPhase::Delayed},
    {LoopMode::Repeat, Direction::Forward, 18, 2, 1, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::Repeat, Direction::Forward, 37, 5, 2, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::Repeat, Direction::Forward, 38, 6, 2, Direction::Forward, PlaybackPhase::Completed},
    {LoopMode::Repeat, Direction::Reverse, 5, 6, 0, Direction::Reverse, PlaybackPhase::Delayed},
    {LoopMode::Repeat, Direction::Reverse, 6, 6, 0, Direction::Reverse, PlaybackPhase::Active},
    {LoopMode::Repeat, Direction::Reverse, 7, 5, 0, Direction::Reverse, PlaybackPhase::Active},
    {LoopMode::Repeat, Direction::Reverse, 15, 2, 0, Direction::Reverse, PlaybackPhase::Delayed},
    {LoopMode::Repeat, Direction::Reverse, 18, 6, 1, Direction::Reverse, PlaybackPhase::Active},
    {LoopMode::Repeat, Direction::Reverse, 37, 2, 2, Direction::Reverse, PlaybackPhase::Active},
    {LoopMode::Repeat, Direction::Reverse, 38, 2, 2, Direction::Reverse, PlaybackPhase::Completed},
    {LoopMode::PingPong, Direction::Forward, 14, 6, 0, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::PingPong, Direction::Forward, 17, 6, 0, Direction::Forward, PlaybackPhase::Delayed},
    {LoopMode::PingPong, Direction::Forward, 18, 6, 1, Direction::Reverse, PlaybackPhase::Active},
    {LoopMode::PingPong, Direction::Forward, 19, 5, 1, Direction::Reverse, PlaybackPhase::Active},
    {LoopMode::PingPong, Direction::Forward, 26, 2, 1, Direction::Reverse, PlaybackPhase::Active},
    {LoopMode::PingPong, Direction::Forward, 30, 2, 2, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::PingPong, Direction::Forward, 37, 5, 2, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::PingPong, Direction::Forward, 38, 6, 2, Direction::Forward, PlaybackPhase::Completed},
    {LoopMode::PingPong, Direction::Reverse, 18, 2, 1, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::PingPong, Direction::Reverse, 19, 2, 1, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::PingPong, Direction::Reverse, 26, 6, 1, Direction::Forward, PlaybackPhase::Active},
    {LoopMode::PingPong, Direction::Reverse, 30, 6, 2, Direction::Reverse, PlaybackPhase::Active},
    {LoopMode::PingPong, Direction::Reverse, 38, 2, 2, Direction::Reverse, PlaybackPhase::Completed},
};

inline twink::MarkerTrack playback_markers() {
    using twink::Marker;
    using twink::MarkerId;
    return twink::MarkerTrack::create({
        Marker(ns(0), MarkerId::compact(90)),
        Marker(ns(2), MarkerId::compact(1)),
        Marker::with_payload(ns(4), MarkerId::compact(2), 42),
        Marker(ns(4), MarkerId::compact(3)),
        Marker(ns(6), MarkerId::compact(4)),
        Marker(ns(8), MarkerId::compact(91))
    }).value();
}

} // namespace twink_test
