// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT
#pragma once

#include <limits>
#include <twink/evaluation/playback_time.hpp>

namespace twink::evaluation::detail {

constexpr auto max_coordinate = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
constexpr bool valid_direction(Direction d) noexcept {
    return d == Direction::Forward || d == Direction::Reverse;
}

struct SchedulePoint {
    std::uint64_t whole = 0;
    std::uint32_t fraction = 0;
    bool operator<(SchedulePoint rhs) const noexcept {
        return whole < rhs.whole || (whole == rhs.whole && fraction < rhs.fraction);
    }
    bool operator==(SchedulePoint rhs) const noexcept {
        return whole == rhs.whole && fraction == rhs.fraction;
    }
};

// Checked schedule arithmetic, shared by mapping, inverse and crossing queries.
struct PlaybackSchedule {
    PlaybackPolicy policy;
    std::uint64_t length = 0;
    std::uint64_t initial = 0;
    std::uint64_t period = 0;
    std::uint64_t limit = 0;
    std::uint64_t last = 0;

    static Result<PlaybackSchedule> create(PlaybackPolicy policy) noexcept;
    bool infinite() const noexcept { return policy.iterations == 0; }
    bool ping_pong() const noexcept { return policy.loop == LoopMode::PingPong; }
    Direction base_direction(std::uint64_t iteration, Direction orientation) const noexcept {
        return ping_pong() && iteration % 2 != 0 ? opposite(orientation) : orientation;
    }
    bool iteration_exists(std::uint64_t i) const noexcept { return i <= last; }
    SchedulePoint clamp(ScaledCoordinate c, Direction orientation) const noexcept;
    bool below_origin(ScaledCoordinate c, Direction orientation) const noexcept;
    bool beyond_limit(ScaledCoordinate c, Direction orientation) const noexcept;
    ScaledCoordinate coordinate(std::uint64_t travel, Direction orientation) const noexcept {
        const auto t = static_cast<std::int64_t>(travel);
        return {Time::from_nanoseconds(orientation == Direction::Forward ? t : -t), 0};
    }
    std::uint64_t offset(Time local, std::uint64_t iteration, Direction orientation) const noexcept {
        return static_cast<std::uint64_t>(base_direction(iteration, orientation) == Direction::Forward
                                              ? local.nanoseconds() - policy.start.nanoseconds()
                                              : policy.end.nanoseconds() - local.nanoseconds());
    }
    MappedTime position(std::uint64_t iteration, std::uint64_t offset, Direction orientation,
                        bool advancing, PlaybackPhase phase = PlaybackPhase::Active,
                        std::uint32_t fraction = 0) const noexcept;
};

} // namespace twink::evaluation::detail
