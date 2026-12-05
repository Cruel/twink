// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation/playback_time.hpp>

#include <algorithm>

namespace twink::evaluation {

Result<MappedTime> map_once(OncePlayback policy, ScaledCoordinate coordinate,
                           Direction orientation, Direction direction) noexcept {
    const auto valid_direction = [](Direction value) {
        return value == Direction::Forward || value == Direction::Reverse;
    };
    if (!valid_direction(orientation) || !valid_direction(direction)) {
        return Result<MappedTime>::err(ErrorCode::InvalidArgument, "Playback directions must be valid.");
    }
    const auto span = policy.span();
    if (!span) {
        return Result<MappedTime>::err(span.error());
    }
    const auto length = policy.duration.nanoseconds();
    const auto delay = policy.initial_delay.nanoseconds();
    const auto end = span.value().nanoseconds();
    const bool forward = orientation == Direction::Forward;
    const auto whole = coordinate.whole.nanoseconds();
    const auto at_or_below = [&](std::int64_t boundary) {
        return whole < boundary || (whole == boundary && coordinate.remainder == 0);
    };
    const auto low = forward ? delay : -end;
    const auto high = forward ? end : -delay;
    const auto local = std::clamp(whole, low, high) - low;

    const bool delayed = forward ? whole < delay : !at_or_below(-delay);
    const auto terminal = direction == orientation ? (forward ? end : -end) : 0;
    const bool reached_terminal = direction == Direction::Forward ? whole >= terminal : at_or_below(terminal);
    const bool completed = reached_terminal || (length == 0 && !delayed);
    const auto phase = completed ? PlaybackPhase::Completed
                                 : (delayed ? PlaybackPhase::Delayed : PlaybackPhase::Active);
    const double progress = length == 0 ? (delayed && !completed ? 0.0 : 1.0)
                                       : static_cast<double>(local) / static_cast<double>(length);
    return Result<MappedTime>::ok({Time::from_nanoseconds(local), 0, direction, phase, progress});
}

} // namespace twink::evaluation
